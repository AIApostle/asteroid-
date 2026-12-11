#include "DeveloperBackend.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

namespace {
constexpr auto kProfile = "profiles/virtual-humanoid/robot_profile.json";
constexpr auto kSafety = "profiles/virtual-humanoid/safety_policy.conf";

QVariantMap result(const QString& label, bool ok, const QString& detail) {
    return {{QStringLiteral("label"), label},
            {QStringLiteral("ok"), ok},
            {QStringLiteral("detail"), detail}};
}

bool validProjectId(const QString& value) {
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{32}$"));
    return pattern.match(value).hasMatch();
}
}  // namespace

DeveloperBackend::DeveloperBackend(QObject* parent) : QObject(parent) {
    const auto environment = QProcessEnvironment::systemEnvironment();
    root_ = environment.value(QStringLiteral("ASTEROID_ROOT"), QDir::currentPath());
    stateRoot_ = environment.value(QStringLiteral("ASTEROID_STATE_DIR"));
    if (stateRoot_.isEmpty()) {
        const auto xdg = environment.value(QStringLiteral("XDG_DATA_HOME"));
        stateRoot_ = xdg.isEmpty()
            ? QDir::home().filePath(QStringLiteral(".local/share/asteroid"))
            : QDir(xdg).filePath(QStringLiteral("asteroid"));
    }
    projectDir_ = QDir(stateRoot_).filePath(QStringLiteral("developer/projects"));

    runtime_.setProcessChannelMode(QProcess::MergedChannels);
    connect(&runtime_, &QProcess::readyReadStandardOutput, this, [this]() {
        processOutput(runtime_.readAllStandardOutput());
    });
    connect(&runtime_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        setError(QStringLiteral("Asteroid session failed: %1").arg(runtime_.errorString()));
        setRuntimeState(QStringLiteral("Error"));
    });
    connect(&runtime_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus status) {
        processOutput(runtime_.readAllStandardOutput());
        if (!pendingOutput_.isEmpty()) {
            addLog(QString::fromUtf8(pendingOutput_));
            pendingOutput_.clear();
        }
        addLog(QStringLiteral("Asteroid session exited (code %1).").arg(code));
        const bool expected = runtimeState_ == QStringLiteral("Stopping");
        setRuntimeState(expected || (code == 0 && status == QProcess::NormalExit)
                            ? QStringLiteral("Stopped") : QStringLiteral("Error"));
        if (!expected && code != 0)
            setError(QStringLiteral("Asteroid exited with code %1. Open Logs for details.").arg(code));
        targetReady_ = false;
        availableActions_.clear();
        emit availableActionsChanged();
    });
    connect(&validator_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus status) {
        const auto details = QString::fromUtf8(validator_.readAllStandardError() +
                                               validator_.readAllStandardOutput()).trimmed();
        validation_.append(result(QStringLiteral("Profile and Safety contract"),
                                  code == 0 && status == QProcess::NormalExit,
                                  details.left(500)));
        emit validationChanged();
    });
    connect(&validator_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        validation_.append(result(QStringLiteral("Profile and Safety contract"), false,
                                  validator_.errorString()));
        emit validationChanged();
    });
    refreshProjects();
}

DeveloperBackend::~DeveloperBackend() {
    if (runtime_.state() != QProcess::NotRunning) {
        runtime_.write("quit\n");
        if (!runtime_.waitForFinished(5000)) {
            runtime_.terminate();
            if (!runtime_.waitForFinished(2000)) runtime_.kill();
            runtime_.waitForFinished(2000);
        }
    }
}

void DeveloperBackend::setError(const QString& value) {
    errorText_ = value;
    emit errorChanged();
}

void DeveloperBackend::setRuntimeState(const QString& value) {
    if (runtimeState_ == value) return;
    runtimeState_ = value;
    emit runtimeStateChanged();
}

void DeveloperBackend::addLog(const QString& text) {
    logText_.append(text);
    if (!logText_.endsWith(QLatin1Char('\n'))) logText_.append(QLatin1Char('\n'));
    if (logText_.size() > 30000) logText_ = logText_.right(30000);
    emit logChanged();
}

QString DeveloperBackend::projectFile(const QString& projectId) const {
    return QDir(projectDir_).filePath(projectId + QStringLiteral(".json"));
}

void DeveloperBackend::refreshProjects() {
    projects_.clear();
    const QDir directory(projectDir_);
    for (const auto& filename : directory.entryList({QStringLiteral("*.json")}, QDir::Files,
                                                     QDir::Name)) {
        const auto id = QFileInfo(filename).completeBaseName();
        if (!validProjectId(id)) continue;
        QFile file(directory.filePath(filename));
        if (!file.open(QIODevice::ReadOnly)) continue;
        const auto document = QJsonDocument::fromJson(file.readAll());
        if (!document.isObject()) continue;
        const auto object = document.object();
        if (object.value(QStringLiteral("schema_version")).toInt() != 1 ||
            object.value(QStringLiteral("project_id")).toString() != id) continue;
        projects_.append(object.toVariantMap());
    }
    emit projectsChanged();
}

bool DeveloperBackend::createProject(const QString& name, const QString& robotName) {
    const auto cleanName = name.trimmed();
    const auto cleanRobot = robotName.trimmed();
    if (cleanName.isEmpty() || cleanRobot.isEmpty() || cleanName.size() > 80 ||
        cleanRobot.size() > 80 || cleanName.contains(QRegularExpression(QStringLiteral("[\\x00-\\x1f]"))) ||
        cleanRobot.contains(QRegularExpression(QStringLiteral("[\\x00-\\x1f]")))) {
        setError(QStringLiteral("Project and robot names must contain 1–80 printable characters."));
        return false;
    }
    const auto profile = QDir(root_).filePath(QString::fromLatin1(kProfile));
    const auto policy = QDir(root_).filePath(QString::fromLatin1(kSafety));
    if (!QFileInfo::exists(profile) || !QFileInfo::exists(policy)) {
        setError(QStringLiteral("The Asteroid robot profile or Safety policy is missing."));
        return false;
    }
    if (!QDir().mkpath(projectDir_)) {
        setError(QStringLiteral("Could not create the project directory: %1").arg(projectDir_));
        return false;
    }
    QFile::setPermissions(projectDir_, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner);
    const auto id = QUuid::createUuid().toString(QUuid::Id128);
    QJsonObject object{{QStringLiteral("schema_version"), 1},
                       {QStringLiteral("project_id"), id},
                       {QStringLiteral("name"), cleanName},
                       {QStringLiteral("robot_name"), cleanRobot},
                       {QStringLiteral("robot_type"), QStringLiteral("humanoid")},
                       {QStringLiteral("deployment"), QStringLiteral("simulation")},
                       {QStringLiteral("profile"), profile},
                       {QStringLiteral("safety_policy"), policy}};
    QSaveFile file(projectFile(id));
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(QJsonDocument(object).toJson(QJsonDocument::Indented)) < 0 ||
        !file.commit()) {
        setError(QStringLiteral("Could not save the robot project: %1").arg(file.errorString()));
        return false;
    }
    QFile::setPermissions(projectFile(id), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    refreshProjects();
    return openProject(id);
}

bool DeveloperBackend::openProject(const QString& projectId) {
    if (!validProjectId(projectId)) { setError(QStringLiteral("Invalid project ID.")); return false; }
    if (runtime_.state() != QProcess::NotRunning && !currentProject_.isEmpty() &&
        currentProject_.value(QStringLiteral("project_id")).toString() != projectId) {
        setError(QStringLiteral("Stop the active virtual robot before switching projects."));
        return false;
    }
    QFile file(projectFile(projectId));
    if (!file.open(QIODevice::ReadOnly)) {
        setError(QStringLiteral("Could not open project: %1").arg(file.errorString()));
        return false;
    }
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject() || document.object().value(QStringLiteral("schema_version")).toInt() != 1 ||
        document.object().value(QStringLiteral("project_id")).toString() != projectId) {
        setError(QStringLiteral("Project configuration is invalid or unsupported."));
        return false;
    }
    currentProject_ = document.object().toVariantMap();
    loadProfile();
    validation_.clear();
    emit validationChanged();
    emit currentProjectChanged();
    setError({});
    return true;
}

void DeveloperBackend::closeProject() {
    if (runtime_.state() != QProcess::NotRunning) {
        setError(QStringLiteral("Stop the virtual robot before closing the project."));
        return;
    }
    currentProject_.clear();
    profile_.clear();
    emit currentProjectChanged();
}

void DeveloperBackend::loadProfile() {
    profile_.clear();
    QFile file(currentProject_.value(QStringLiteral("profile")).toString());
    if (!file.open(QIODevice::ReadOnly)) {
        setError(QStringLiteral("Could not read robot profile: %1").arg(file.errorString()));
        return;
    }
    const auto document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) { setError(QStringLiteral("Robot profile is invalid JSON.")); return; }
    const auto object = document.object();
    profile_ = object.toVariantMap();
    profile_.insert(QStringLiteral("jointCount"),
                    object.value(QStringLiteral("controlled_joints")).toArray().size());
    profile_.insert(QStringLiteral("adapterId"),
                    object.value(QStringLiteral("hardware_adapter")).toObject()
                          .value(QStringLiteral("id")).toString());
}

void DeveloperBackend::validateProject() {
    validation_.clear();
    if (currentProject_.isEmpty()) return;
    const auto profilePath = currentProject_.value(QStringLiteral("profile")).toString();
    const auto policyPath = currentProject_.value(QStringLiteral("safety_policy")).toString();
    validation_.append(result(QStringLiteral("Compute target"), true,
                              QStringLiteral("QNX 8.0 x86_64 virtual target")));
    validation_.append(result(QStringLiteral("Robot profile"), QFileInfo::exists(profilePath), profilePath));
    validation_.append(result(QStringLiteral("Safety policy"), QFileInfo::exists(policyPath), policyPath));
    emit validationChanged();
    if (!QFileInfo::exists(profilePath) || !QFileInfo::exists(policyPath)) return;
    if (validator_.state() != QProcess::NotRunning) return;
    validator_.start(QDir(root_).filePath(QStringLiteral("tools/asteroid-profile")),
                     {QStringLiteral("validate"), QStringLiteral("--profile"), profilePath,
                      QStringLiteral("--safety-policy"), policyPath});
}

void DeveloperBackend::processOutput(const QByteArray& bytes) {
    pendingOutput_ += bytes;
    int newline = -1;
    while ((newline = pendingOutput_.indexOf('\n')) >= 0) {
        const auto line = QString::fromUtf8(pendingOutput_.left(newline)).trimmed();
        pendingOutput_.remove(0, newline + 1);
        addLog(line);
        if (line.startsWith(QStringLiteral("Asteroid ready:"))) targetReady_ = true;
        if (line.startsWith(QStringLiteral("Available built-in actions:"))) {
            availableActions_ = line.section(QLatin1Char(':'), 1).split(QLatin1Char(','),
                                    Qt::SkipEmptyParts);
            for (auto& action : availableActions_) action = action.trimmed();
            emit availableActionsChanged();
            if (targetReady_ && !availableActions_.isEmpty())
                setRuntimeState(QStringLiteral("Online"));
        }
    }
}

void DeveloperBackend::startRuntime() {
    if (currentProject_.isEmpty()) { setError(QStringLiteral("Open a robot project first.")); return; }
    if (runtime_.state() != QProcess::NotRunning) {
        setError(QStringLiteral("A virtual robot session is already running.")); return;
    }
    targetReady_ = false;
    availableActions_.clear();
    emit availableActionsChanged();
    pendingOutput_.clear();
    logText_.clear();
    emit logChanged();
    setError({});
    setRuntimeState(QStringLiteral("Starting"));
    const auto id = QStringLiteral("developer-") +
                    currentProject_.value(QStringLiteral("project_id")).toString();
    const auto program = QProcessEnvironment::systemEnvironment().value(
        QStringLiteral("ASTEROID_CLI"), QStringLiteral("asteroid"));
    runtime_.start(program, {QStringLiteral("start"), id,
                             QStringLiteral("--no-configure-ai")});
}

void DeveloperBackend::stopRuntime() {
    if (runtime_.state() == QProcess::NotRunning) { setRuntimeState(QStringLiteral("Stopped")); return; }
    setRuntimeState(QStringLiteral("Stopping"));
    runtime_.write("quit\n");
    QTimer::singleShot(15000, this, [this]() {
        if (runtime_.state() != QProcess::NotRunning) runtime_.terminate();
        QTimer::singleShot(3000, this, [this]() {
            if (runtime_.state() != QProcess::NotRunning) runtime_.kill();
        });
    });
}

void DeveloperBackend::sendAction(const QString& command) {
    if (runtimeState_ != QStringLiteral("Online")) {
        setError(QStringLiteral("Start the virtual robot before sending an action."));
        return;
    }
    if (command == QStringLiteral("wave") && !availableActions_.contains(QStringLiteral("humanoid.wave")) ||
        (command == QStringLiteral("open") || command == QStringLiteral("close")) &&
            !availableActions_.contains(QStringLiteral("humanoid.gripper.set_opening"))) {
        setError(QStringLiteral("The active robot does not advertise that action."));
        return;
    }
    if (command != QStringLiteral("wave") && command != QStringLiteral("open") &&
        command != QStringLiteral("close") && command != QStringLiteral("status")) {
        setError(QStringLiteral("Unsupported developer command."));
        return;
    }
    runtime_.write(command.toUtf8() + '\n');
    setError({});
}

void DeveloperBackend::runDemoTask(const QString& instruction) {
    const auto normalized = instruction.simplified().toLower();
    if (normalized == QStringLiteral("wave") || normalized == QStringLiteral("wave once"))
        sendAction(QStringLiteral("wave"));
    else if (normalized == QStringLiteral("open gripper"))
        sendAction(QStringLiteral("open"));
    else if (normalized == QStringLiteral("close gripper"))
        sendAction(QStringLiteral("close"));
    else setError(QStringLiteral("Demo selector understands: wave, wave once, open gripper, close gripper."));
}

void DeveloperBackend::refreshStatus() { sendAction(QStringLiteral("status")); }
