#include "lumen_paths.h"

#include <QDir>
#include <QStandardPaths>

#include <unistd.h>

namespace lumen {

namespace {

QString withLumen(const QString &base)
{
    if (base.isEmpty()) return QString();
    return QDir(base).filePath(QStringLiteral("Lumen"));
}

} // namespace

QString configDir()
{
    const QString overrideDir = qEnvironmentVariable("LUMEN_CONFIG_DIR");
    if (!overrideDir.isEmpty()) return overrideDir;
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.config");
    return withLumen(base);
}

QString dataDir()
{
    const QString overrideDir = qEnvironmentVariable("LUMEN_DATA_DIR");
    if (!overrideDir.isEmpty()) return overrideDir;
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.local/share");
    return withLumen(base);
}

QString runtimeDir()
{
    const QString overrideDir = qEnvironmentVariable("LUMEN_RUNTIME_DIR");
    if (!overrideDir.isEmpty()) return overrideDir;
    QString base = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (base.isEmpty()) {
        base = QDir::tempPath() + QStringLiteral("/lumen-%1").arg(static_cast<qulonglong>(::getuid()));
    }
    return withLumen(base);
}

QString configFilePath()
{
    return QDir(configDir()).filePath(QStringLiteral("lumen.conf"));
}

QString dataFilePath(const QString &name)
{
    return QDir(dataDir()).filePath(name);
}

bool ensureDirectory(const QString &path)
{
    return QDir().mkpath(path);
}

} // namespace lumen
