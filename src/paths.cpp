#include "paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <unistd.h>

namespace Paths {

QString homeDir() {
    const QString home = qEnvironmentVariable("HOME");
    return home.isEmpty() ? QDir::homePath() : home;
}

QString configDir() {
    const QString override = qEnvironmentVariable("TORMAN_CONFIG_DIR");
    if (!override.isEmpty())
        return QDir::cleanPath(override);
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME");
    return (xdg.isEmpty() ? homeDir() + "/.config" : xdg) + "/torman";
}

QString configFile() {
    return configDir() + "/config.json";
}

QString passwordFile() {
    return configDir() + "/control-password";
}

QString runtimeDir() {
    const QString override = qEnvironmentVariable("TORMAN_RUNTIME_DIR");
    if (!override.isEmpty())
        return QDir::cleanPath(override);
    const QString xdg = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!xdg.isEmpty())
        return xdg + "/torman";
    return "/tmp/torman-" + QString::number(::getuid());
}

QString stateFile() {
    return runtimeDir() + "/state.json";
}

QString socketPath() {
    return runtimeDir() + "/control.sock";
}

QString omarchyLanguageFile() {
    const QString override = qEnvironmentVariable("TORMAN_OMARCHY_LANGUAGE_FILE");
    if (!override.isEmpty())
        return override;
    const QString xdg = qEnvironmentVariable("XDG_CONFIG_HOME");
    return (xdg.isEmpty() ? homeDir() + "/.config" : xdg) + "/omarchy/language";
}

QString controlHost() {
    return QStringLiteral("127.0.0.1");
}

int controlPort() {
    bool ok = false;
    const int port = qEnvironmentVariableIntValue("TORMAN_CONTROL_PORT", &ok);
    return ok && port > 0 && port < 65536 ? port : 9051;
}

QString controlPassword() {
    const QString override = qEnvironmentVariable("TORMAN_CONTROL_PASSWORD");
    if (!override.isEmpty())
        return override;
    QFile file(passwordFile());
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readAll()).trimmed();
}

bool ensureRuntimeDir() {
    const QString dir = runtimeDir();
    if (!QDir().mkpath(dir))
        return false;
    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return true;
}

bool ensureConfigDir() {
    const QString dir = configDir();
    if (!QDir().mkpath(dir))
        return false;
    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return true;
}

QString omarchyLanguageCode() {
    QFile file(omarchyLanguageFile());
    if (!file.open(QIODevice::ReadOnly))
        return QStringLiteral("en");
    const QString code = QString::fromUtf8(file.readLine()).trimmed();
    return code.isEmpty() ? QStringLiteral("en") : code;
}

QString resolveLanguage(const QString &setting) {
    QString code = setting.trimmed();
    if (code == "auto" || code.isEmpty())
        code = omarchyLanguageCode();
    return code.startsWith("ru", Qt::CaseInsensitive) ? QStringLiteral("ru") : QStringLiteral("en");
}

} // namespace Paths
