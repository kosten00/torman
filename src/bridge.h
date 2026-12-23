#pragma once

#include <QString>
#include <QStringList>

struct BridgeCheck {
    bool ok = false;
    // Stable, translatable error code: empty, too_long, bad_chars,
    // too_few_tokens, unknown_transport, bad_address.
    QString code;
    QString detail;
};

namespace BridgeValidator {

// Trims, drops a leading "Bridge " and collapses runs of spaces.
QString normalizeLine(const QString &line);

// Checks one bridge line, with or without the leading "Bridge ".
BridgeCheck checkLine(const QString &line);

// Non-empty normalized lines from a pasted block, keeping duplicates so the
// caller can drop them with full knowledge of what was already present.
QStringList normalizeInput(const QString &text);

QStringList knownTransports();
QStringList availableTransports();

// Empty for vanilla bridges, otherwise the first token ("obfs4", "snowflake").
QString transportOf(const QString &line);

// First transport referenced by these lines whose client helper is not
// installed, or empty when every transport can be used.
QString missingTransport(const QStringList &bridges);

} // namespace BridgeValidator
