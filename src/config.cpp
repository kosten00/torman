#include "config.h"

#include "bridge.h"
#include "paths.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

Config Config::defaults() {
    return {};
}

Config Config::load(QString *error) {
    Config config = defaults();
    QFile file(Paths::configFile());
    if (!file.exists())
        return config;
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("cannot read %1").arg(Paths::configFile());
        return config;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = QStringLiteral("invalid config: %1").arg(parseError.errorString());
        return config;
    }
    const QJsonObject object = document.object();
    config.useBridges = object.value("useBridges").toBool(false);
    config.allowLocalNetwork = object.value("allowLocalNetwork").toBool(true);
    config.allowDirectUdp = object.value("allowDirectUdp").toBool(true);
    config.allowDirectIpv6 = object.value("allowDirectIpv6").toBool(true);
    const QString language = object.value("language").toString("auto");
    config.language = (language == "ru" || language == "en") ? language : QStringLiteral("auto");
    const QJsonArray bridges = object.value("bridges").toArray();
    for (const QJsonValue &value : bridges) {
        if (!value.isString())
            continue;
        const QString normalized = BridgeValidator::normalizeLine(value.toString());
        if (!normalized.isEmpty() && !config.bridges.contains(normalized))
            config.bridges << normalized;
    }
    return config;
}

bool Config::save(QString *error) const {
    if (!Paths::ensureConfigDir()) {
        if (error)
            *error = QStringLiteral("cannot create %1").arg(Paths::configDir());
        return false;
    }
    QJsonArray bridgeArray;
    for (const QString &bridge : bridges)
        bridgeArray.append(bridge);

    QJsonObject object;
    object.insert("version", 1);
    object.insert("useBridges", useBridges);
    object.insert("allowLocalNetwork", allowLocalNetwork);
    object.insert("allowDirectUdp", allowDirectUdp);
    object.insert("allowDirectIpv6", allowDirectIpv6);
    object.insert("bridges", bridgeArray);
    object.insert("language", language == "ru" || language == "en" ? language : QStringLiteral("auto"));

    QSaveFile file(Paths::configFile());
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("cannot write %1").arg(Paths::configFile());
        return false;
    }
    file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error)
            *error = QStringLiteral("cannot save %1").arg(Paths::configFile());
        return false;
    }
    QFile::setPermissions(Paths::configFile(),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

bool Config::operator==(const Config &other) const {
    return useBridges == other.useBridges && allowLocalNetwork == other.allowLocalNetwork
        && allowDirectUdp == other.allowDirectUdp && allowDirectIpv6 == other.allowDirectIpv6
        && bridges == other.bridges && language == other.language;
}
