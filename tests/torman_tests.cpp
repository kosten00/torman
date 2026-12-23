#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <utility>

#include "backend.h"
#include "bridge.h"
#include "config.h"
#include "daemon.h"
#include "daemonclient.h"
#include "moat.h"
#include "paths.h"
#include "status.h"
#include "theme.h"
#include "torcontrol.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFileInfo info(path);
    QDir().mkpath(info.absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

bool writeExecutable(const QString &path, const QByteArray &contents) {
    return write(path, contents)
        && QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                          | QFileDevice::ExeOwner);
}

QString readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

QByteArray shellQuote(const QString &value) {
    QString escaped = value;
    escaped.replace('\'', QStringLiteral("'\\''"));
    return '\'' + escaped.toUtf8() + '\'';
}

class EnvGuard {
public:
    ~EnvGuard() {
        for (auto it = m_saved.begin(); it != m_saved.end(); ++it) {
            if (it.value().wasSet)
                qputenv(it.key().constData(), it.value().value);
            else
                qunsetenv(it.key().constData());
        }
    }

    void set(const char *name, const QByteArray &value) {
        save(name);
        qputenv(name, value);
    }

    void unset(const char *name) {
        save(name);
        qunsetenv(name);
    }

private:
    struct Saved {
        bool wasSet = false;
        QByteArray value;
    };

    void save(const char *name) {
        const QByteArray key(name);
        if (!m_saved.contains(key))
            m_saved.insert(key, {qEnvironmentVariableIsSet(name), qgetenv(name)});
    }

    QHash<QByteArray, Saved> m_saved;
};

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// A temporary Tor ControlPort that speaks just enough of the protocol for
// torman's daemon to authenticate, subscribe to events, set bridges, ask for
// bootstrap progress and send NEWNYM.
class FakeTorServer : public QObject {
public:
    FakeTorServer() {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (auto *socket = m_server.nextPendingConnection()) {
                m_clients << socket;
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readClient(socket); });
                connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
                    m_clients.removeAll(socket);
                    m_buffers.remove(socket);
                    socket->deleteLater();
                });
            }
        });
    }

    ~FakeTorServer() override {
        for (QTcpSocket *socket : std::as_const(m_clients))
            QObject::disconnect(socket, nullptr, this, nullptr);
    }

    bool listen() { return m_server.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return m_server.serverPort(); }

    bool sawCommand(const QString &prefix) const { return countCommands(prefix) > 0; }

    int countCommands(const QString &prefix) const {
        int count = 0;
        for (const QString &command : commands)
            if (command.startsWith(prefix))
                ++count;
        return count;
    }

    void pushEvent(const QString &payload) {
        for (QTcpSocket *socket : m_clients) {
            if (socket->state() != QAbstractSocket::ConnectedState)
                continue;
            socket->write("650 " + payload.toUtf8() + "\r\n");
            socket->flush();
        }
    }

    QStringList commands;
    int phaseProgress = 35;
    QString phaseTag = QStringLiteral("handshake");
    QString phaseSummary = QStringLiteral("Handshaking");
    QString password = QStringLiteral("secret");

private:
    void readClient(QTcpSocket *socket) {
        QByteArray &buffer = m_buffers[socket];
        buffer += socket->readAll();
        forever {
            const qsizetype newline = buffer.indexOf('\n');
            if (newline < 0)
                break;
            QByteArray line = buffer.left(newline);
            buffer.remove(0, newline + 1);
            if (line.endsWith('\r'))
                line.chop(1);
            if (!line.isEmpty())
                handle(socket, QString::fromUtf8(line));
        }
    }

    void handle(QTcpSocket *socket, const QString &line) {
        commands << line;
        auto reply = [socket](const QByteArray &data) {
            socket->write(data);
            socket->flush();
        };
        if (line.startsWith("AUTHENTICATE ")) {
            QString pass = line.mid(13).trimmed();
            if (pass.startsWith('"') && pass.endsWith('"'))
                pass = pass.mid(1, pass.size() - 2);
            reply(pass == password ? QByteArray("250 OK\r\n") : QByteArray("515 Authentication failed\r\n"));
        } else if (line == "GETINFO status/bootstrap-phase") {
            const QByteArray body = "250-status/bootstrap-phase=NOTICE BOOTSTRAP PROGRESS="
                + QByteArray::number(phaseProgress) + " TAG=" + phaseTag.toUtf8()
                + " SUMMARY=\"" + phaseSummary.toUtf8() + "\"\r\n250 OK\r\n";
            reply(body);
        } else {
            reply("250 OK\r\n");
        }
    }

    QTcpServer m_server;
    QList<QTcpSocket *> m_clients;
    QHash<QTcpSocket *, QByteArray> m_buffers;
};

bool installFakeHelpers(const QString &dir, const QString &logFile, QString *sudoPath, QString *systemctlPath) {
    *sudoPath = dir + "/sudo";
    *systemctlPath = dir + "/systemctl";
    const QByteArray fakeSudo = QByteArray("#!/bin/bash\n")
        + "echo \"$*\" >> " + shellQuote(logFile) + "\n"
        + "if [ \"${1:-}\" = \"-n\" ]; then shift; fi\n"
        + "if [[ \" $* \" == *\" -C \"* ]]; then exit 1; fi\n"
        + "case \"${1:-}\" in\n"
        + "  */iptables|*/ip6tables) exit 0;;\n"
        + "esac\n"
        + "exec \"$@\"\n";
    const QByteArray fakeSystemctl = QByteArray("#!/bin/bash\n")
        + "echo \"systemctl $*\" >> " + shellQuote(logFile) + "\n"
        + "if [ \"${1:-}\" = \"is-active\" ]; then exit 1; fi\n"
        + "exit 0\n";
    return writeExecutable(*sudoPath, fakeSudo) && writeExecutable(*systemctlPath, fakeSystemctl);
}

void setOfflineEnv(EnvGuard &env, const QString &dir) {
    env.set("TORMAN_CONFIG_DIR", (dir + "/config").toUtf8());
    env.set("TORMAN_RUNTIME_DIR", (dir + "/run").toUtf8());
    env.set("TORMAN_OMARCHY_LANGUAGE_FILE", (dir + "/language").toUtf8());
    env.unset("TORMAN_CONTROL_PORT");
    env.unset("TORMAN_CONTROL_PASSWORD");
    env.unset("TORMAN_SUDO");
    env.unset("TORMAN_SYSTEMCTL");
    env.unset("TORMAN_TOR_UID");
}

} // namespace

class TormanTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    // ── Bridges ─────────────────────────────────────────────────────────
    void bridgeNormalizesLines() {
        QCOMPARE(BridgeValidator::normalizeLine("  Bridge   obfs4   1.2.3.4:443   FP  cert=x  "),
                 QString("obfs4 1.2.3.4:443 FP cert=x"));
        QCOMPARE(BridgeValidator::normalizeLine("meek 1.2.3.4:443 FP url=https://example"),
                 QString("meek_lite 1.2.3.4:443 FP url=https://example"));
        QCOMPARE(BridgeValidator::normalizeLine("1.2.3.4:443 FP cert=x"),
                 QString("1.2.3.4:443 FP cert=x"));
        const QStringList pasted = BridgeValidator::normalizeInput(
            "Bridge obfs4 1.2.3.4:443 FP cert=x\r\n\n  \n1.2.3.4:443 FP\n");
        QCOMPARE(pasted, QStringList({"obfs4 1.2.3.4:443 FP cert=x", "1.2.3.4:443 FP"}));
    }

    void bridgeValidationRules() {
        for (const QString &good : {
                 QStringLiteral("obfs4 1.2.3.4:443 FP cert=abc iat-mode=0"),
                 QStringLiteral("Bridge obfs4 1.2.3.4:443 FP"),
                 QStringLiteral("meek_lite 1.2.3.4:80 FP url=https://example"),
                 QStringLiteral("webtunnel 1.2.3.4:443 FP url=https://example"),
                 QStringLiteral("snowflake 1.2.3.4:443 FP"),
                 QStringLiteral("1.2.3.4:443 FP cert=x"),
             })
            QVERIFY2(BridgeValidator::checkLine(good).ok, qPrintable(good));

        auto codeOf = [](const QString &line) { return BridgeValidator::checkLine(line).code; };
        QCOMPARE(codeOf(""), QString("empty"));
        QCOMPARE(codeOf("   Bridge   "), QString("empty"));
        QCOMPARE(codeOf(QString(1025, 'a')), QString("too_long"));
        QCOMPARE(codeOf("obfs4 1.2.3.4:443 FP \"x\""), QString("bad_chars"));
        QCOMPARE(codeOf("obfs4 1.2.3.4:443 FP \\x"), QString("bad_chars"));
        QCOMPARE(codeOf(QString("obfs4 1.2.3.4:443 FP") + QChar(1)), QString("bad_chars"));
        QCOMPARE(codeOf(QString("obfs4 1.2.3.4:443 FP\nsecond")), QString("bad_chars"));
        QCOMPARE(codeOf("obfs4"), QString("too_few_tokens"));
        QCOMPARE(codeOf("obfs4 1.2.3.4:443"), QString("too_few_tokens"));
        QCOMPARE(BridgeValidator::checkLine("bogus 1.2.3.4:443 FP").detail, QString("bogus"));
        QCOMPARE(codeOf("bogus 1.2.3.4:443 FP"), QString("unknown_transport"));
        QCOMPARE(BridgeValidator::checkLine("obfs4 1.2.3.4 FP").detail, QString("1.2.3.4"));
        QCOMPARE(codeOf("obfs4 1.2.3.4 FP"), QString("bad_address"));
        QCOMPARE(codeOf("obfs4 :443 FP"), QString("bad_address"));

        QCOMPARE(BridgeValidator::transportOf("obfs4 1.2.3.4:443 FP"), QString("obfs4"));
        QCOMPARE(BridgeValidator::transportOf("Bridge snowflake 1.2.3.4:443 FP"), QString("snowflake"));
        QCOMPARE(BridgeValidator::transportOf("1.2.3.4:443 FP"), QString());
        QCOMPARE(BridgeValidator::transportOf("meek 1.2.3.4:443 FP"), QString("meek_lite"));

        const QStringList available = BridgeValidator::availableTransports();
        for (const QString &transport : {QStringLiteral("obfs4"), QStringLiteral("webtunnel"),
                                         QStringLiteral("snowflake")}) {
            const QString line = transport + QStringLiteral(" 1.2.3.4:443 FP");
            QCOMPARE(BridgeValidator::missingTransport({line}),
                     available.contains(transport) ? QString() : transport);
        }
        QCOMPARE(BridgeValidator::missingTransport({"1.2.3.4:443 FP"}), QString());
    }

    // ── Configuration and paths ─────────────────────────────────────────
    void configDefaultsAndRoundTrip() {
        QTemporaryDir dir;
        EnvGuard env;
        env.set("TORMAN_CONFIG_DIR", (dir.path() + "/config").toUtf8());

        QString error;
        QVERIFY(Config::defaults() == Config::load(&error));
        QVERIFY(error.isEmpty());

        Config config;
        config.useBridges = true;
        config.allowLocalNetwork = false;
        config.allowDirectUdp = false;
        config.allowDirectIpv6 = false;
        config.bridges = {"obfs4 1.2.3.4:443 FP cert=x", "1.2.3.4:443 FP"};
        config.language = "ru";
        QVERIFY2(config.save(&error), qPrintable(error));

        const QFile::Permissions permissions = QFile::permissions(Paths::configFile());
        QVERIFY(permissions & QFileDevice::ReadOwner);
        QVERIFY(permissions & QFileDevice::WriteOwner);
        QVERIFY(!(permissions & (QFileDevice::ReadGroup | QFileDevice::WriteGroup
                                 | QFileDevice::ReadOther | QFileDevice::WriteOther)));

        const QJsonObject saved = QJsonDocument::fromJson(readFile(Paths::configFile()).toUtf8()).object();
        QCOMPARE(saved.value("version").toInt(), 1);
        QCOMPARE(saved.value("useBridges").toBool(), true);
        QCOMPARE(saved.value("allowLocalNetwork").toBool(true), false);
        QCOMPARE(saved.value("allowDirectUdp").toBool(true), false);
        QCOMPARE(saved.value("allowDirectIpv6").toBool(true), false);
        QCOMPARE(saved.value("language").toString(), QString("ru"));
        QCOMPARE(saved.value("bridges").toArray().size(), 2);

        const Config loaded = Config::load(&error);
        QVERIFY(error.isEmpty());
        QVERIFY(loaded == config);

        // Unknown values are sanitized rather than rejecting the file.
        QVERIFY(write(Paths::configFile(),
                      R"({"version":1,"useBridges":true,"language":"xx",)"
                      R"("bridges":["Bridge obfs4 1.2.3.4:443 FP","obfs4 1.2.3.4:443 FP",42,""]})"));
        const Config sanitized = Config::load(&error);
        QVERIFY(error.isEmpty());
        QVERIFY(sanitized.allowLocalNetwork);
        QCOMPARE(sanitized.language, QString("auto"));
        QCOMPARE(sanitized.bridges, QStringList({"obfs4 1.2.3.4:443 FP"}));

        Config invalidLanguage;
        invalidLanguage.language = "fr";
        QVERIFY(invalidLanguage.save(&error));
        QCOMPARE(Config::load().language, QString("auto"));

        QVERIFY(write(Paths::configFile(), "{bad json"));
        QCOMPARE(Config::load(&error), Config::defaults());
        QVERIFY(!error.isEmpty());
    }

    void configReportsSaveErrors() {
        QTemporaryDir dir;
        EnvGuard env;
        const QString blocked = dir.path() + "/not-a-directory";
        QVERIFY(write(blocked, "x"));
        env.set("TORMAN_CONFIG_DIR", blocked.toUtf8());
        QString error;
        QVERIFY(!Config::defaults().save(&error));
        QVERIFY(!error.isEmpty());
    }

    void pathsResolveLanguage() {
        QTemporaryDir dir;
        EnvGuard env;
        const QString languageFile = dir.path() + "/language";
        env.set("TORMAN_OMARCHY_LANGUAGE_FILE", languageFile.toUtf8());

        env.set("TORMAN_OMARCHY_LANGUAGE_FILE", languageFile.toUtf8());
        QVERIFY(write(languageFile, "ru-RU\n"));
        QCOMPARE(Paths::resolveLanguage("auto"), QString("ru"));
        QCOMPARE(Paths::resolveLanguage(""), QString("ru"));
        QCOMPARE(Paths::resolveLanguage("en"), QString("en"));
        QCOMPARE(Paths::resolveLanguage("ru"), QString("ru"));

        QVERIFY(write(languageFile, "de_DE\n"));
        QCOMPARE(Paths::resolveLanguage("auto"), QString("en"));
        QFile::remove(languageFile);
        QCOMPARE(Paths::resolveLanguage("auto"), QString("en"));
    }

    void statusJsonAndStore() {
        TorStatus status;
        status.state = "connecting";
        status.progress = 42;
        status.phase = "Handshaking";
        status.tag = "handshake";
        status.errorCode = "bootstrap_failed";
        status.detail = "stuck";
        status.useBridges = true;
        status.bridgeCount = 3;
        status.language = "ru";
        status.updatedAt = 1234567;
        status.pid = 4242;
        QVERIFY(TorStatus::fromJson(status.toJson()).toJson() == status.toJson());

        QJsonObject bad;
        bad.insert("state", "weird");
        bad.insert("progress", 250);
        bad.insert("language", "xx");
        const TorStatus clamped = TorStatus::fromJson(bad);
        QCOMPARE(clamped.state, QString("off"));
        QCOMPARE(clamped.progress, 100);
        QCOMPARE(clamped.language, QString("en"));
        bad.insert("progress", -3);
        QCOMPARE(TorStatus::fromJson(bad).progress, 0);

        QTemporaryDir dir;
        EnvGuard env;
        env.set("TORMAN_RUNTIME_DIR", (dir.path() + "/run").toUtf8());
        bool ok = false;
        const TorStatus missing = StatusStore::load(&ok);
        QVERIFY(!ok);
        QCOMPARE(missing.state, QString("off"));

        StatusStore::save(status);
        const TorStatus loaded = StatusStore::load(&ok);
        QVERIFY(ok);
        QCOMPARE(loaded.toJson(), status.toJson());
        const QFile::Permissions permissions = QFile::permissions(Paths::stateFile());
        QVERIFY(permissions & QFileDevice::ReadOwner);
        QVERIFY(!(permissions & QFileDevice::ReadGroup));
        QVERIFY(StatusStore::processAlive(QCoreApplication::applicationPid()));
        QVERIFY(!StatusStore::processAlive(0));
        QVERIFY(!StatusStore::processAlive(-1));
    }

    // ── Moat ────────────────────────────────────────────────────────────
    void moatRequestAndResponses() {
        const QJsonObject request = QJsonDocument::fromJson(MoatClient::buildRequest({"obfs4", "meek"})).object();
        const QJsonArray data = request.value("data").toArray();
        QCOMPARE(data.size(), 1);
        const QJsonObject entry = data.first().toObject();
        QCOMPARE(entry.value("type").toString(), QString("request"));
        QCOMPARE(entry.value("version").toString(), QString("0.1.0"));
        QCOMPARE(entry.value("transports").toArray(), QJsonArray({"obfs4", "meek"}));

        QString error;
        const QStringList strings = MoatClient::parseResponse(
            R"({"data":[{"type":"bridges","bridges":["Bridge obfs4 1.2.3.4:443 FP cert=a",)"
            R"("obfs4 1.2.3.4:443 FP cert=a","snowflake 5.6.7.8:443 FP"]}]})",
            &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(strings, QStringList({"obfs4 1.2.3.4:443 FP cert=a", "snowflake 5.6.7.8:443 FP"}));

        const QStringList objects = MoatClient::parseResponse(
            R"({"data":[{"bridges":[)"
            R"({"type":"obfs4","ip":"1.2.3.4","port":443,"fingerprint":"ABCD","cert":"dead+beef","iat-mode":0},)"
            R"({"type":"webtunnel","address":"[2001:db8::1]:443","port":443,"fingerprint":"FFFF","url":"https://example"})"
            R"(]}]})",
            &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(objects, QStringList({"obfs4 1.2.3.4:443 ABCD cert=dead+beef iat-mode=0",
                                       "webtunnel [2001:db8::1]:443 FFFF url=https://example"}));

        QVERIFY(MoatClient::parseResponse("not json", &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(MoatClient::parseResponse("{}", &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(MoatClient::parseResponse(R"({"error":{"message":"rate limited"}})", &error).isEmpty());
        QCOMPARE(error, QString("rate limited"));
        QVERIFY(MoatClient::parseResponse(QByteArray(257 * 1024, 'x'), &error).isEmpty());
        QVERIFY(!error.isEmpty());

        QCOMPARE(QString::fromUtf8(MoatClient::bridgeFromObject(
                     QJsonObject{{"bridge", "Bridge obfs4 1.2.3.4:443 FP"}})),
                 QString("obfs4 1.2.3.4:443 FP"));
    }

    // ── Theme (starter) ─────────────────────────────────────────────────
    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    // ── Translator ──────────────────────────────────────────────────────
    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void translatorOverrideWinsOverLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"Save": "Save"})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"Save": "Сохранить"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("ru"));
        QCOMPARE(translator.languageOverride(), QString("auto"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Сохранить"));

        translator.setLanguageOverride("en");
        QCOMPARE(translator.languageOverride(), QString("en"));
        QCOMPARE(translator.language(), QString("en"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Save"));

        translator.setLanguageOverride("ru");
        QCOMPARE(translator.language(), QString("ru"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Сохранить"));

        translator.setLanguageOverride("not-a-language");
        QCOMPARE(translator.languageOverride(), QString("auto"));
        QCOMPARE(translator.language(), QString("ru"));
    }

    // ── Catalogs and plugin ─────────────────────────────────────────────
    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        const QJsonObject russian = readCatalog(folder + "/ru.json");
        for (const QString &key : english.keys())
            if (!russian.contains(key))
                problems << "ru.json misses: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void pluginManifestAndCatalogs() {
        const QString pluginDir = QFileInfo(QFINDTESTDATA("../plugin/kv.tor-manager/manifest.json")).absolutePath();
        QVERIFY(!pluginDir.isEmpty());
        const QJsonObject manifest = readCatalog(pluginDir + "/manifest.json");
        QCOMPARE(manifest.value("schemaVersion").toInt(), 1);
        QCOMPARE(manifest.value("id").toString(), QString("kv.tor-manager"));
        QVERIFY(manifest.value("kinds").toArray().contains("bar-widget"));
        QCOMPARE(manifest.value("entryPoints").toObject().value("barWidget").toString(), QString("BarWidget.qml"));
        QCOMPARE(manifest.value("barWidget").toObject().value("defaultSection").toString(), QString("right"));

        const QString qml = readFile(pluginDir + "/BarWidget.qml");
        QVERIFY(qml.contains("🧅"));
        QVERIFY(qml.contains("tormanPath"));
        const QJsonObject english = readCatalog(pluginDir + "/i18n/en.json");
        const QJsonObject russian = readCatalog(pluginDir + "/i18n/ru.json");
        QVERIFY(!english.isEmpty());
        QCOMPARE(english.keys(), russian.keys());
        for (const QString &key : english.keys()) {
            QVERIFY2(!russian.value(key).toString().isEmpty(), qPrintable(key));
            QCOMPARE(placeholders(russian.value(key).toString()), placeholders(english.value(key).toString()));
        }
        static const QRegularExpression used("strings\\.t\\(\"([^\"]+)\"\\)");
        for (auto it = used.globalMatch(qml); it.hasNext();) {
            const QString key = it.next().captured(1);
            QVERIFY2(english.contains(key), qPrintable("plugin string missing from en.json: " + key));
            QVERIFY2(russian.contains(key), qPrintable("plugin string missing from ru.json: " + key));
        }
    }

    // ── Daemon + ControlPort integration (fake Tor, fake sudo) ──────────
    void realTorControlPortOffline() {
        const QString torBinary = QStandardPaths::findExecutable("tor");
        if (torBinary.isEmpty())
            QSKIP("Tor is not installed; real ControlPort integration test skipped");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString password = QStringLiteral("torman-test-password");
        QProcess hash;
        hash.start(torBinary, {"--hash-password", password});
        QVERIFY(hash.waitForFinished(10000));
        QCOMPARE(hash.exitCode(), 0);
        const QString hashed = QString::fromUtf8(hash.readAllStandardOutput()).trimmed();
        QVERIFY(hashed.startsWith("16:"));

        const QString portFile = dir.path() + "/control-port";
        const QString torrc = dir.path() + "/torrc";
        QVERIFY(write(torrc, ""));
        QProcess tor;
        tor.setProcessChannelMode(QProcess::MergedChannels);
        tor.start(torBinary, {"-f", torrc, "--DataDirectory", dir.path() + "/data",
                              "--SocksPort", "0", "--DisableNetwork", "1",
                              "--ControlPort", "auto", "--ControlPortWriteToFile", portFile,
                              "--HashedControlPassword", hashed});
        QVERIFY(tor.waitForStarted(5000));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(portFile) || tor.state() == QProcess::NotRunning, 10000);
        QVERIFY2(QFile::exists(portFile), tor.readAll().constData());
        const QString address = readFile(portFile).trimmed();
        const int port = address.section(':', -1).toInt();
        QVERIFY(port > 0 && port <= 65535);

        TorControl control;
        QString error;
        connect(&control, &TorControl::errorOccurred, this, [&error](const QString &message) { error = message; });
        control.connectTor("127.0.0.1", quint16(port), password);
        QTRY_VERIFY_WITH_TIMEOUT(control.isConnected() || !error.isEmpty(), 5000);
        QVERIFY2(control.isConnected(), qPrintable(error));

        bool done = false;
        bool ok = false;
        QStringList response;
        control.command("GETINFO status/bootstrap-phase", [&](bool success, const QStringList &lines, const QString &failure) {
            ok = success;
            response = lines;
            error = failure;
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
        QVERIFY2(ok, qPrintable(error));
        QVERIFY(response.join('\n').contains("status/bootstrap-phase="));

        done = false;
        control.command("SETCONF UseBridges=0", [&](bool success, const QStringList &, const QString &failure) {
            ok = success;
            error = failure;
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
        QVERIFY2(ok, qPrintable(error));
        control.disconnectTor();
        tor.terminate();
        QVERIFY(tor.waitForFinished(5000));
    }

    void daemonToggleReportsProgressAndNewnym() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EnvGuard env;
        setOfflineEnv(env, dir.path());
        const QString helperLog = dir.path() + "/helpers.log";
        QString sudoPath, systemctlPath;
        QVERIFY(installFakeHelpers(dir.path(), helperLog, &sudoPath, &systemctlPath));
        QVERIFY(write(dir.path() + "/language", "en\n"));
        env.set("TORMAN_SUDO", sudoPath.toUtf8());
        env.set("TORMAN_SYSTEMCTL", systemctlPath.toUtf8());
        env.set("TORMAN_TOR_UID", "1234");
        env.set("TORMAN_CONTROL_PASSWORD", "secret");

        Config strictConfig;
        strictConfig.allowDirectUdp = false;
        strictConfig.allowDirectIpv6 = false;
        QVERIFY(strictConfig.save());

        FakeTorServer tor;
        QVERIFY(tor.listen());
        env.set("TORMAN_CONTROL_PORT", QByteArray::number(tor.port()));

        auto daemon = std::make_unique<TormanDaemon>();
        QString error;
        QVERIFY2(daemon->start(&error), qPrintable(error));
        DaemonClient client;
        client.connectToDaemon();
        QTRY_VERIFY_WITH_TIMEOUT(client.isConnected(), 4000);

        TorStatus status;
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            const DaemonResponse response = client.sendSync("status");
            status = TorStatus::fromJson(response.result);
            return response.ok && status.state == "off" && status.phase.isEmpty() && status.tag.isEmpty();
        }()), 4000);
        QVERIFY(readFile(helperLog).contains("-C"));

        TorStatus latest;
        connect(&client, &DaemonClient::statusEvent, this, [&latest](const TorStatus &value) { latest = value; });

        DaemonResponse response = client.sendSync("toggle");
        QVERIFY2(response.ok, qPrintable(response.error));
        QCOMPARE(TorStatus::fromJson(response.result).state, QString("connecting"));

        QTRY_VERIFY_WITH_TIMEOUT(tor.sawCommand("AUTHENTICATE \"secret\""), 5000);
        QVERIFY(readFile(helperLog).contains("-A TOR_FILTER -d 10.0.0.0/8,172.16.0.0/12,192.168.0.0/16 -j ACCEPT"));
        QVERIFY(readFile(helperLog).contains("-I OUTPUT 1 -m comment --comment torman-ipv6 -j DROP"));
        QVERIFY(!readFile(helperLog).contains("-A TOR_FILTER -p tcp --dport 9050 -j ACCEPT"));
        QVERIFY(!readFile(helperLog).contains("-A TOR_FILTER -p tcp --dport 9040 -j ACCEPT"));
        QVERIFY(!readFile(helperLog).contains("-A TOR_FILTER -p udp --dport 5353 -j ACCEPT"));
        QTRY_VERIFY_WITH_TIMEOUT(tor.sawCommand("SETEVENTS STATUS_CLIENT NOTICE WARN ERR"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(tor.sawCommand("SETCONF UseBridges=0"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(tor.sawCommand("SETCONF Bridge"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(tor.sawCommand("GETINFO status/bootstrap-phase"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "connecting" && latest.progress == 35, 5000);
        QCOMPARE(latest.phase, QString("Handshaking"));
        QCOMPARE(latest.tag, QString("handshake"));

        // A Tor log line is recorded and updates bootstrap progress.
        tor.pushEvent("NOTICE Bootstrapped 60% (requesting_descriptors): Requesting relay descriptors");
        QTRY_VERIFY_WITH_TIMEOUT(latest.progress == 60, 5000);
        QCOMPARE(latest.phase, QString("Requesting relay descriptors"));
        const DaemonResponse logs = client.sendSync("logs");
        QVERIFY(logs.ok);
        bool foundLog = false;
        for (const QJsonValue &value : logs.result.value("lines").toArray()) {
            if (value.toObject().value("text").toString().contains("Bootstrapped 60%")) {
                foundLog = true;
                QCOMPARE(value.toObject().value("level").toString(), QString("NOTICE"));
            }
        }
        QVERIFY(foundLog);

        // A STATUS_CLIENT event moves the phase along, and TAG=done turns it on.
        tor.pushEvent("STATUS_CLIENT NOTICE BOOTSTRAP PROGRESS=80 TAG=handshake SUMMARY=\"Handshaking with a relay\"");
        QTRY_VERIFY_WITH_TIMEOUT(latest.progress == 80, 5000);
        QCOMPARE(latest.phase, QString("Handshaking with a relay"));
        tor.pushEvent("STATUS_CLIENT NOTICE BOOTSTRAP PROGRESS=100 TAG=done SUMMARY=\"Done\"");
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "on", 5000);
        QCOMPARE(latest.progress, 100);
        QCOMPARE(latest.tag, QString("done"));

        response = client.sendSync("newnym");
        QVERIFY2(response.ok, qPrintable(response.error));
        QTRY_VERIFY_WITH_TIMEOUT(tor.sawCommand("SIGNAL NEWNYM"), 3000);

        // Saving bridges and applying them updates Tor over ControlPort.
        Config config;
        config.useBridges = true;
        config.bridges = {"192.0.2.1:443 ABCD1234"};
        config.language = "en";
        QVERIFY2(config.save(&error), qPrintable(error));
        tor.phaseProgress = 75;
        tor.phaseSummary = QStringLiteral("Handshaking");
        response = client.sendSync("apply");
        QVERIFY2(response.ok, qPrintable(response.error));
        QTRY_VERIFY_WITH_TIMEOUT(
            tor.sawCommand("SETCONF UseBridges=1 Bridge=\"192.0.2.1:443 ABCD1234\""),
            5000);
        QTRY_VERIFY_WITH_TIMEOUT(latest.useBridges && latest.bridgeCount == 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "connecting" && latest.progress == 75, 5000);
        tor.pushEvent("STATUS_CLIENT NOTICE BOOTSTRAP PROGRESS=100 TAG=done SUMMARY=\"Done\"");
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "on", 5000);

        response = client.sendSync("off");
        QVERIFY2(response.ok, qPrintable(response.error));
        const TorStatus off = TorStatus::fromJson(response.result);
        QCOMPARE(off.state, QString("off"));
        QCOMPARE(off.errorCode, QString());
        QCOMPARE(off.detail, QString());
        QTRY_VERIFY_WITH_TIMEOUT(readFile(helperLog).contains("systemctl stop tor"), 5000);
        QVERIFY(readFile(helperLog).contains("-D OUTPUT -m comment --comment torman-ipv6 -j DROP"));
        QVERIFY(!readFile(helperLog).contains("ip6tables -D OUTPUT -j DROP"));
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "off", 5000);
        QTest::qWait(120);

        // The private-network exception can be disabled for the next start.
        config.useBridges = false;
        config.allowLocalNetwork = false;
        QVERIFY(config.save(&error));
        QVERIFY(write(helperLog, ""));
        response = client.sendSync("on");
        QVERIFY2(response.ok, qPrintable(response.error));
        QTRY_VERIFY_WITH_TIMEOUT(readFile(helperLog).contains("systemctl start tor"), 5000);
        const QString restrictedLog = readFile(helperLog);
        QVERIFY(!restrictedLog.contains("10.0.0.0/8,172.16.0.0/12,192.168.0.0/16"));
        QVERIFY(restrictedLog.contains("-A TOR_FILTER -d 127.0.0.0/8 -j ACCEPT"));
        response = client.sendSync("off");
        QVERIFY2(response.ok, qPrintable(response.error));
        QTRY_VERIFY_WITH_TIMEOUT(readFile(helperLog).contains("systemctl stop tor"), 5000);

        QVERIFY(write(helperLog, ""));
        response = client.sendSync("shutdown", {}, 10000);
        QVERIFY2(response.ok, qPrintable(response.error));
        QVERIFY(readFile(helperLog).contains("systemctl stop tor"));

        client.disconnectFromDaemon();
        daemon.reset();
    }

    void daemonBootstrapErrorPersists() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EnvGuard env;
        setOfflineEnv(env, dir.path());
        const QString helperLog = dir.path() + "/helpers.log";
        QString sudoPath, systemctlPath;
        QVERIFY(installFakeHelpers(dir.path(), helperLog, &sudoPath, &systemctlPath));
        QVERIFY(write(dir.path() + "/language", "en\n"));
        env.set("TORMAN_SUDO", sudoPath.toUtf8());
        env.set("TORMAN_SYSTEMCTL", systemctlPath.toUtf8());
        env.set("TORMAN_TOR_UID", "1234");
        env.set("TORMAN_CONTROL_PASSWORD", "secret");

        FakeTorServer tor;
        QVERIFY(tor.listen());
        tor.phaseProgress = 20;
        tor.phaseSummary = QStringLiteral("Connecting to bridge");
        env.set("TORMAN_CONTROL_PORT", QByteArray::number(tor.port()));

        auto daemon = std::make_unique<TormanDaemon>();
        QString error;
        QVERIFY2(daemon->start(&error), qPrintable(error));
        DaemonClient client;
        client.connectToDaemon();
        QTRY_VERIFY_WITH_TIMEOUT(client.isConnected(), 4000);

        TorStatus latest;
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            const DaemonResponse response = client.sendSync("status");
            const TorStatus status = TorStatus::fromJson(response.result);
            return response.ok && status.state == "off" && status.phase.isEmpty() && status.tag.isEmpty();
        }()), 4000);
        QVERIFY(readFile(helperLog).contains("-C"));
        connect(&client, &DaemonClient::statusEvent, this, [&latest](const TorStatus &value) { latest = value; });

        DaemonResponse response = client.sendSync("toggle");
        QVERIFY2(response.ok, qPrintable(response.error));
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "connecting" && latest.progress == 20, 5000);

        tor.pushEvent("STATUS_CLIENT WARN BOOTSTRAP PROGRESS=20 TAG=starting SUMMARY=\"Problem bootstrapping. Stuck at 20%.\"");
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "error", 5000);
        QCOMPARE(latest.errorCode, QString("bootstrap_failed"));
        QVERIFY(latest.detail.contains("Problem bootstrapping"));

        // Later progress must not clear a failed connection on its own.
        tor.pushEvent("STATUS_CLIENT NOTICE BOOTSTRAP PROGRESS=100 TAG=done SUMMARY=\"Done\"");
        QTRY_VERIFY_WITH_TIMEOUT(latest.progress == 100, 5000);
        QTest::qWait(150);
        QCOMPARE(latest.state, QString("error"));
        QCOMPARE(latest.errorCode, QString("bootstrap_failed"));

        // Toggle off from the error state turns everything off and clears it.
        response = client.sendSync("toggle");
        QVERIFY2(response.ok, qPrintable(response.error));
        QCOMPARE(TorStatus::fromJson(response.result).state, QString("off"));
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "off", 5000);
        QCOMPARE(latest.errorCode, QString());
        QTRY_VERIFY_WITH_TIMEOUT(readFile(helperLog).contains("systemctl stop tor"), 5000);
        QTest::qWait(120);

        // Turn on again, fail, then `on` retries an error state.
        const int eventsBefore = tor.countCommands("SETEVENTS");
        response = client.sendSync("on");
        QVERIFY2(response.ok, qPrintable(response.error));
        QCOMPARE(TorStatus::fromJson(response.result).state, QString("connecting"));
        QTRY_VERIFY_WITH_TIMEOUT(tor.countCommands("SETEVENTS") > eventsBefore, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "connecting" && latest.progress == 20, 5000);
        tor.pushEvent("STATUS_CLIENT WARN BOOTSTRAP PROGRESS=10 TAG=starting SUMMARY=\"Problem bootstrapping again.\"");
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "error", 5000);

        const int eventsBeforeRetry = tor.countCommands("SETEVENTS");
        response = client.sendSync("on");
        QVERIFY2(response.ok, qPrintable(response.error));
        QCOMPARE(TorStatus::fromJson(response.result).state, QString("connecting"));
        QTRY_VERIFY_WITH_TIMEOUT(tor.countCommands("SETEVENTS") > eventsBeforeRetry, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "connecting", 5000);
        tor.pushEvent("STATUS_CLIENT NOTICE BOOTSTRAP PROGRESS=100 TAG=done SUMMARY=\"Done\"");
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "on", 5000);

        // Once connected a WARN bootstrap event is ignored.
        tor.pushEvent("STATUS_CLIENT WARN BOOTSTRAP PROGRESS=10 TAG=starting SUMMARY=\"Warning after done.\"");
        QTest::qWait(120);
        QCOMPARE(latest.state, QString("on"));

        response = client.sendSync("off");
        QVERIFY2(response.ok, qPrintable(response.error));
        QTRY_VERIFY_WITH_TIMEOUT(latest.state == "off", 5000);
        QTRY_VERIFY_WITH_TIMEOUT(readFile(helperLog).contains("systemctl stop tor"), 5000);
        QTest::qWait(120);

        client.disconnectFromDaemon();
        daemon.reset();
    }

    // ── Window ──────────────────────────────────────────────────────────
    void windowLoadsAndAnswersTheKeyboard() {
        QTemporaryDir dir;
        EnvGuard env;
        setOfflineEnv(env, dir.path());
        QVERIFY(write(dir.path() + "/language", "en\n"));
        Translator translator(dir.path() + "/language", QStringLiteral(":/i18n"));
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path() + "/themes");
        Backend backend;

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        connect(&backend, &Backend::languageChanged, this, [&] {
            translator.setLanguageOverride(backend.languageSetting());
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *headerState = item(window->contentItem(), "headerState");
        QVERIFY(headerState);
        QCOMPARE(headerState->property("text").toString(), QString("OFF"));
        auto *progressPercent = item(window->contentItem(), "progressPercent");
        QVERIFY(progressPercent);
        QCOMPARE(progressPercent->property("text").toString(), QString("0%"));
        QCOMPARE(window->title(), QString("Torman — Tor VPN"));

        auto *pages = item(window->contentItem(), "pages");
        QVERIFY(pages);
        QCOMPARE(pages->property("currentIndex").toInt(), 0);
        QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
        QTRY_COMPARE(pages->property("currentIndex").toInt(), 1);
        QTest::keyClick(window, Qt::Key_3, Qt::ControlModifier);
        QTRY_COMPARE(pages->property("currentIndex").toInt(), 2);
        QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
        QTRY_COMPARE(pages->property("currentIndex").toInt(), 0);

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::qWait(250);
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(!help->property("visible").toBool());

        // Ctrl+T with the daemon offline must report it, not crash or hang.
        QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
        QTRY_COMPARE(backend.noticeCode(), QString("daemon_offline"));
        auto *noticeLabel = item(window->contentItem(), "noticeLabel");
        QVERIFY(noticeLabel);
        QTRY_COMPARE(noticeLabel->property("text").toString(),
                     QString("The Torman daemon is not running."));

        auto *input = item(window->contentItem(), "bridgeInput");
        QVERIFY(input);
        input->setProperty("text", QStringLiteral("Bridge obfs4 192.0.2.1:443 ABCD1234 cert=abc iat-mode=0\n"
                                                  "1.2.3.4:443 FFFF"));
        auto *addButton = item(window->contentItem(), "addBridgesButton");
        QVERIFY(addButton);
        QVERIFY(QMetaObject::invokeMethod(addButton, "clicked"));
        QTRY_COMPARE(backend.bridges().size(), 2);
        QCOMPARE(backend.bridges().at(0), QString("obfs4 192.0.2.1:443 ABCD1234 cert=abc iat-mode=0"));
        QTRY_COMPARE(input->property("text").toString(), QString());
        QTRY_COMPARE(backend.noticeCode(), QString("bridges_added"));
        QTRY_COMPARE(noticeLabel->property("text").toString(), QString("Added bridges: 2"));
        QCOMPARE(Config::load().bridges, backend.bridges());
        QVERIFY(backend.useBridges());
        QVERIFY(Config::load().useBridges);
        backend.setUseBridges(false);
        QVERIFY(backend.addBridges("1.2.3.4:443 FFFF"));
        QVERIFY(backend.useBridges());
        QCOMPARE(backend.bridges().size(), 2);

        backend.setUseBridges(false);
        input->setProperty("text", QStringLiteral("1.2.3.4:443 FFFF"));
        auto *applyButton = item(window->contentItem(), "applyBridgesButton");
        QVERIFY(applyButton);
        QVERIFY(QMetaObject::invokeMethod(applyButton, "clicked"));
        QTRY_COMPARE(input->property("text").toString(), QString());
        QVERIFY(backend.useBridges());

        QVERIFY(!backend.addBridges("bogus 1.2.3.4:443 FP"));
        QCOMPARE(backend.noticeCode(), QString("invalid_bridge"));
        QTRY_COMPARE(noticeLabel->property("text").toString(),
                     QString("Invalid bridge line: bogus 1.2.3.4:443 FP"));

        backend.removeBridge(0);
        QCOMPARE(backend.bridges().size(), 1);
        QCOMPARE(backend.noticeCode(), QString("bridge_removed"));
        QTRY_COMPARE(noticeLabel->property("text").toString(), QString("Bridge removed."));

        auto *languageBox = item(window->contentItem(), "languageCombo");
        QVERIFY(languageBox);
        QCOMPARE(languageBox->property("currentIndex").toInt(), 0);

        backend.setLanguage("ru");
        QTRY_COMPARE(translator.language(), QString("ru"));
        QTRY_COMPARE(headerState->property("text").toString(), QString("ВЫКЛ"));
        QTRY_COMPARE(noticeLabel->property("text").toString(), QString("Мост удалён."));
        QTRY_COMPARE(languageBox->property("currentIndex").toInt(), 1);

        backend.setLanguage("en");
        QTRY_COMPARE(translator.language(), QString("en"));
        QTRY_COMPARE(headerState->property("text").toString(), QString("OFF"));
        QTRY_COMPARE(languageBox->property("currentIndex").toInt(), 2);

        backend.setLanguage("auto");
        QTRY_COMPARE(Config::load().language, QString("auto"));
        QTRY_COMPARE(languageBox->property("currentIndex").toInt(), 0);
        QCOMPARE(translator.language(), QString("en"));

        auto *clearButton = item(window->contentItem(), "clearBridgesButton");
        auto *clearDialog = window->findChild<QObject *>("clearBridgesDialog");
        QVERIFY(clearButton);
        QVERIFY(clearDialog);
        QVERIFY(clearButton->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(clearButton, "clicked"));
        QTRY_VERIFY(clearDialog->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(clearDialog, "reject"));
        QTRY_VERIFY(!clearDialog->property("visible").toBool());
        QCOMPARE(backend.bridges().size(), 1);
        QVERIFY(QMetaObject::invokeMethod(clearButton, "clicked"));
        QTRY_VERIFY(clearDialog->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(clearDialog, "accept"));
        QTRY_COMPARE(backend.bridges().size(), 0);
        QVERIFY(Config::load().bridges.isEmpty());
        QTRY_VERIFY(!clearButton->property("enabled").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    // ── CLI ─────────────────────────────────────────────────────────────
    void guiReusesExistingWindow() {
        QTemporaryDir dir;
        EnvGuard env;
        setOfflineEnv(env, dir.path());
        env.set("QT_QPA_PLATFORM", "offscreen");
        env.unset("OMARCHY_LOOK_SCREENSHOT");
        const QString binary = QCoreApplication::applicationDirPath() + "/torman";
        QProcess first;
        first.start(binary, {"open"});
        QVERIFY(first.waitForStarted(4000));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(dir.path() + "/run/window.sock"), 5000);
        QProcess second;
        second.start(binary, {"open"});
        QVERIFY(second.waitForStarted(4000));
        QVERIFY(second.waitForFinished(6000));
        QCOMPARE(second.exitCode(), 0);
        QCOMPARE(first.state(), QProcess::Running);
        first.terminate();
        QVERIFY(first.waitForFinished(3000));
    }

    void cliStatusAndErrors() {
        QTemporaryDir dir;
        EnvGuard env;
        setOfflineEnv(env, dir.path());
        QVERIFY(write(dir.path() + "/language", "en\n"));
        const QString binary = QCoreApplication::applicationDirPath() + "/torman";
        QVERIFY2(QFileInfo::exists(binary), qPrintable(binary));

        struct Result {
            int exitCode = -1;
            QString out;
            QString err;
        };
        auto run = [&](const QStringList &arguments) {
            Result result;
            QProcess process;
            process.start(binary, arguments);
            if (!process.waitForStarted(4000) || !process.waitForFinished(5000)) {
                process.kill();
                process.waitForFinished(1000);
                return result;
            }
            result.exitCode = process.exitCode();
            result.out = QString::fromUtf8(process.readAllStandardOutput());
            result.err = QString::fromUtf8(process.readAllStandardError());
            return result;
        };

        Result result = run({"--version"});
        QCOMPARE(result.exitCode, 0);
        QCOMPARE(result.out, QString("torman 1.0.0\n"));

        result = run({"--help"});
        QCOMPARE(result.exitCode, 0);
        QVERIFY(result.out.contains("Usage:"));
        QVERIFY(result.out.contains("torman status"));

        result = run({"status", "--json"});
        QCOMPARE(result.exitCode, 0);
        const QJsonObject status = QJsonDocument::fromJson(result.out.toUtf8()).object();
        QCOMPARE(status.value("state").toString(), QString("error"));
        QCOMPARE(status.value("errorCode").toString(), QString("daemon_offline"));
        QCOMPARE(status.value("daemon").toBool(), false);
        QCOMPARE(status.value("progress").toInt(), 0);
        QCOMPARE(status.value("language").toString(), QString("en"));

        result = run({"status"});
        QCOMPARE(result.exitCode, 0);
        QVERIFY(result.out.contains("state: error"));

        result = run({"toggle"});
        QCOMPARE(result.exitCode, 1);
        QVERIFY(result.err.contains("daemon_offline"));

        result = run({"bogus"});
        QCOMPARE(result.exitCode, 2);
        QVERIFY(result.err.contains("unknown command"));
    }
};

QTEST_MAIN(TormanTests)
#include "torman_tests.moc"
