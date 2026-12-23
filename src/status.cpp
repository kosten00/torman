#include "status.h"

#include "paths.h"

#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <cerrno>
#include <csignal>

QJsonObject TorStatus::toJson() const {
    QJsonObject object;
    object.insert("state", state);
    object.insert("progress", progress);
    object.insert("phase", phase);
    object.insert("tag", tag);
    object.insert("errorCode", errorCode);
    object.insert("detail", detail);
    object.insert("useBridges", useBridges);
    object.insert("bridgeCount", bridgeCount);
    object.insert("language", language);
    object.insert("updatedAt", double(updatedAt));
    object.insert("pid", pid);
    return object;
}

TorStatus TorStatus::fromJson(const QJsonObject &object) {
    TorStatus status;
    const QString state = object.value("state").toString("off");
    status.state = (state == "off" || state == "connecting" || state == "on" || state == "error")
                       ? state
                       : QStringLiteral("off");
    status.progress = qBound(0, object.value("progress").toInt(0), 100);
    status.phase = object.value("phase").toString();
    status.tag = object.value("tag").toString();
    status.errorCode = object.value("errorCode").toString();
    status.detail = object.value("detail").toString();
    status.useBridges = object.value("useBridges").toBool(false);
    status.bridgeCount = object.value("bridgeCount").toInt(0);
    status.language = object.value("language").toString("en") == "ru" ? QStringLiteral("ru") : QStringLiteral("en");
    status.updatedAt = qint64(object.value("updatedAt").toDouble(0));
    status.pid = object.value("pid").toInt(0);
    return status;
}

namespace StatusStore {

void save(const TorStatus &status) {
    if (!Paths::ensureRuntimeDir())
        return;
    QSaveFile file(Paths::stateFile());
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(status.toJson()).toJson(QJsonDocument::Compact));
    file.commit();
    QFile::setPermissions(Paths::stateFile(), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

TorStatus load(bool *ok) {
    QFile file(Paths::stateFile());
    if (!file.open(QIODevice::ReadOnly)) {
        if (ok)
            *ok = false;
        return {};
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) {
        if (ok)
            *ok = false;
        return {};
    }
    if (ok)
        *ok = true;
    return TorStatus::fromJson(document.object());
}

bool processAlive(int pid) {
    if (pid <= 0)
        return false;
    return ::kill(pid, 0) == 0 || errno == EPERM;
}

} // namespace StatusStore
