#pragma once

#include <QObject>
#include <QProcess>
#include <QSet>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

class DeveloperBackend final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList projects READ projects NOTIFY projectsChanged)
    Q_PROPERTY(QVariantMap currentProject READ currentProject NOTIFY currentProjectChanged)
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY currentProjectChanged)
    Q_PROPERTY(QVariantList validation READ validation NOTIFY validationChanged)
    Q_PROPERTY(QString runtimeState READ runtimeState NOTIFY runtimeStateChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY logChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorChanged)
    Q_PROPERTY(QStringList availableActions READ availableActions NOTIFY availableActionsChanged)

public:
    explicit DeveloperBackend(QObject* parent = nullptr);
    ~DeveloperBackend() override;

    QVariantList projects() const { return projects_; }
    QVariantMap currentProject() const { return currentProject_; }
    QVariantMap profile() const { return profile_; }
    QVariantList validation() const { return validation_; }
    QString runtimeState() const { return runtimeState_; }
    QString logText() const { return logText_; }
    QString errorText() const { return errorText_; }
    QStringList availableActions() const { return availableActions_; }

    Q_INVOKABLE void refreshProjects();
    Q_INVOKABLE bool createProject(const QString& name, const QString& robotName);
    Q_INVOKABLE bool openProject(const QString& projectId);
    Q_INVOKABLE void closeProject();
    Q_INVOKABLE void validateProject();
    Q_INVOKABLE void startRuntime();
    Q_INVOKABLE void stopRuntime();
    Q_INVOKABLE void runDemoTask(const QString& instruction);
    Q_INVOKABLE void sendAction(const QString& command);
    Q_INVOKABLE void refreshStatus();

signals:
    void projectsChanged();
    void currentProjectChanged();
    void validationChanged();
    void runtimeStateChanged();
    void logChanged();
    void errorChanged();
    void availableActionsChanged();

private:
    void setError(const QString& value);
    void setRuntimeState(const QString& value);
    void addLog(const QString& text);
    void processOutput(const QByteArray& bytes);
    void loadProfile();
    QString projectFile(const QString& projectId) const;
    QString stateRoot_;
    QString root_;
    QString projectDir_;
    QVariantList projects_;
    QVariantMap currentProject_;
    QVariantMap profile_;
    QVariantList validation_;
    QString runtimeState_{QStringLiteral("Stopped")};
    QString logText_;
    QString errorText_;
    QStringList availableActions_;
    QByteArray pendingOutput_;
    bool targetReady_{false};
    QProcess runtime_;
    QProcess validator_;
};
