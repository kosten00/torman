#pragma once

#include <QString>
#include <QStringList>

// The user's saved choices. Kept as plain JSON so a backup or a new machine
// only needs one file.
struct Config {
    bool useBridges = false;
    bool allowLocalNetwork = true;
    bool allowDirectUdp = true;
    bool allowDirectIpv6 = true;
    QStringList bridges;
    QString language = QStringLiteral("auto");

    static Config defaults();
    static Config load(QString *error = nullptr);
    bool save(QString *error = nullptr) const;

    bool operator==(const Config &other) const;
    bool operator!=(const Config &other) const { return !(*this == other); }
};
