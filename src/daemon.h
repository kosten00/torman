#pragma once

#include <QHash>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>
#include <QTimer>

#include "config.h"
#include "status.h"
#include "torcontrol.h"

// The per-user background process: owns Tor's ControlPort connection, the
// firewall service sequence, runtime state, and a small log ring buffer.
class TormanDaemon : public QObject {
    Q_OBJECT

public:
    explicit TormanDaemon(QObject *parent = nullptr);
    ~TormanDaemon() override;
    bool start(QString *error = nullptr);

private:
    struct Step {
        QStringList argv;
        bool required = true;
        QString label;
    };

    void loadConfig();
    void checkInitialState();
    void handleNewConnection();
    void handleClientReady(QLocalSocket *socket);
    void handleClientGone(QLocalSocket *socket);
    void handleRequest(QLocalSocket *socket, const QJsonObject &request);
    void reply(QLocalSocket *socket, const QJsonValue &id, bool ok, const QJsonObject &result = {},
               const QString &error = {});
    void replyError(QLocalSocket *socket, const QJsonValue &id, const QString &code, const QString &detail = {});
    void sendJson(const QJsonObject &object);
    void broadcastStatus();
    void appendLog(const QString &level, const QString &text);

    void enable();
    void disable(std::function<void(bool, const QString &)> done = {});
    void restartAfterConfigChange();
    void startFirewallAndTor(int generation);
    void runSteps(const QList<Step> &steps, int index, int generation,
                  std::function<void(bool, const QString &)> done);

    void checkFirewall(std::function<void(bool)> done);
    void checkTorActive(std::function<void(bool)> done);
    void runHelper(const QStringList &argv, std::function<void(bool, const QString &)> done);

    void connectControl();
    void onControlConnected();
    void onControlEvent(const QString &line);
    void onControlError(const QString &error);
    void onControlDisconnected();
    void applyBridgesToTor(std::function<void(bool, const QString &)> done);
    void queryBootstrapPhase(std::function<void()> done = {});
    void handleBootstrap(int progress, const QString &tag, const QString &summary);
    void setError(const QString &code, const QString &detail = {});
    void setState(const QString &state);
    void startStallTimer();
    void stopStallTimer();

    static int torUid(QString *error = nullptr);

    Config m_config;
    TorStatus m_status;
    TorControl m_control;
    QLocalServer m_server;
    QHash<QLocalSocket *, QByteArray> m_clients;
    QList<QJsonObject> m_logs;

    bool m_desiredOn = false;
    int m_generation = 0;
    bool m_intentionalControlClose = false;
    bool m_controlWasConnected = false;
    int m_controlAttempts = 0;
    QTimer m_controlRetry;
    QTimer m_stallTimer;
    QTimer m_initialTimer;
};
