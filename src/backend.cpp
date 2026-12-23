#include "backend.h"

#include "bridge.h"
#include "paths.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

Backend::Backend(QObject *parent) : QObject(parent) {
    m_config = Config::load();
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(2000);

    connect(&m_reconnect, &QTimer::timeout, this, &Backend::connectToDaemon);
    connect(&m_client, &DaemonClient::connected, this, [this] {
        if (!m_daemonConnected) {
            m_daemonConnected = true;
            emit daemonConnectedChanged();
        }
        m_client.send("status", {}, [this](bool ok, const QJsonObject &result, const QString &) {
            if (ok)
                applyStatus(TorStatus::fromJson(result));
        });
        m_client.send("logs", {}, [this](bool ok, const QJsonObject &result, const QString &) {
            if (!ok)
                return;
            m_logs.clear();
            const QJsonArray lines = result.value("lines").toArray();
            for (const QJsonValue &value : lines) {
                const QJsonObject entry = value.toObject();
                QVariantMap map;
                map.insert("time", entry.value("time").toString());
                map.insert("level", entry.value("level").toString());
                map.insert("text", entry.value("text").toString());
                m_logs.append(map);
            }
            emit logsChanged();
        });
    });
    connect(&m_client, &DaemonClient::statusEvent, this, &Backend::applyStatus);
    connect(&m_client, &DaemonClient::logEvent, this, &Backend::appendLog);
    connect(&m_client, &DaemonClient::disconnected, this, [this] {
        if (m_daemonConnected) {
            m_daemonConnected = false;
            emit daemonConnectedChanged();
        }
        scheduleReconnect();
    });
    connect(&m_client, &DaemonClient::failed, this, [this](const QString &) {
        if (m_daemonConnected) {
            m_daemonConnected = false;
            emit daemonConnectedChanged();
        }
        scheduleReconnect();
    });
    connect(&m_moat, &MoatClient::finished, this, &Backend::applyMoatResult);

    // Let the QML engine finish constructing before the first socket attempt.
    QTimer::singleShot(0, this, &Backend::connectToDaemon);
}

QStringList Backend::moatTransports() const {
    QStringList available;
    for (const QString &transport : BridgeValidator::availableTransports()) {
        if (transport == "obfs4" || transport == "meek_lite" || transport == "webtunnel"
            || transport == "snowflake")
            available << transport;
    }
    if (available.isEmpty())
        available << QStringLiteral("obfs4");
    return available;
}

void Backend::connectToDaemon() {
    if (m_client.isConnected())
        return;
    m_client.connectToDaemon();
}

void Backend::scheduleReconnect() {
    if (!m_reconnect.isActive())
        m_reconnect.start();
}

void Backend::applyStatus(const TorStatus &status) {
    m_status = status;
    emit statusChanged();
}

void Backend::appendLog(const QJsonObject &entry) {
    QVariantMap map;
    map.insert("time", entry.value("time").toString());
    map.insert("level", entry.value("level").toString());
    map.insert("text", entry.value("text").toString());
    m_logs.append(map);
    while (m_logs.size() > 500)
        m_logs.removeFirst();
    emit logsChanged();
}

void Backend::setNotice(const QString &code, const QString &detail, bool isError) {
    m_noticeCode = code;
    m_noticeDetail = detail;
    m_noticeIsError = isError;
    emit noticeChanged();
}

void Backend::dismissNotice() {
    if (m_noticeCode.isEmpty())
        return;
    m_noticeCode.clear();
    m_noticeDetail.clear();
    m_noticeIsError = false;
    emit noticeChanged();
}

bool Backend::saveConfig() {
    QString error;
    if (!m_config.save(&error)) {
        setNotice(QStringLiteral("save_failed"), error, true);
        return false;
    }
    return true;
}

void Backend::toggle() {
    if (!m_client.isConnected()) {
        setNotice(QStringLiteral("daemon_offline"), {}, true);
        connectToDaemon();
        return;
    }
    m_client.send("toggle", {}, [this](bool ok, const QJsonObject &result, const QString &error) {
        if (!ok) {
            setNotice(error.isEmpty() ? QStringLiteral("daemon_error") : error,
                      result.value("detail").toString(), true);
            return;
        }
        applyStatus(TorStatus::fromJson(result));
    });
}

void Backend::turnOn() {
    if (!m_client.isConnected()) {
        setNotice(QStringLiteral("daemon_offline"), {}, true);
        connectToDaemon();
        return;
    }
    m_client.send("on", {}, [this](bool ok, const QJsonObject &result, const QString &error) {
        if (!ok) {
            setNotice(error.isEmpty() ? QStringLiteral("daemon_error") : error,
                      result.value("detail").toString(), true);
            return;
        }
        applyStatus(TorStatus::fromJson(result));
    });
}

void Backend::turnOff() {
    if (!m_client.isConnected()) {
        setNotice(QStringLiteral("daemon_offline"), {}, true);
        connectToDaemon();
        return;
    }
    m_client.send("off", {}, [this](bool ok, const QJsonObject &result, const QString &error) {
        if (!ok) {
            setNotice(error.isEmpty() ? QStringLiteral("daemon_error") : error,
                      result.value("detail").toString(), true);
            return;
        }
        applyStatus(TorStatus::fromJson(result));
    });
}

void Backend::newIdentity() {
    if (!m_client.isConnected()) {
        setNotice(QStringLiteral("daemon_offline"), {}, true);
        connectToDaemon();
        return;
    }
    m_client.send("newnym", {}, [this](bool ok, const QJsonObject &result, const QString &error) {
        if (!ok) {
            setNotice(error.isEmpty() ? QStringLiteral("newnym_failed") : error,
                      result.value("detail").toString(), true);
            return;
        }
        setNotice(QStringLiteral("newnym_requested"));
    });
}

void Backend::refresh() {
    if (!m_client.isConnected()) {
        connectToDaemon();
        return;
    }
    m_client.send("status", {}, [this](bool ok, const QJsonObject &result, const QString &) {
        if (ok)
            applyStatus(TorStatus::fromJson(result));
    });
}

void Backend::setUseBridges(bool value) {
    if (m_config.useBridges == value)
        return;
    const bool previous = m_config.useBridges;
    m_config.useBridges = value;
    if (!saveConfig()) {
        m_config.useBridges = previous;
        emit configChanged();
        return;
    }
    emit configChanged();
}

void Backend::setAllowLocalNetwork(bool value) {
    if (m_config.allowLocalNetwork == value)
        return;
    const bool previous = m_config.allowLocalNetwork;
    m_config.allowLocalNetwork = value;
    if (!saveConfig()) {
        m_config.allowLocalNetwork = previous;
        emit configChanged();
        return;
    }
    emit configChanged();
}

void Backend::setAllowDirectUdp(bool value) {
    if (m_config.allowDirectUdp == value)
        return;
    const bool previous = m_config.allowDirectUdp;
    m_config.allowDirectUdp = value;
    if (!saveConfig()) {
        m_config.allowDirectUdp = previous;
        emit configChanged();
        return;
    }
    emit configChanged();
}

void Backend::setAllowDirectIpv6(bool value) {
    if (m_config.allowDirectIpv6 == value)
        return;
    const bool previous = m_config.allowDirectIpv6;
    m_config.allowDirectIpv6 = value;
    if (!saveConfig()) {
        m_config.allowDirectIpv6 = previous;
        emit configChanged();
        return;
    }
    emit configChanged();
}

bool Backend::addBridges(const QString &text) {
    const QStringList lines = BridgeValidator::normalizeInput(text);
    if (lines.isEmpty()) {
        setNotice(QStringLiteral("empty_bridges"), {}, true);
        return false;
    }
    for (const QString &line : lines) {
        if (!BridgeValidator::checkLine(line).ok) {
            setNotice(QStringLiteral("invalid_bridge"), line, true);
            return false;
        }
    }
    const Config previous = m_config;
    int added = 0;
    for (const QString &line : lines) {
        if (!m_config.bridges.contains(line)) {
            m_config.bridges << line;
            ++added;
        }
    }
    m_config.useBridges = true;
    if (!saveConfig()) {
        m_config = previous;
        emit configChanged();
        return false;
    }
    emit configChanged();
    if (added == 0)
        setNotice(QStringLiteral("no_new_bridges"));
    else
        setNotice(QStringLiteral("bridges_added"), QString::number(added));
    return true;
}

void Backend::removeBridge(int index) {
    if (index < 0 || index >= m_config.bridges.size())
        return;
    m_config.bridges.removeAt(index);
    if (!saveConfig())
        return;
    emit configChanged();
    setNotice(QStringLiteral("bridge_removed"));
}

void Backend::clearBridges() {
    if (m_config.bridges.isEmpty())
        return;
    const QStringList previous = m_config.bridges;
    m_config.bridges.clear();
    if (!saveConfig()) {
        m_config.bridges = previous;
        return;
    }
    emit configChanged();
    setNotice(QStringLiteral("bridges_cleared"));
}

void Backend::applyBridges() {
    if (!m_client.isConnected()) {
        setNotice(QStringLiteral("daemon_offline"), {}, true);
        connectToDaemon();
        return;
    }
    m_client.send("apply", {}, [this](bool ok, const QJsonObject &result, const QString &error) {
        if (!ok) {
            setNotice(error.isEmpty() ? QStringLiteral("apply_failed") : error,
                      result.value("detail").toString(), true);
            return;
        }
        applyStatus(TorStatus::fromJson(result));
        setNotice(m_status.state == "off" ? QStringLiteral("bridges_saved")
                                          : QStringLiteral("bridges_applied"));
    });
}

void Backend::fetchMoat(const QString &transport) {
    if (m_moatBusy)
        return;
    if (transport.isEmpty())
        return;
    m_moatBusy = true;
    emit moatBusyChanged();
    setNotice(QStringLiteral("moat_requesting"));
    // Moat names its meek transport "meek"; Tor's torrc calls it "meek_lite".
    const QString requested = transport == "meek_lite" ? QStringLiteral("meek") : transport;
    m_moat.fetch({requested});
}

void Backend::applyMoatResult(const QStringList &bridges, const QString &error) {
    m_moatBusy = false;
    emit moatBusyChanged();
    if (!error.isEmpty()) {
        setNotice(QStringLiteral("moat_failed"), error, true);
        return;
    }
    int added = 0;
    for (const QString &raw : bridges) {
        const QString line = BridgeValidator::normalizeLine(raw);
        if (line.isEmpty() || !BridgeValidator::checkLine(line).ok)
            continue;
        if (!m_config.bridges.contains(line)) {
            m_config.bridges << line;
            ++added;
        }
    }
    if (added == 0) {
        setNotice(QStringLiteral("moat_empty"));
        return;
    }
    if (!saveConfig())
        return;
    emit configChanged();
    setNotice(QStringLiteral("bridges_added"), QString::number(added));
}

void Backend::setLanguage(const QString &setting) {
    const QString normalized = (setting == "ru" || setting == "en") ? setting : QStringLiteral("auto");
    if (m_config.language == normalized)
        return;
    m_config.language = normalized;
    if (!saveConfig())
        return;
    emit languageChanged();
}

void Backend::clearLogs() {
    m_logs.clear();
    emit logsChanged();
    if (m_client.isConnected()) {
        m_client.send("clearlogs", {}, [this](bool ok, const QJsonObject &, const QString &error) {
            if (!ok)
                setNotice(error.isEmpty() ? QStringLiteral("daemon_error") : error, {}, true);
        });
    }
}

QString Backend::logsText() const {
    QString text;
    for (const QVariant &value : m_logs) {
        const QVariantMap entry = value.toMap();
        text += entry.value("time").toString() + "  " + entry.value("level").toString() + "  "
                + entry.value("text").toString() + "\n";
    }
    return text;
}

void Backend::copyLogs() {
    if (auto *gui = qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        gui->clipboard()->setText(logsText());
    setNotice(QStringLiteral("logs_copied"));
}
