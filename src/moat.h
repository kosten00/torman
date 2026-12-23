#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>

// Tor Browser's Moat bridge distributor. The network call returns bridge
// lines; parsing is static so tests can feed saved responses.
class MoatClient : public QObject {
    Q_OBJECT

public:
    explicit MoatClient(QObject *parent = nullptr);

    void fetch(const QStringList &transports);
    bool isBusy() const { return m_reply != nullptr; }

    static QByteArray buildRequest(const QStringList &transports);
    static QStringList parseResponse(const QByteArray &body, QString *error);
    static QByteArray bridgeFromObject(const QJsonObject &object);

signals:
    void finished(const QStringList &bridges, const QString &error);

private:
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    QTimer m_timeout;
    bool m_timedOut = false;
};
