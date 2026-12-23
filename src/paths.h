#pragma once

#include <QString>

// Every path and small environment lookup the app uses, overridable for tests
// through TORMAN_CONFIG_DIR and TORMAN_RUNTIME_DIR.
namespace Paths {

QString configDir();
QString configFile();
QString passwordFile();
QString runtimeDir();
QString stateFile();
QString socketPath();
QString omarchyLanguageFile();

QString homeDir();

// "127.0.0.1" and 9051 unless TORMAN_CONTROL_PORT is set.
QString controlHost();
int controlPort();

// TORMAN_CONTROL_PASSWORD if set, else ~/.config/torman/control-password.
QString controlPassword();

bool ensureRuntimeDir();
bool ensureConfigDir();

// "auto" follows Omarchy's language file, and anything we have no catalog for
// falls back to English.
QString resolveLanguage(const QString &setting);

// User-facing display name for a language setting; pure data for the UI.
QString omarchyLanguageCode();

} // namespace Paths
