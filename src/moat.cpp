#include "moat.h"

#include "bridge.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace {
constexpr int kMaxResponseBytes = 256 * 1024;
const QString kMoatUrl = QStringLiteral("https://bridges.torproject.org/moat/circumvention/request");
}

MoatClient::MoatClient(QObject *parent) : QObject(parent) {
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(20000);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        m_timedOut = true;
        if (m_reply)
            m_reply->abort();
    });
}

QByteArray MoatClient::buildRequest(const QStringList &transports) {
    QJsonArray transportArray;
    for (const QString &transport : transports)
        transportArray.append(transport);
    QJsonObject request;
    request.insert("type", "request");
    request.insert("version", "0.1.0");
    request.insert("transports", transportArray);
    QJsonObject payload;
    payload.insert("data", QJsonArray{request});
    return QJsonDocument(payload).toJson(QJsonDocument::Compact);
}

static QString jsonScalar(const QJsonValue &value) {
    if (value.isString())
        return value.toString();
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (number == double(qint64(number)))
            return QString::number(qint64(number));
        return QString::number(number);
    }
    if (value.isBool())
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    return {};
}

QByteArray MoatClient::bridgeFromObject(const QJsonObject &object) {
    const QString existing = object.value("bridge").toString();
    if (!existing.isEmpty())
        return BridgeValidator::normalizeLine(existing).toUtf8();

    const QString type = object.value("type").toString(object.value("transport").toString());
    QString address = object.value("address").toString(object.value("ip").toString(object.value("host").toString()));
    const QString port = jsonScalar(object.value("port"));
    if (!port.isEmpty() && !address.endsWith(':' + port) && !address.endsWith(':' + port + ']')) {
        if (address.contains(':') && !address.startsWith('['))
            address = '[' + address + ']';
        address += ':' + port;
    }
    const QString fingerprint = object.value("fingerprint").toString(object.value("id").toString());
    const QString cert = object.value("cert").toString();

    const QStringList reserved{"bridge", "type", "transport", "address", "ip", "host", "port",
                               "fingerprint", "id", "cert"};
    QStringList extras;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (reserved.contains(it.key()))
            continue;
        const QString value = jsonScalar(it.value());
        if (value.isEmpty())
            continue;
        QString key = it.key();
        key.replace('_', '-');
        extras << (key + '=' + value);
    }

    QStringList parts;
    if (!type.isEmpty())
        parts << type;
    if (!address.isEmpty())
        parts << address;
    if (!fingerprint.isEmpty())
        parts << fingerprint;
    if (!cert.isEmpty())
        parts << (QStringLiteral("cert=") + cert);
    parts << extras;
    return BridgeValidator::normalizeLine(parts.join(' ')).toUtf8();
}

static QStringList bridgesFromArray(const QJsonArray &array) {
    QStringList result;
    for (const QJsonValue &value : array) {
        QString line;
        if (value.isString())
            line = BridgeValidator::normalizeLine(value.toString());
        else if (value.isObject())
            line = QString::fromUtf8(MoatClient::bridgeFromObject(value.toObject()));
        if (!line.isEmpty() && !result.contains(line) && result.size() < 200)
            result << line;
    }
    return result;
}

QStringList MoatClient::parseResponse(const QByteArray &body, QString *error) {
    if (body.size() > kMaxResponseBytes) {
        if (error)
            *error = QStringLiteral("Moat response too large");
        return {};
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = QStringLiteral("Moat returned invalid JSON");
        return {};
    }
    const QJsonObject root = document.object();
    QStringList bridges;
    const QJsonValue data = root.value("data");
    if (data.isArray()) {
        for (const QJsonValue &entry : data.toArray()) {
            if (!entry.isObject())
                continue;
            const QJsonObject object = entry.toObject();
            for (const QString &key : {QStringLiteral("bridges"), QStringLiteral("bridge_strings")}) {
                const QJsonValue value = object.value(key);
                if (value.isArray()) {
                    for (const QString &line : bridgesFromArray(value.toArray())) {
                        if (!bridges.contains(line))
                            bridges << line;
                    }
                }
            }
        }
    } else if (data.isObject()) {
        const QJsonObject object = data.toObject();
        for (const QString &key : {QStringLiteral("bridges"), QStringLiteral("bridge_strings")}) {
            const QJsonValue value = object.value(key);
            if (value.isArray()) {
                for (const QString &line : bridgesFromArray(value.toArray())) {
                    if (!bridges.contains(line))
                        bridges << line;
                }
            }
        }
    }
    if (bridges.isEmpty()) {
        if (error) {
            const QJsonObject rootError = root.value("error").toObject();
            const QString message = rootError.value("message").toString(root.value("error").toString());
            *error = message.isEmpty() ? QStringLiteral("Moat returned no bridges") : message;
        }
        return {};
    }
    return bridges;
}

void MoatClient::fetch(const QStringList &transports) {
    if (QNetworkReply *previous = m_reply) {
        m_reply = nullptr;
        previous->disconnect(this);
        previous->abort();
        previous->deleteLater();
    }
    QNetworkRequest request{QUrl(kMoatUrl)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/vnd.api+json"));
    request.setRawHeader("Accept", "application/vnd.api+json");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("torman/1.0"));
    request.setTransferTimeout(20000);

    QStringList unique;
    for (const QString &transport : transports) {
        if (!transport.isEmpty() && !unique.contains(transport))
            unique << transport;
    }
    if (unique.isEmpty())
        unique << QStringLiteral("obfs4");

    m_timedOut = false;
    m_reply = m_network.post(request, buildRequest(unique));
    QNetworkReply *reply = m_reply;
    connect(reply, &QNetworkReply::downloadProgress, this, [this, reply](qint64 received, qint64 total) {
        if (m_reply != reply)
            return;
        if (received > kMaxResponseBytes || total > kMaxResponseBytes) {
            m_reply = nullptr;
            m_timeout.stop();
            reply->abort();
            emit finished({}, QStringLiteral("Moat response too large"));
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_reply != reply) {
            reply->deleteLater();
            return;
        }
        m_reply = nullptr;
        m_timeout.stop();
        const QByteArray body = reply->readAll();
        const auto networkError = reply->error();
        const QString networkMessage = reply->errorString();
        reply->deleteLater();
        if (networkError != QNetworkReply::NoError) {
            emit finished({}, m_timedOut ? QStringLiteral("Moat request timed out") : networkMessage);
            return;
        }
        QString error;
        const QStringList bridges = parseResponse(body, &error);
        emit finished(bridges, error);
    });
    m_timeout.start();
}
