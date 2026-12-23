#include "daemon.h"

#include "bridge.h"
#include "paths.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTime>
#include <cerrno>
#include <pwd.h>

namespace {
constexpr int kMaxLogs = 500;
constexpr int kStallTimeoutMs = 30000;
constexpr int kMaxControlAttempts = 20;

struct BootstrapInfo {
    int progress = -1;
    QString tag;
    QString summary;
};

BootstrapInfo parseBootstrap(const QString &text) {
    BootstrapInfo info;
    static const QRegularExpression progressRe(QStringLiteral("PROGRESS=(\\d+)"));
    static const QRegularExpression tagRe(QStringLiteral("TAG=([^\\s]+)"));
    static const QRegularExpression summaryRe(QStringLiteral("SUMMARY=\"((?:[^\"\\\\]|\\\\.)*)\""));
    const auto progressMatch = progressRe.match(text);
    if (progressMatch.hasMatch())
        info.progress = progressMatch.captured(1).toInt();
    const auto tagMatch = tagRe.match(text);
    if (tagMatch.hasMatch())
        info.tag = tagMatch.captured(1);
    const auto summaryMatch = summaryRe.match(text);
    if (summaryMatch.hasMatch()) {
        info.summary = summaryMatch.captured(1);
        info.summary.replace("\\\"", "\"");
    }
    return info;
}

QString sudoCommand() {
    const QString override = qEnvironmentVariable("TORMAN_SUDO");
    return override.isEmpty() ? QStringLiteral("/usr/bin/sudo") : override;
}

QString systemctlCommand() {
    const QString override = qEnvironmentVariable("TORMAN_SYSTEMCTL");
    return override.isEmpty() ? QStringLiteral("/usr/bin/systemctl") : override;
}

bool isLogLevel(const QString &token) {
    return token == "DEBUG" || token == "INFO" || token == "NOTICE" || token == "WARN" || token == "ERR";
}
} // namespace

TormanDaemon::TormanDaemon(QObject *parent) : QObject(parent) {
    m_controlRetry.setSingleShot(true);
    m_controlRetry.setInterval(500);
    m_stallTimer.setSingleShot(true);
    m_stallTimer.setInterval(kStallTimeoutMs);
    m_initialTimer.setSingleShot(true);

    connect(&m_controlRetry, &QTimer::timeout, this, &TormanDaemon::connectControl);
    connect(&m_stallTimer, &QTimer::timeout, this, [this] {
        if (m_status.state == "connecting" && m_desiredOn)
            setError(QStringLiteral("bootstrap_failed"), QStringLiteral("timeout waiting for Tor to bootstrap"));
    });
    connect(&m_initialTimer, &QTimer::timeout, this, &TormanDaemon::checkInitialState);

    connect(&m_control, &TorControl::connected, this, &TormanDaemon::onControlConnected);
    connect(&m_control, &TorControl::eventLine, this, &TormanDaemon::onControlEvent);
    connect(&m_control, &TorControl::errorOccurred, this, &TormanDaemon::onControlError);
    connect(&m_control, &TorControl::disconnected, this, &TormanDaemon::onControlDisconnected);

    connect(&m_server, &QLocalServer::newConnection, this, &TormanDaemon::handleNewConnection);
}

TormanDaemon::~TormanDaemon() {
    m_server.close();
    const QList<QLocalSocket *> sockets = m_clients.keys();
    m_clients.clear();
    for (QLocalSocket *socket : sockets) {
        QObject::disconnect(socket, nullptr, this, nullptr);
        socket->abort();
        delete socket;
    }
}

bool TormanDaemon::start(QString *error) {
    if (!Paths::ensureRuntimeDir()) {
        if (error)
            *error = QStringLiteral("cannot create runtime directory");
        return false;
    }
    loadConfig();
    m_status.state = "off";
    m_status.progress = 0;
    m_status.phase = QStringLiteral("Starting");
    m_status.tag = "starting";
    m_status.useBridges = m_config.useBridges;
    m_status.bridgeCount = m_config.bridges.size();
    m_status.language = Paths::resolveLanguage(m_config.language);
    m_status.pid = QCoreApplication::applicationPid();
    m_status.updatedAt = QDateTime::currentMSecsSinceEpoch();

    const QString socket = Paths::socketPath();
    QLocalSocket probe;
    probe.connectToServer(socket);
    if (probe.waitForConnected(150)) {
        probe.disconnectFromServer();
        if (error)
            *error = QStringLiteral("daemon already running");
        return false;
    }
    QLocalServer::removeServer(socket);
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server.listen(socket)) {
        if (error)
            *error = m_server.errorString();
        return false;
    }
    QFile::setPermissions(socket, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    broadcastStatus();
    m_initialTimer.start(0);
    return true;
}

void TormanDaemon::loadConfig() {
    QString error;
    m_config = Config::load(&error);
    if (!error.isEmpty())
        m_status.detail = error;
}

void TormanDaemon::checkInitialState() {
    const int generation = m_generation;
    checkFirewall([this, generation](bool active) {
        if (m_generation != generation)
            return;
        if (!active) {
            m_desiredOn = false;
            m_status.state = "off";
            m_status.progress = 0;
            m_status.phase.clear();
            m_status.tag.clear();
            m_status.errorCode.clear();
            m_status.detail.clear();
            broadcastStatus();
            return;
        }
        m_desiredOn = true;
        setState("connecting");
        m_controlAttempts = 0;
        connectControl();
    });
}

void TormanDaemon::checkFirewall(std::function<void(bool)> done) {
    runHelper({QStringLiteral("/usr/bin/iptables"), QStringLiteral("-t"), QStringLiteral("nat"),
               QStringLiteral("-C"), QStringLiteral("OUTPUT"), QStringLiteral("-j"), QStringLiteral("TOR_TRANS")},
              [done](bool ok, const QString &) { done(ok); });
}

void TormanDaemon::checkTorActive(std::function<void(bool)> done) {
    auto *process = new QProcess(this);
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [process, done](int code, QProcess::ExitStatus status) {
                process->deleteLater();
                done(status == QProcess::NormalExit && code == 0);
            });
    connect(process, &QProcess::errorOccurred, this, [process, done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            done(false);
        }
    });
    process->start(systemctlCommand(), {QStringLiteral("is-active"), QStringLiteral("tor")});
}

void TormanDaemon::runHelper(const QStringList &argv, std::function<void(bool, const QString &)> done) {
    auto *process = new QProcess(this);
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, process, [process] { process->kill(); });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [process, timer, done](int code, QProcess::ExitStatus status) {
                timer->stop();
                const QString out = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
                const QString err = QString::fromUtf8(process->readAllStandardError()).trimmed();
                const bool ok = status == QProcess::NormalExit && code == 0;
                process->deleteLater();
                done(ok, ok ? out : (err.isEmpty() ? QStringLiteral("exit %1").arg(code) : err));
            });
    connect(process, &QProcess::errorOccurred, this, [process, done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            done(false, QStringLiteral("failed to start sudo"));
        }
    });
    timer->start(15000);
    process->start(sudoCommand(), QStringList{QStringLiteral("-n")} + argv);
}

void TormanDaemon::handleNewConnection() {
    while (QLocalSocket *socket = m_server.nextPendingConnection()) {
        m_clients.insert(socket, {});
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { handleClientReady(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] { handleClientGone(socket); });
        // A newly connected client gets the current state right away.
        QJsonObject event;
        event.insert("event", "status");
        event.insert("status", m_status.toJson());
        socket->write(QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n');
        socket->flush();
    }
}

void TormanDaemon::handleClientGone(QLocalSocket *socket) {
    m_clients.remove(socket);
    socket->deleteLater();
}

void TormanDaemon::handleClientReady(QLocalSocket *socket) {
    if (!m_clients.contains(socket))
        return;
    QByteArray &buffer = m_clients[socket];
    buffer += socket->readAll();
    forever {
        const qsizetype newline = buffer.indexOf('\n');
        if (newline < 0)
            break;
        const QByteArray line = buffer.left(newline);
        buffer.remove(0, newline + 1);
        const QJsonDocument document = QJsonDocument::fromJson(line);
        if (document.isObject())
            handleRequest(socket, document.object());
    }
}

void TormanDaemon::reply(QLocalSocket *socket, const QJsonValue &id, bool ok, const QJsonObject &result,
                         const QString &error) {
    if (!socket || !m_clients.contains(socket))
        return;
    QJsonObject response;
    if (!id.isUndefined() && !id.isNull())
        response.insert("id", id);
    response.insert("ok", ok);
    if (!result.isEmpty())
        response.insert("result", result);
    if (!ok)
        response.insert("error", error);
    socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
}

void TormanDaemon::replyError(QLocalSocket *socket, const QJsonValue &id, const QString &code, const QString &detail) {
    QJsonObject result;
    result.insert("code", code);
    result.insert("detail", detail);
    reply(socket, id, false, result, code);
}

void TormanDaemon::sendJson(const QJsonObject &object) {
    const QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        if (it.key()->state() == QLocalSocket::ConnectedState) {
            it.key()->write(line);
            it.key()->flush();
        }
    }
}

void TormanDaemon::broadcastStatus() {
    m_status.pid = QCoreApplication::applicationPid();
    m_status.updatedAt = QDateTime::currentMSecsSinceEpoch();
    m_status.useBridges = m_config.useBridges;
    m_status.bridgeCount = m_config.bridges.size();
    m_status.language = Paths::resolveLanguage(m_config.language);
    QJsonObject event;
    event.insert("event", "status");
    event.insert("status", m_status.toJson());
    sendJson(event);
    StatusStore::save(m_status);
}

void TormanDaemon::appendLog(const QString &level, const QString &text) {
    QJsonObject entry;
    entry.insert("time", QTime::currentTime().toString(QStringLiteral("HH:mm:ss")));
    entry.insert("level", level);
    entry.insert("text", text);
    m_logs.append(entry);
    while (m_logs.size() > kMaxLogs)
        m_logs.removeFirst();
    QJsonObject event;
    event.insert("event", "log");
    event.insert("log", entry);
    sendJson(event);
}

void TormanDaemon::handleRequest(QLocalSocket *socket, const QJsonObject &request) {
    const QJsonValue id = request.value("id");
    const QString cmd = request.value("cmd").toString();
    if (cmd == "status") {
        reply(socket, id, true, m_status.toJson());
    } else if (cmd == "logs") {
        QJsonArray lines;
        for (const QJsonObject &entry : m_logs)
            lines.append(entry);
        QJsonObject result;
        result.insert("lines", lines);
        reply(socket, id, true, result);
    } else if (cmd == "clearlogs") {
        m_logs.clear();
        reply(socket, id, true, {});
    } else if (cmd == "toggle") {
        if (m_status.state == "off") {
            enable();
            reply(socket, id, true, m_status.toJson());
        } else {
            disable();
            reply(socket, id, true, m_status.toJson());
        }
    } else if (cmd == "on") {
        if (m_status.state == "off" || m_status.state == "error")
            enable();
        reply(socket, id, true, m_status.toJson());
    } else if (cmd == "off") {
        disable();
        reply(socket, id, true, m_status.toJson());
    } else if (cmd == "shutdown") {
        QPointer<QLocalSocket> client(socket);
        disable([this, client, id](bool ok, const QString &error) {
            if (!client)
                return;
            if (ok)
                reply(client, id, true, m_status.toJson());
            else
                replyError(client, id, QStringLiteral("stop_failed"), error);
        });
    } else if (cmd == "newnym") {
        if (!m_control.isConnected()) {
            replyError(socket, id, QStringLiteral("not_connected"));
            return;
        }
        m_control.command(QStringLiteral("SIGNAL NEWNYM"), [this, socket, id](bool ok, const QStringList &,
                                                                              const QString &error) {
            if (ok) {
                appendLog("NOTICE", "torman: new circuit requested (NEWNYM)");
                reply(socket, id, true, {});
            } else {
                replyError(socket, id, QStringLiteral("newnym_failed"), error);
            }
        });
    } else if (cmd == "apply") {
        const Config oldConfig = m_config;
        loadConfig();
        const QString bridgeProblem = m_config.useBridges
            ? BridgeValidator::missingTransport(m_config.bridges) : QString();
        if (m_config.useBridges && m_config.bridges.isEmpty()) {
            // Keep the in-memory config as loaded only after reporting, so an
            // invalid manual edit doesn't stop the running tunnel silently.
            m_config = oldConfig;
            replyError(socket, id, QStringLiteral("no_bridges"));
            return;
        }
        if (!bridgeProblem.isEmpty()) {
            m_config = oldConfig;
            replyError(socket, id, QStringLiteral("unsupported_transport"), bridgeProblem);
            return;
        }
        for (const QString &bridge : m_config.useBridges ? m_config.bridges : QStringList{}) {
            const BridgeCheck check = BridgeValidator::checkLine(bridge);
            if (!check.ok) {
                m_config = oldConfig;
                replyError(socket, id, QStringLiteral("invalid_bridge"), bridge);
                return;
            }
        }
        const bool torChanged = oldConfig.useBridges != m_config.useBridges || oldConfig.bridges != m_config.bridges;
        if (torChanged && m_desiredOn && m_status.state == "error") {
            // Fixing the configuration after an error retries the connection.
            enable();
            reply(socket, id, true, m_status.toJson());
        } else if (torChanged && m_control.isConnected()) {
            const int generation = m_generation;
            if (m_desiredOn) {
                m_status.state = "connecting";
                m_status.progress = 0;
                m_status.phase = QStringLiteral("Applying bridges");
                m_status.tag = "applying";
                m_status.errorCode.clear();
                m_status.detail.clear();
                broadcastStatus();
                startStallTimer();
            }
            applyBridgesToTor([this, socket, id, generation](bool ok, const QString &error) {
                if (generation != m_generation) {
                    reply(socket, id, true, m_status.toJson());
                    return;
                }
                if (!ok) {
                    replyError(socket, id, QStringLiteral("apply_failed"), error);
                    return;
                }
                broadcastStatus();
                queryBootstrapPhase();
                reply(socket, id, true, m_status.toJson());
            });
        } else {
            broadcastStatus();
            reply(socket, id, true, m_status.toJson());
        }
    } else {
        replyError(socket, id, QStringLiteral("unknown_command"), cmd);
    }
}

void TormanDaemon::enable() {
    loadConfig();
    // Drop any leftover control connection from a failed attempt so a retry
    // subscribes, re-applies bridges and reads bootstrap status afresh.
    m_desiredOn = false;
    m_controlRetry.stop();
    stopStallTimer();
    if (m_control.isConnected() || m_control.isConnecting()) {
        m_intentionalControlClose = true;
        m_control.disconnectTor();
        m_intentionalControlClose = false;
    }
    const int generation = ++m_generation;
    m_desiredOn = true;
    m_status.progress = 0;
    m_status.phase = QStringLiteral("Starting Tor");
    m_status.tag = "starting";
    m_status.errorCode.clear();
    m_status.detail.clear();
    setState("connecting");

    const bool bridgesProblem = m_config.useBridges && m_config.bridges.isEmpty();
    const QString missing = m_config.useBridges
        ? BridgeValidator::missingTransport(m_config.bridges) : QString();
    for (const QString &bridge : m_config.useBridges ? m_config.bridges : QStringList{}) {
        if (!BridgeValidator::checkLine(bridge).ok) {
            setError(QStringLiteral("invalid_bridge"), bridge);
            return;
        }
    }
    if (bridgesProblem) {
        setError(QStringLiteral("no_bridges"), {});
        return;
    }
    if (!missing.isEmpty()) {
        setError(QStringLiteral("unsupported_transport"), missing);
        return;
    }
    startFirewallAndTor(generation);
}

void TormanDaemon::startFirewallAndTor(int generation) {
    QString uidError;
    const int uid = torUid(&uidError);
    if (uid < 0) {
        setError(QStringLiteral("firewall_failed"), uidError);
        return;
    }
    const QString uidString = QString::number(uid);
    const QString ipt = QStringLiteral("/usr/bin/iptables");
    const QString ip6t = QStringLiteral("/usr/bin/ip6tables");
    QList<Step> steps;
    auto add = [&steps, &ipt](const QStringList &args, bool required, const QString &label = {}) {
        steps.append(Step{QStringList{ipt} + args, required, label});
    };
    add({"-t", "nat", "-N", "TOR_TRANS"}, false);
    add({"-t", "nat", "-F", "TOR_TRANS"}, true);
    add({"-t", "nat", "-A", "TOR_TRANS", "-m", "owner", "--uid-owner", uidString, "-j", "RETURN"}, true);
    add({"-t", "nat", "-A", "TOR_TRANS", "-o", "lo", "-j", "RETURN"}, true);
    add({"-t", "nat", "-A", "TOR_TRANS", "-d", "127.0.0.0/8", "-j", "RETURN"}, true);
    if (m_config.allowLocalNetwork)
        add({"-t", "nat", "-A", "TOR_TRANS", "-d",
             "10.0.0.0/8,172.16.0.0/12,192.168.0.0/16", "-j", "RETURN"}, true);
    add({"-t", "nat", "-A", "TOR_TRANS", "-p", "udp", "--dport", "53", "-j", "REDIRECT",
         "--to-ports", "5353"}, true);
    add({"-t", "nat", "-A", "TOR_TRANS", "-p", "tcp", "--syn", "-j", "REDIRECT", "--to-ports", "9040"}, true);
    add({"-t", "nat", "-D", "OUTPUT", "-j", "TOR_TRANS"}, false);
    add({"-t", "nat", "-I", "OUTPUT", "1", "-j", "TOR_TRANS"}, true);
    add({"-N", "TOR_FILTER"}, false);
    add({"-F", "TOR_FILTER"}, true);
    add({"-A", "TOR_FILTER", "-m", "owner", "--uid-owner", uidString, "-j", "ACCEPT"}, true);
    add({"-A", "TOR_FILTER", "-o", "lo", "-j", "ACCEPT"}, true);
    add({"-A", "TOR_FILTER", "-d", "127.0.0.0/8", "-j", "ACCEPT"}, true);
    if (m_config.allowLocalNetwork)
        add({"-A", "TOR_FILTER", "-d", "10.0.0.0/8,172.16.0.0/12,192.168.0.0/16", "-j", "ACCEPT"}, true);
    if (m_config.allowDirectUdp)
        add({"-A", "TOR_FILTER", "-p", "udp", "-j", "ACCEPT"}, true);
    // Redirected traffic and local Tor ports use loopback, already accepted
    // above. Accepting these destination ports globally would also permit
    // unredirected connections to remote hosts on the same ports.
    add({"-A", "TOR_FILTER", "-j", "DROP"}, true);
    add({"-D", "OUTPUT", "-j", "TOR_FILTER"}, false);
    add({"-I", "OUTPUT", "1", "-j", "TOR_FILTER"}, true);
    steps.append(Step{{ip6t, "-D", "OUTPUT", "-m", "comment", "--comment", "torman-ipv6", "-j", "DROP"}, false, QStringLiteral("ip6_cleanup")});
    if (!m_config.allowDirectIpv6)
        steps.append(Step{{ip6t, "-I", "OUTPUT", "1", "-m", "comment", "--comment", "torman-ipv6", "-j", "DROP"}, true, QStringLiteral("ip6_block")});
    steps.append(Step{{systemctlCommand(), "start", "tor"}, true, QStringLiteral("start_tor")});

    runSteps(steps, 0, generation, [this, generation](bool ok, const QString &error) {
        if (generation != m_generation)
            return;
        if (!ok) {
            setError(QStringLiteral("start_failed"), error);
            return;
        }
        m_controlAttempts = 0;
        connectControl();
    });
}

void TormanDaemon::runSteps(const QList<Step> &steps, int index, int generation,
                            std::function<void(bool, const QString &)> done) {
    if (generation != m_generation) {
        done(false, QStringLiteral("cancelled"));
        return;
    }
    if (index >= steps.size()) {
        done(true, {});
        return;
    }
    const Step step = steps.at(index);
    auto *process = new QProcess(this);
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, process, [process] { process->kill(); });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, timer, steps, index, generation, step, done](int code, QProcess::ExitStatus status) {
                timer->stop();
                const QString out = QString::fromUtf8(process->readAllStandardOutput()).trimmed();
                const QString err = QString::fromUtf8(process->readAllStandardError()).trimmed();
                const bool ok = status == QProcess::NormalExit && code == 0;
                process->deleteLater();
                if (generation != m_generation) {
                    done(false, QStringLiteral("cancelled"));
                    return;
                }
                if (!ok && step.required) {
                    done(false, err.isEmpty() ? QStringLiteral("%1: exit %2").arg(step.label).arg(code) : err);
                    return;
                }
                Q_UNUSED(out)
                runSteps(steps, index + 1, generation, done);
            });
    connect(process, &QProcess::errorOccurred, this, [this, process, timer, steps, index, generation, step, done](
                                                            QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        timer->stop();
        process->deleteLater();
        if (generation != m_generation) {
            done(false, QStringLiteral("cancelled"));
            return;
        }
        if (step.required) {
            done(false, QStringLiteral("failed to start %1").arg(step.argv.value(0)));
            return;
        }
        runSteps(steps, index + 1, generation, done);
    });
    timer->start(15000);
    process->start(sudoCommand(), QStringList{QStringLiteral("-n")} + step.argv);
}

void TormanDaemon::disable(std::function<void(bool, const QString &)> done) {
    const int generation = ++m_generation;
    m_desiredOn = false;
    m_intentionalControlClose = true;
    m_controlRetry.stop();
    stopStallTimer();
    m_controlAttempts = 0;
    m_control.disconnectTor();
    m_intentionalControlClose = false;
    m_config = Config::load();
    m_status.state = "off";
    m_status.progress = 0;
    m_status.phase.clear();
    m_status.tag.clear();
    m_status.errorCode.clear();
    m_status.detail.clear();
    broadcastStatus();

    const QString ipt = QStringLiteral("/usr/bin/iptables");
    const QString ip6t = QStringLiteral("/usr/bin/ip6tables");
    QList<Step> steps;
    auto add = [&steps, &ipt](const QStringList &args) {
        steps.append(Step{QStringList{ipt} + args, false, {}});
    };
    add({"-t", "nat", "-D", "OUTPUT", "-j", "TOR_TRANS"});
    add({"-t", "nat", "-F", "TOR_TRANS"});
    add({"-t", "nat", "-X", "TOR_TRANS"});
    add({"-D", "OUTPUT", "-j", "TOR_FILTER"});
    add({"-F", "TOR_FILTER"});
    add({"-X", "TOR_FILTER"});
    steps.append(Step{{ip6t, "-D", "OUTPUT", "-m", "comment", "--comment", "torman-ipv6", "-j", "DROP"}, false, {}});
    steps.append(Step{{systemctlCommand(), "stop", "tor"}, true, QStringLiteral("stop_tor")});
    runSteps(steps, 0, generation, [this, generation, done](bool ok, const QString &error) {
        if (!ok && generation == m_generation)
            setError(QStringLiteral("stop_failed"), error);
        if (done)
            done(ok, error);
    });
}

void TormanDaemon::setState(const QString &state) {
    m_status.state = state;
    broadcastStatus();
    if (state == "connecting")
        startStallTimer();
    else
        stopStallTimer();
}

void TormanDaemon::setError(const QString &code, const QString &detail) {
    m_status.state = "error";
    m_status.errorCode = code;
    m_status.detail = detail;
    stopStallTimer();
    broadcastStatus();
}

void TormanDaemon::startStallTimer() {
    m_stallTimer.start(kStallTimeoutMs);
}

void TormanDaemon::stopStallTimer() {
    m_stallTimer.stop();
}

void TormanDaemon::connectControl() {
    if (!m_desiredOn || m_status.state == "off")
        return;
    if (m_control.isConnected() || m_control.isConnecting())
        return;
    m_control.connectTor(Paths::controlHost(), quint16(Paths::controlPort()), Paths::controlPassword());
}

void TormanDaemon::onControlError(const QString &error) {
    if (!m_desiredOn)
        return;
    ++m_controlAttempts;
    if (m_controlAttempts < kMaxControlAttempts) {
        m_controlRetry.start();
        return;
    }
    setError(QStringLiteral("control_failed"), error);
}

void TormanDaemon::onControlConnected() {
    m_controlAttempts = 0;
    m_controlWasConnected = true;
    m_control.setEvents({"STATUS_CLIENT", "NOTICE", "WARN", "ERR"}, [this](bool ok, const QStringList &,
                                                                        const QString &error) {
        if (!m_desiredOn)
            return;
        if (!ok) {
            setError(QStringLiteral("control_failed"), error);
            return;
        }
        applyBridgesToTor([this](bool applied, const QString &applyError) {
            if (!m_desiredOn)
                return;
            if (!applied) {
                setError(QStringLiteral("apply_failed"), applyError);
                return;
            }
            queryBootstrapPhase();
        });
    });
}

void TormanDaemon::onControlDisconnected() {
    if (!m_desiredOn || m_intentionalControlClose)
        return;
    m_controlWasConnected = false;
    checkTorActive([this](bool active) {
        if (!m_desiredOn)
            return;
        if (!active) {
            setError(QStringLiteral("tor_stopped"));
            return;
        }
        m_status.progress = 0;
        m_status.phase = QStringLiteral("Connecting");
        m_status.tag = "connecting";
        setState("connecting");
        m_controlAttempts = 0;
        m_controlRetry.start();
    });
}

void TormanDaemon::applyBridgesToTor(std::function<void(bool, const QString &)> done) {
    if (!m_control.isConnected()) {
        broadcastStatus();
        done(true, {});
        return;
    }
    if (m_config.useBridges) {
        if (m_config.bridges.isEmpty()) {
            done(false, QStringLiteral("no bridges configured"));
            return;
        }
        QString command = QStringLiteral("SETCONF UseBridges=1");
        for (const QString &bridge : m_config.bridges)
            command += QStringLiteral(" Bridge=") + TorControl::quoteValue(bridge);
        m_control.command(command, [this, done](bool ok, const QStringList &, const QString &error) {
            if (!ok) {
                done(false, error);
                return;
            }
            done(true, {});
        });
        return;
    }
    m_control.command(QStringLiteral("SETCONF UseBridges=0"), [this, done](bool ok, const QStringList &,
                                                                          const QString &error) {
        if (!ok) {
            done(false, error);
            return;
        }
        m_control.command(QStringLiteral("SETCONF Bridge"), [this, done](bool cleared, const QStringList &,
                                                                        const QString &clearError) {
            Q_UNUSED(cleared)
            Q_UNUSED(clearError)
            broadcastStatus();
            done(true, {});
        });
    });
}

void TormanDaemon::queryBootstrapPhase(std::function<void()> done) {
    if (!m_control.isConnected()) {
        if (done)
            done();
        return;
    }
    m_control.command(QStringLiteral("GETINFO status/bootstrap-phase"),
                      [this, done](bool ok, const QStringList &lines, const QString &) {
        if (ok) {
            for (const QString &line : lines) {
                if (line.startsWith("status/bootstrap-phase=")) {
                    const BootstrapInfo info = parseBootstrap(line.mid(23));
                    if (info.progress >= 0)
                        handleBootstrap(info.progress, info.tag, info.summary);
                    break;
                }
            }
        }
        if (done)
            done();
    });
}

void TormanDaemon::handleBootstrap(int progress, const QString &tag, const QString &summary) {
    progress = qBound(0, progress, 100);
    if (m_status.state == "off")
        return;
    if (m_status.state == "error") {
        // A failed connection stays failed until the user turns it off or
        // repairs the configuration, but the progress is kept current.
        if (progress != m_status.progress || tag != m_status.tag) {
            m_status.progress = progress;
            if (!tag.isEmpty())
                m_status.tag = tag;
            if (!summary.isEmpty())
                m_status.phase = summary;
            broadcastStatus();
        }
        return;
    }
    const bool changed = progress != m_status.progress || tag != m_status.tag;
    m_status.progress = progress;
    if (!tag.isEmpty())
        m_status.tag = tag;
    if (!summary.isEmpty())
        m_status.phase = summary;
    if (progress >= 100 || tag == "done") {
        m_status.state = "on";
        m_status.progress = 100;
        m_status.errorCode.clear();
        m_status.detail.clear();
        m_status.tag = "done";
        if (summary.isEmpty())
            m_status.phase = QStringLiteral("Connected");
        stopStallTimer();
        broadcastStatus();
        return;
    }
    if (m_status.state == "on") {
        // Reconfiguring bridges resets bootstrap; the tunnel isn't ready yet.
        m_status.state = "connecting";
        m_status.errorCode.clear();
        m_status.detail.clear();
    }
    if (m_status.state == "connecting") {
        if (changed)
            startStallTimer();
        broadcastStatus();
    } else if (changed) {
        // Error stays fixed, but progress still updates in the background.
        broadcastStatus();
    }
}

void TormanDaemon::onControlEvent(const QString &line) {
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty())
        return;
    if (trimmed.startsWith("STATUS_CLIENT")) {
        const QString rest = trimmed.mid(QStringLiteral("STATUS_CLIENT").size()).trimmed();
        const QString level = rest.section(' ', 0, 0);
        const QString body = rest.mid(level.size()).trimmed();
        if (body.contains("BOOTSTRAP")) {
            const BootstrapInfo info = parseBootstrap(body);
            if (info.progress >= 0) {
                if (level == "WARN" || level == "ERR") {
                    if (m_status.state == "connecting" && m_desiredOn)
                        setError(QStringLiteral("bootstrap_failed"),
                                 info.summary.isEmpty() ? body : info.summary);
                } else {
                    handleBootstrap(info.progress, info.tag, info.summary);
                }
            }
        }
        return;
    }
    const QString level = trimmed.section(' ', 0, 0);
    if (!isLogLevel(level))
        return;
    const QString text = trimmed.mid(level.size()).trimmed();
    if (text.isEmpty())
        return;
    appendLog(level, text);

    static const QRegularExpression bootRe(QStringLiteral("^Bootstrapped (\\d+)% \\(([^)]+)\\): (.*)$"));
    const auto match = bootRe.match(text);
    if (match.hasMatch()) {
        handleBootstrap(match.captured(1).toInt(), match.captured(2), match.captured(3));
        return;
    }
    if (m_status.state == "connecting" && m_desiredOn) {
        if (text.contains("Problem bootstrapping") || text.contains("Bootstrapping failed"))
            setError(QStringLiteral("bootstrap_failed"), text);
    }
}

int TormanDaemon::torUid(QString *error) {
    bool uidOk = false;
    const int override = qEnvironmentVariableIntValue("TORMAN_TOR_UID", &uidOk);
    if (uidOk && override >= 0)
        return override;
    const passwd *user = ::getpwnam("tor");
    if (!user) {
        if (error)
            *error = QStringLiteral("user 'tor' not found");
        return -1;
    }
    return int(user->pw_uid);
}
