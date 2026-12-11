#include "../DeveloperBackend.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    if (argc != 2) return 2;
    QTemporaryDir state;
    if (!state.isValid()) return 3;
    qputenv("ASTEROID_ROOT", argv[1]);
    qputenv("ASTEROID_STATE_DIR", state.path().toUtf8());

    DeveloperBackend backend;
    if (!backend.createProject(QStringLiteral("Smoke Project"), QStringLiteral("Virtual Robot")))
        return 4;
    const auto id = backend.currentProject().value(QStringLiteral("project_id")).toString();
    if (id.size() != 32 || backend.projects().size() != 1) return 5;

    const auto path = QDir(state.path()).filePath(QStringLiteral("developer/projects/") + id +
                                                 QStringLiteral(".json"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return 6;
    const auto json = QJsonDocument::fromJson(file.readAll()).object();
    if (json.value(QStringLiteral("schema_version")).toInt() != 1 ||
        json.value(QStringLiteral("robot_type")).toString() != QStringLiteral("humanoid"))
        return 7;

    DeveloperBackend reopened;
    if (!reopened.openProject(id) || reopened.profile().isEmpty()) return 8;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&reopened, &DeveloperBackend::validationChanged, &loop, [&]() {
        if (reopened.validation().size() >= 4) loop.quit();
    });
    reopened.validateProject();
    timeout.start(10000);
    if (reopened.validation().size() < 4) loop.exec();
    if (reopened.validation().size() != 4 ||
        !reopened.validation().last().toMap().value(QStringLiteral("ok")).toBool())
        return 9;
    return 0;
}
