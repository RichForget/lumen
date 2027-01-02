#pragma once

#include <QString>

namespace lumen {

// XDG base directories with Lumen-specific subfolders. LUMEN_CONFIG_DIR,
// LUMEN_DATA_DIR, and LUMEN_RUNTIME_DIR override them for tests and packaging.
QString configDir();
QString dataDir();
QString runtimeDir();
QString configFilePath();
QString dataFilePath(const QString &name);
bool ensureDirectory(const QString &path);

} // namespace lumen
