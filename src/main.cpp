// torman — a Tor VPN manager, window, CLI and background daemon.

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "config.h"
#include "daemon.h"
#include "paths.h"
#include "status.h"
#include "theme.h"
#include "translator.h"

namespace {

constexpr const char *kVersion = "1.0.0";

struct CliResponse {
    bool ok = false;
    QJsonObject result;
    QString error;
};

QJsonObject fallbackStatus();

CliResponse requestDaemon(const QString &cmd, const QJsonObject &args = {}, int timeoutMs = 4000) {
    CliResponse response;
    QLocalSocket socket;
    socket.connectToServer(Paths::socketPath());
    if (!socket.waitForConnected(700)) {
        response.error = QStringLiteral("daemon_offline");
        return response;
    }
    QJsonObject request = args;
    request.insert("id", 1);
    request.insert("cmd", cmd);
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    socket.flush();

    QByteArray buffer;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        forever {
            const qsizetype newline = buffer.indexOf('\n');
            if (newline < 0)
                break;
            const QJsonDocument document = QJsonDocument::fromJson(buffer.left(newline));
            buffer.remove(0, newline + 1);
            if (!document.isObject())
                continue;
            const QJsonObject object = document.object();
            if (object.contains("event") || object.value("id").toInt() != 1)
                continue;
            response.ok = object.value("ok").toBool(false);
            response.result = object.value("result").toObject();
            response.error = object.value("error").toString();
            return response;
        }
        const int remaining = timeoutMs - int(timer.elapsed());
        if (remaining <= 0)
            break;
        if (!socket.waitForReadyRead(remaining))
            break;
        buffer += socket.readAll();
    }
    response.error = QStringLiteral("daemon_timeout");
    return response;
}

QJsonObject fallbackStatus() {
    TorStatus status;
    // An unreachable daemon cannot establish whether the firewall or Tor is
    // active. Never present an unknown protection state as a clean shutdown.
    status.state = QStringLiteral("error");
    status.errorCode = QStringLiteral("daemon_offline");
    const Config config = Config::load();
    status.useBridges = config.useBridges;
    status.bridgeCount = config.bridges.size();
    status.language = Paths::resolveLanguage(config.language);
    return status.toJson();
}

void printJson(const QJsonObject &object) {
    QTextStream out(stdout);
    out << QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)) << '\n';
}

void printStatus(const QJsonObject &object) {
    const TorStatus status = TorStatus::fromJson(object);
    QTextStream out(stdout);
    out << "state: " << status.state << '\n';
    out << "progress: " << status.progress << "%\n";
    if (!status.phase.isEmpty())
        out << "phase: " << status.phase << '\n';
    if (!status.errorCode.isEmpty())
        out << "error: " << status.errorCode
            << (status.detail.isEmpty() ? QString() : (" — " + status.detail)) << '\n';
}

int runDaemon(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("torman"));
    app.setApplicationVersion(QString::fromLatin1(kVersion));
    TormanDaemon daemon;
    QString error;
    if (!daemon.start(&error)) {
        QTextStream err(stderr);
        err << "torman: " << error << '\n';
        return error == "daemon already running" ? 0 : 1;
    }
    return app.exec();
}

void printHelp(QTextStream &out) {
    out << "torman " << kVersion << " — Tor VPN manager for Omarchy\n\n"
        << "Usage:\n"
        << "  torman                         Open the window\n"
        << "  torman open                    Open the window\n"
        << "  torman status [--json]         Show VPN state\n"
        << "  torman toggle                  Turn the VPN on, or off\n"
        << "  torman on | off                Turn the VPN on or off explicitly\n"
        << "  torman newnym                  Request a new Tor circuit\n"
        << "  torman apply [--json]          Apply saved bridges to running Tor\n"
        << "  torman logs                    Print recent Tor logs\n"
        << "  torman daemon                  Run the background daemon\n"
        << "  torman --version               Print the version\n"
        << "  torman --help                  Show this help\n";
}

int runCli(int argc, char *argv[], const QStringList &arguments) {
    if (arguments.value(0) == "daemon")
        return runDaemon(argc, argv);
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("torman"));
    app.setApplicationVersion(QString::fromLatin1(kVersion));
    const QString command = arguments.value(0);
    const bool json = arguments.contains(QStringLiteral("--json"));

    if (command == "--version" || command == "-v" || command == "version") {
        QTextStream(stdout) << "torman " << kVersion << '\n';
        return 0;
    }
    if (command == "--help" || command == "-h" || command == "help") {
        QTextStream out(stdout);
        printHelp(out);
        return 0;
    }
    if (command == "status") {
        const CliResponse response = requestDaemon("status");
        if (response.ok) {
            QJsonObject object = response.result;
            object.insert("daemon", true);
            if (json)
                printJson(object);
            else
                printStatus(object);
        } else {
            QJsonObject object = fallbackStatus();
            object.insert("daemon", false);
            if (json)
                printJson(object);
            else
                printStatus(object);
        }
        return 0;
    }

    if (command == "toggle" || command == "on" || command == "off" || command == "apply") {
        const CliResponse response = requestDaemon(command);
        if (!response.ok) {
            QTextStream err(stderr);
            err << "torman: " << (response.error.isEmpty() ? "request failed" : response.error);
            const QString detail = response.result.value("detail").toString();
            if (!detail.isEmpty())
                err << " (" << detail << ")";
            err << '\n';
            return 1;
        }
        if (json)
            printJson(response.result);
        else
            printStatus(response.result);
        return 0;
    }

    if (command == "newnym") {
        const CliResponse response = requestDaemon("newnym");
        if (!response.ok) {
            QTextStream err(stderr);
            err << "torman: " << (response.error.isEmpty() ? "request failed" : response.error);
            const QString detail = response.result.value("detail").toString();
            if (!detail.isEmpty())
                err << " (" << detail << ")";
            err << '\n';
            return 1;
        }
        QTextStream out(stdout);
        out << (json ? QStringLiteral("{\"ok\":true}") : QStringLiteral("OK")) << '\n';
        return 0;
    }

    if (command == "logs") {
        const CliResponse response = requestDaemon("logs");
        if (!response.ok) {
            QTextStream err(stderr);
            err << "torman: " << (response.error.isEmpty() ? "request failed" : response.error) << '\n';
            return 1;
        }
        const QJsonArray lines = response.result.value("lines").toArray();
        QTextStream out(stdout);
        for (const QJsonValue &value : lines) {
            const QJsonObject entry = value.toObject();
            out << entry.value("time").toString() << "  " << entry.value("level").toString() << "  "
                << entry.value("text").toString() << '\n';
        }
        return 0;
    }

    QTextStream err(stderr);
    err << "torman: unknown command: " << command << "\n\n";
    printHelp(err);
    return 2;
}

bool isCliCommand(const QString &command) {
    return command == "daemon" || command == "status" || command == "toggle" || command == "on"
        || command == "off" || command == "newnym" || command == "apply" || command == "logs"
        || command == "help" || command == "version" || command == "--help" || command == "-h"
        || command == "--version" || command == "-v";
}

} // namespace

int main(int argc, char *argv[]) {
    QStringList arguments;
    for (int i = 1; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);

    // The daemon and the command-line tools need no display, so they run on a
    // QCoreApplication even over SSH or from a systemd user unit.
    if (!arguments.isEmpty() && arguments.first() != "open" && isCliCommand(arguments.first()))
        return runCli(argc, argv, arguments);
    if (!arguments.isEmpty() && arguments.first() != "open") {
        QTextStream err(stderr);
        err << "torman: unknown command: " << arguments.first() << "\n\n";
        printHelp(err);
        return 2;
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("torman"));
    app.setApplicationDisplayName(QStringLiteral("Torman"));
    app.setApplicationVersion(QString::fromLatin1(kVersion));

    // Matches the window to torman.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName(QStringLiteral("torman"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("torman"), QIcon(QStringLiteral(":/torman.svg"))));

    QQuickStyle::setStyle(QStringLiteral("Material"));

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the language setting or Omarchy's language changes.
    Translator translator(Paths::omarchyLanguageFile());
    translator.setLanguageOverride(Config::load().language);
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&backend, &Backend::languageChanged, &app,
                     [&backend, &translator] { translator.setLanguageOverride(backend.languageSetting()); });
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
