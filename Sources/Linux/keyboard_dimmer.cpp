#include "keyboard_dimmer.h"

#include "lumen_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace lumen {

namespace {

QString defaultStorePath()
{
    return dataFilePath(QStringLiteral("original_keyboard.json"));
}

bool readIntFile(const QString &path, int &value)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    bool ok = false;
    const int parsed = QString::fromLatin1(file.readAll()).trimmed().toInt(&ok);
    if (!ok) return false;
    value = parsed;
    return true;
}

} // namespace

KeyboardDimmer::KeyboardDimmer(QString ledsRoot, QString storePath)
    : m_ledsRoot(std::move(ledsRoot))
    , m_storePath(storePath.isEmpty() ? defaultStorePath() : std::move(storePath))
{
}

QVector<KeyboardDimmer::Led> KeyboardDimmer::scanLeds() const
{
    QVector<Led> result;
    const QDir root(m_ledsRoot);
    const QStringList entries = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : entries) {
        if (!name.endsWith(QStringLiteral("::kbd_backlight"))) continue;
        const QString dirPath = root.filePath(name);
        const QString brightnessPath = QDir(dirPath).filePath(QStringLiteral("brightness"));
        Led led;
        led.name = name;
        led.brightnessPath = brightnessPath;
        if (!readIntFile(QDir(dirPath).filePath(QStringLiteral("max_brightness")), led.maxBrightness)) continue;
        if (led.maxBrightness <= 0) continue;
        if (!readIntFile(brightnessPath, led.brightness)) continue;
        result.append(led);
    }
    return result;
}

bool KeyboardDimmer::writeBrightness(const Led &led, int value)
{
    const int clamped = std::clamp(value, 0, led.maxBrightness);
    QFile file(led.brightnessPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Unbuffered)) return false;
    const QByteArray bytes = QByteArray::number(clamped) + '\n';
    return file.write(bytes) == bytes.size();
}

bool KeyboardDimmer::loadBackup()
{
    m_savedBrightness.clear();
    m_backupLoaded = false;
    QFile file(m_storePath);
    if (!file.exists()) return false;
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) {
        removeBackup();
        return false;
    }
    const QJsonObject leds = document.object().value(QStringLiteral("leds")).toObject();
    for (auto it = leds.constBegin(); it != leds.constEnd(); ++it) {
        if (it.key().isEmpty() || !it.value().isObject()) continue;
        const QJsonObject entry = it.value().toObject();
        const double brightness = entry.value(QStringLiteral("brightness")).toDouble(-1);
        const double maxBrightness = entry.value(QStringLiteral("max")).toDouble(-1);
        if (brightness < 0 || maxBrightness <= 0 || std::floor(brightness) != brightness
            || std::floor(maxBrightness) != maxBrightness || brightness > 100000 || maxBrightness > 100000) {
            continue;
        }
        m_savedBrightness.insert(it.key(), static_cast<int>(brightness));
    }
    m_backupLoaded = !m_savedBrightness.isEmpty();
    return m_backupLoaded;
}

bool KeyboardDimmer::saveBackup() const
{
    if (m_savedBrightness.isEmpty()) return false;
    if (!ensureDirectory(QFileInfo(m_storePath).absolutePath())) return false;
    QJsonObject leds;
    const QVector<Led> current = scanLeds();
    for (const Led &led : current) {
        if (!m_savedBrightness.contains(led.name)) continue;
        leds.insert(led.name, QJsonObject{
                                  {QStringLiteral("brightness"), m_savedBrightness.value(led.name)},
                                  {QStringLiteral("max"), led.maxBrightness},
                              });
    }
    QSaveFile file(m_storePath);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("leds"), leds},
    };
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

void KeyboardDimmer::removeBackup() const
{
    QFile::remove(m_storePath);
}

bool KeyboardDimmer::recoverOriginals()
{
    if (!loadBackup()) {
        removeBackup();
        return true;
    }
    const QVector<Led> leds = scanLeds();
    QHash<QString, const Led *> byName;
    for (const Led &led : leds) byName.insert(led.name, &led);
    bool ok = true;
    for (auto it = m_savedBrightness.constBegin(); it != m_savedBrightness.constEnd(); ++it) {
        const auto led = byName.constFind(it.key());
        if (led == byName.constEnd()) continue;
        if (!writeBrightness(**led, it.value())) {
            ok = false;
            qWarning("Lumen: could not restore keyboard backlight %s (check permissions on %s)",
                     qPrintable(it.key()), qPrintable((*led)->brightnessPath));
        }
    }
    removeBackup();
    m_savedBrightness.clear();
    m_backupLoaded = false;
    return ok;
}

bool KeyboardDimmer::dim(double level)
{
    const double clampedLevel = std::clamp(level, 0.0, 1.0);
    const QVector<Led> leds = scanLeds();
    if (leds.isEmpty()) return false;

    if (!m_backupLoaded) {
        m_savedBrightness.clear();
        for (const Led &led : leds) m_savedBrightness.insert(led.name, led.brightness);
        m_backupLoaded = true;
        if (!saveBackup()) {
            qWarning("Lumen: could not save keyboard backlight backup at %s", qPrintable(m_storePath));
        }
    }

    bool any = false;
    for (const Led &led : leds) {
        const int target = std::clamp(static_cast<int>(std::lround(clampedLevel * led.maxBrightness)), 0, led.maxBrightness);
        if (target == led.brightness) continue;
        writeBrightness(led, target);
        any = true;
    }
    return any;
}

bool KeyboardDimmer::restore()
{
    if (!m_backupLoaded && !loadBackup()) {
        removeBackup();
        return true;
    }
    const QVector<Led> leds = scanLeds();
    QHash<QString, const Led *> byName;
    for (const Led &led : leds) byName.insert(led.name, &led);
    bool ok = true;
    for (auto it = m_savedBrightness.constBegin(); it != m_savedBrightness.constEnd(); ++it) {
        const auto led = byName.constFind(it.key());
        if (led == byName.constEnd()) continue;
        if (!writeBrightness(**led, it.value())) ok = false;
    }
    removeBackup();
    m_savedBrightness.clear();
    m_backupLoaded = false;
    return ok;
}

} // namespace lumen
