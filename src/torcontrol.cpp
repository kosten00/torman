#include "torcontrol.h"

#include <QAbstractSocket>

TorControl::TorControl(QObject *parent) : QObject(parent) {
    m_replyTimer.setSingleShot(true);
    m_replyTimer.setInterval(10000);
    m_connectTimer.setSingleShot(true);
    m_connectTimer.setInterval(5000);

    connect(&m_replyTimer, &QTimer::timeout, this, [this] {
        emit errorOccurred(QStringLiteral("Tor control reply timeout"));
        m_socket.abort();
    });
    connect(&m_connectTimer, &QTimer::timeout, this, [this] {
        if (m_connecting) {
            m_connecting = false;
            m_socket.abort();
            emit errorOccurred(QStringLiteral("Tor control connect timeout"));
        }
    });

    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_connectTimer.stop();
        m_connecting = false;
        m_buffer.clear();
        m_eventBuffer.clear();
        m_replyLines.clear();
        m_inFlightActive = false;
        // The first command must be authentication, ahead of anything queued.
        m_queue.prepend(Pending{QStringLiteral("AUTHENTICATE ") + quoteValue(m_password), {}, true});
        sendNext();
    });
    connect(&m_socket, &QTcpSocket::disconnected, this, &TorControl::onSocketDisconnected);
    connect(&m_socket, &QTcpSocket::readyRead, this, [this] {
        m_buffer += m_socket.readAll();
        forever {
            const qsizetype newline = m_buffer.indexOf('\n');
            if (newline < 0)
                break;
            QString line = QString::fromUtf8(m_buffer.left(newline));
            m_buffer.remove(0, newline + 1);
            if (line.endsWith('\r'))
                line.chop(1);
            handleLine(line);
        }
    });
    connect(&m_socket, &QAbstractSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        if (error == QAbstractSocket::RemoteHostClosedError || m_closing)
            return;
        if (m_connecting) {
            m_connectTimer.stop();
            m_connecting = false;
            emit errorOccurred(m_socket.errorString());
        }
    });
}

QString TorControl::quoteValue(const QString &value) {
    QString escaped = value;
    escaped.replace('\\', "\\\\");
    escaped.replace('"', "\\\"");
    return QStringLiteral("\"") + escaped + QStringLiteral("\"");
}

void TorControl::connectTor(const QString &host, quint16 port, const QString &password) {
    m_closing = true;
    m_socket.abort();
    m_queue.clear();
    m_inFlightActive = false;
    m_authenticated = false;
    m_connecting = true;
    m_buffer.clear();
    m_eventBuffer.clear();
    m_replyLines.clear();
    m_password = password;
    m_connectTimer.start();
    m_socket.connectToHost(host, port);
    m_closing = false;
}

void TorControl::disconnectTor() {
    m_closing = true;
    m_connectTimer.stop();
    m_replyTimer.stop();
    m_connecting = false;
    const bool wasAuthenticated = m_authenticated;
    m_authenticated = false;
    if (!m_inFlightActive && m_socket.state() == QAbstractSocket::UnconnectedState) {
        m_queue.clear();
        m_closing = false;
        if (wasAuthenticated)
            emit disconnected();
        return;
    }
    m_socket.abort();
    m_closing = false;
}

void TorControl::command(const QString &command, Callback callback) {
    if (command.contains('\r') || command.contains('\n')) {
        if (callback)
            callback(false, {}, QStringLiteral("invalid control command"));
        return;
    }
    m_queue.enqueue(Pending{command, std::move(callback), false});
    if (m_authenticated && !m_inFlightActive)
        sendNext();
}

void TorControl::setEvents(const QStringList &events, Callback callback) {
    command(QStringLiteral("SETEVENTS ") + events.join(' '), std::move(callback));
}

void TorControl::sendNext() {
    if (m_inFlightActive || m_queue.isEmpty())
        return;
    if (!m_authenticated && !m_queue.head().auth)
        return;
    m_inFlight = m_queue.dequeue();
    m_inFlightActive = true;
    m_replyLines.clear();
    m_replyTimer.start();
    m_socket.write(m_inFlight.command.toUtf8() + "\r\n");
    m_socket.flush();
}

void TorControl::handleLine(const QString &line) {
    if (line.startsWith("650")) {
        if (line.length() < 4)
            return;
        const QChar separator = line.at(3);
        const QString content = line.mid(4);
        if (separator == '-') {
            m_eventBuffer += content.toUtf8();
            m_eventBuffer += '\n';
            return;
        }
        QString full = QString::fromUtf8(m_eventBuffer);
        m_eventBuffer.clear();
        if (!full.isEmpty() && !full.endsWith('\n'))
            full += '\n';
        full += content;
        emit eventLine(full.trimmed());
        return;
    }
    if (!m_inFlightActive) {
        // A bare line outside a reply is unexpected; ignore it rather than
        // letting it corrupt the next command.
        return;
    }
    m_replyLines << (line.size() > 4 ? line.mid(4) : QString());
    if (line.size() >= 4 && line.at(3) == ' ') {
        m_replyCode = line.left(3);
        handleReplyFinished();
    }
}

void TorControl::handleReplyFinished() {
    m_replyTimer.stop();
    Pending finished = m_inFlight;
    m_inFlightActive = false;

    const bool success = m_replyCode.startsWith('2');
    QString error;
    if (!success) {
        error = m_replyLines.join(' ').trimmed();
        if (error.isEmpty())
            error = m_replyCode.isEmpty() ? QStringLiteral("control error") : m_replyCode;
    }
    m_replyCode.clear();

    if (finished.auth) {
        if (success) {
            m_authenticated = true;
            emit connected();
            if (!m_inFlightActive)
                sendNext();
        } else {
            m_authenticated = false;
            m_closing = true;
            m_socket.abort();
            m_closing = false;
            emit errorOccurred(error);
        }
    } else {
        if (finished.callback)
            finished.callback(success, m_replyLines, error);
        if (m_authenticated && !m_inFlightActive)
            sendNext();
    }
}

void TorControl::failPending(const QString &error) {
    if (m_inFlightActive) {
        m_inFlightActive = false;
        if (m_inFlight.callback)
            m_inFlight.callback(false, {}, error);
    }
    while (!m_queue.isEmpty()) {
        const Pending pending = m_queue.dequeue();
        if (pending.callback)
            pending.callback(false, {}, error);
    }
}

void TorControl::onSocketDisconnected() {
    m_connectTimer.stop();
    m_replyTimer.stop();
    m_connecting = false;
    const bool wasAuthenticated = m_authenticated;
    m_authenticated = false;
    failPending(QStringLiteral("Tor control disconnected"));
    if (wasAuthenticated && !m_closing)
        emit disconnected();
}
