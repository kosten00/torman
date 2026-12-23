#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <functional>

#include "status.h"

struct DaemonResponse {
    bool ok = false;
    QJsonObject result;
    QString error;
};

// Newline-delimited JSON over the daemon's Unix socket.
class DaemonClient : public QObject {
    Q_OBJECT

public:
    using Callback = std::function<void(bool ok, const QJsonObject &result, const QString &error)>;

    explicit DaemonClient(QObject *parent = nullptr);
    ~DaemonClient() override;

    void connectToDaemon(const QString &socketPath = {});
    void disconnectFromDaemon();
    bool isConnected() const;
    QString lastError() const { return m_lastError; }

    // Sends now when connected, otherwise fails the callback at once. Callers
    // wait for connected() before sending.
    void send(const QString &cmd, const QJsonObject &args = {}, Callback callback = {});
    DaemonResponse sendSync(const QString &cmd, const QJsonObject &args = {}, int timeoutMs = 5000);

signals:
    void connected();
    void disconnected();
    void statusEvent(const TorStatus &status);
    void logEvent(const QJsonObject &log);
    void failed(const QString &error);

private:
    void handleLine(const QString &line);
    void failAll(const QString &error);

    QLocalSocket m_socket;
    QByteArray m_buffer;
    int m_nextId = 1;
    QHash<int, Callback> m_callbacks;
    QString m_lastError;
};
