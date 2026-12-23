#pragma once

#include <QJsonObject>
#include <QString>

// What the widget and window show, and what the daemon persists in
// $XDG_RUNTIME_DIR/torman/state.json.
struct TorStatus {
    // off, connecting, on, error
    QString state = QStringLiteral("off");
    int progress = 0;
    // Tor's own English bootstrap summary; the UI can also map tag.
    QString phase;
    QString tag;
    // Stable error code and technical detail (Tor text or command stderr).
    QString errorCode;
    QString detail;
    bool useBridges = false;
    int bridgeCount = 0;
    // Resolved UI language: ru or en.
    QString language = QStringLiteral("en");
    qint64 updatedAt = 0;
    int pid = 0;

    QJsonObject toJson() const;
    static TorStatus fromJson(const QJsonObject &object);
};

namespace StatusStore {
void save(const TorStatus &status);
TorStatus load(bool *ok = nullptr);
bool processAlive(int pid);
}
