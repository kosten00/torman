#include "daemonclient.h"

#include "paths.h"

#include <QEventLoop>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>

DaemonClient::DaemonClient(QObject *parent) : QObject(parent) {
    connect(&m_socket, &QLocalSocket::connected, this, [this] {
        m_lastError.clear();
        emit connected();
    });
    connect(&m_socket, &QLocalSocket::disconnected, this, [this] {
        failAll(QStringLiteral("daemon disconnected"));
        emit disconnected();
    });
    connect(&m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        m_lastError = m_socket.errorString();
        if (m_socket.state() == QLocalSocket::UnconnectedState) {
            failAll(m_lastError);
            emit failed(m_lastError);
        }
    });
    connect(&m_socket, &QLocalSocket::readyRead, this, [this] {
        m_buffer += m_socket.readAll();
        forever {
            const qsizetype newline = m_buffer.indexOf('\n');
            if (newline < 0)
                break;
            const QString line = QString::fromUtf8(m_buffer.left(newline)).trimmed();
            m_buffer.remove(0, newline + 1);
            if (!line.isEmpty())
                handleLine(line);
        }
    });
}

DaemonClient::~DaemonClient() {
    m_callbacks.clear();
}

void DaemonClient::connectToDaemon(const QString &socketPath) {
    const QString path = socketPath.isEmpty() ? Paths::socketPath() : socketPath;
    m_buffer.clear();
    m_socket.abort();
    m_socket.connectToServer(path);
}

void DaemonClient::disconnectFromDaemon() {
    m_socket.disconnectFromServer();
    if (m_socket.state() != QLocalSocket::UnconnectedState)
        m_socket.abort();
}

bool DaemonClient::isConnected() const {
    return m_socket.state() == QLocalSocket::ConnectedState;
}

void DaemonClient::send(const QString &cmd, const QJsonObject &args, Callback callback) {
    if (!isConnected()) {
        if (callback)
            callback(false, {}, QStringLiteral("daemon unavailable"));
        return;
    }
    const int id = m_nextId++;
    QJsonObject request = args;
    request.insert("id", id);
    request.insert("cmd", cmd);
    if (callback)
        m_callbacks.insert(id, callback);
    m_socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    m_socket.flush();
}

DaemonResponse DaemonClient::sendSync(const QString &cmd, const QJsonObject &args, int timeoutMs) {
    DaemonResponse response;
    if (!isConnected()) {
        response.error = QStringLiteral("daemon unavailable");
        return response;
    }
    QEventLoop loop;
    QObject lifetime;
    QPointer<QObject> alive(&lifetime);
    QTimer timer;
    timer.setSingleShot(true);
    bool timedOut = false;
    connect(&timer, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        loop.quit();
    });
    send(cmd, args, [&, alive](bool ok, const QJsonObject &result, const QString &error) {
        if (!alive)
            return;
        response.ok = ok;
        response.result = result;
        response.error = error;
        loop.quit();
    });
    timer.start(timeoutMs);
    loop.exec();
    timer.stop();
    if (timedOut) {
        response = {};
        response.ok = false;
        response.error = QStringLiteral("daemon timeout");
    }
    return response;
}

void DaemonClient::handleLine(const QString &line) {
    const QJsonDocument document = QJsonDocument::fromJson(line.toUtf8());
    if (!document.isObject())
        return;
    const QJsonObject object = document.object();
    if (object.contains("event")) {
        const QString event = object.value("event").toString();
        if (event == "status") {
            emit statusEvent(TorStatus::fromJson(object.value("status").toObject()));
        } else if (event == "log") {
            emit logEvent(object.value("log").toObject());
        }
        return;
    }
    if (!object.contains("id"))
        return;
    const int id = object.value("id").toInt();
    const auto callback = m_callbacks.take(id);
    if (!callback)
        return;
    const bool ok = object.value("ok").toBool(false);
    const QJsonObject result = object.value("result").toObject();
    const QString error = object.value("error").toString();
    callback(ok, result, error);
}

void DaemonClient::failAll(const QString &error) {
    const auto callbacks = m_callbacks;
    m_callbacks.clear();
    for (const auto &callback : callbacks) {
        if (callback)
            callback(false, {}, error);
    }
}
