#pragma once

#include <QByteArray>
#include <QObject>
#include <QQueue>
#include <QStringList>
#include <QTcpSocket>
#include <QTimer>
#include <functional>

// A small asynchronous client for Tor's ControlPort protocol: one command in
// flight at a time, with asynchronous event lines (650 ...) delivered through
// eventLine().
class TorControl : public QObject {
    Q_OBJECT

public:
    using Callback = std::function<void(bool ok, const QStringList &lines, const QString &error)>;

    explicit TorControl(QObject *parent = nullptr);

    void connectTor(const QString &host, quint16 port, const QString &password);
    void disconnectTor();
    bool isConnected() const { return m_authenticated; }
    bool isConnecting() const { return m_connecting; }

    void command(const QString &command, Callback callback = {});
    void setEvents(const QStringList &events, Callback callback = {});
    static QString quoteValue(const QString &value);

signals:
    void connected();
    void disconnected();
    void eventLine(const QString &line);
    void errorOccurred(const QString &error);

private:
    struct Pending {
        QString command;
        Callback callback;
        bool auth = false;
    };

    void sendNext();
    void handleLine(const QString &line);
    void handleReplyFinished();
    void failPending(const QString &error);
    void onSocketDisconnected();

    QTcpSocket m_socket;
    QByteArray m_buffer;
    QByteArray m_eventBuffer;
    QQueue<Pending> m_queue;
    Pending m_inFlight;
    bool m_inFlightActive = false;
    bool m_authenticated = false;
    bool m_connecting = false;
    bool m_closing = false;
    QStringList m_replyLines;
    QString m_replyCode;
    QString m_password;
    QTimer m_replyTimer;
    QTimer m_connectTimer;
};
