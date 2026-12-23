#include "bridge.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

namespace BridgeValidator {

QString normalizeLine(const QString &line) {
    QString text = line;
    text.replace('\r', ' ');
    text.replace('\n', ' ');
    text = text.simplified();
    if (text.compare("Bridge", Qt::CaseInsensitive) == 0)
        text.clear();
    else if (text.startsWith("Bridge ", Qt::CaseInsensitive))
        text = text.mid(7).trimmed();
    // Tor Browser calls its meek transport "meek_lite"; accept the short name
    // people paste as its alias.
    if (text.startsWith("meek ", Qt::CaseInsensitive) && !text.section(' ', 0, 0).contains(':'))
        text = QStringLiteral("meek_lite ") + text.mid(5).trimmed();
    return text;
}

QStringList normalizeInput(const QString &text) {
    QStringList lines;
    for (const QString &raw : text.split('\n')) {
        const QString line = normalizeLine(raw);
        if (!line.isEmpty())
            lines << line;
    }
    return lines;
}

QStringList knownTransports() {
    return {QStringLiteral("obfs4"), QStringLiteral("meek_lite"), QStringLiteral("meek"),
            QStringLiteral("webtunnel"), QStringLiteral("snowflake")};
}

static bool executableExists(const QString &name) {
    if (!QStandardPaths::findExecutable(name).isEmpty())
        return true;
    return QFileInfo::exists(QStringLiteral("/usr/bin/") + name);
}

QStringList availableTransports() {
    QStringList available;
    if (executableExists("obfs4proxy"))
        available << "obfs4" << "meek_lite";
    if (executableExists("webtunnel-client") || executableExists("webtunnel"))
        available << "webtunnel";
    if (executableExists("snowflake-client") || executableExists("snowflake"))
        available << "snowflake";
    return available;
}

static bool addressTokenOk(const QString &token) {
    const int colon = token.lastIndexOf(':');
    return colon > 0 && colon < token.size() - 1;
}

QString transportOf(const QString &line) {
    const QString normalized = normalizeLine(line);
    const QString first = normalized.section(' ', 0, 0);
    if (first.isEmpty() || addressTokenOk(first))
        return {};
    return first;
}

BridgeCheck checkLine(const QString &line) {
    if (line.contains('\r') || line.contains('\n'))
        return {false, QStringLiteral("bad_chars"), {}};
    if (line.contains('"') || line.contains('\\'))
        return {false, QStringLiteral("bad_chars"), {}};
    for (const QChar c : line) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7f)
            return {false, QStringLiteral("bad_chars"), {}};
    }
    const QString normalized = normalizeLine(line);
    if (normalized.isEmpty())
        return {false, QStringLiteral("empty"), {}};
    if (normalized.size() > 1024)
        return {false, QStringLiteral("too_long"), {}};

    const QStringList tokens = normalized.split(' ', Qt::SkipEmptyParts);
    if (tokens.size() < 2)
        return {false, QStringLiteral("too_few_tokens"), {}};

    const QString &first = tokens.first();
    if (addressTokenOk(first)) {
        // A vanilla bridge: address:port fingerprint [args...].
        return {true, {}, {}};
    }
    if (!knownTransports().contains(first))
        return {false, QStringLiteral("unknown_transport"), first};
    if (tokens.size() < 3)
        return {false, QStringLiteral("too_few_tokens"), {}};
    if (!addressTokenOk(tokens.at(1)))
        return {false, QStringLiteral("bad_address"), tokens.at(1)};
    return {true, {}, {}};
}

QString missingTransport(const QStringList &bridges) {
    const QStringList available = availableTransports();
    for (const QString &line : bridges) {
        const QString transport = transportOf(line);
        if (transport.isEmpty())
            continue;
        if (!available.contains(transport))
            return transport;
    }
    return {};
}

} // namespace BridgeValidator
