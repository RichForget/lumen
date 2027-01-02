#pragma once

#include <QHash>
#include <QString>
#include <QVector>

namespace lumen {

// Dims the Linux keyboard backlight through sysfs (/sys/class/leds/*::kbd_backlight).
// Original brightness levels are kept in a crash-recovery file. Machines without
// a writable backlight are a silent no-op, matching the macOS app's best-effort
// keyboard handling.
class KeyboardDimmer {
public:
    explicit KeyboardDimmer(QString ledsRoot = QStringLiteral("/sys/class/leds"),
                            QString storePath = QString());

    // Restore levels left behind by a previous crash. Safe to call once at startup.
    bool recoverOriginals();

    // level is 0...1 (1 = full brightness). Captures originals on first call.
    bool dim(double level);
    bool restore();

    bool hasBackup() const { return m_backupLoaded; }
    QString storePath() const { return m_storePath; }

private:
    struct Led {
        QString name;
        QString brightnessPath;
        int brightness = 0;
        int maxBrightness = 0;
    };

    QVector<Led> scanLeds() const;
    bool loadBackup();
    bool saveBackup() const;
    void removeBackup() const;
    static bool writeBrightness(const Led &led, int value);

    QString m_ledsRoot;
    QString m_storePath;
    bool m_backupLoaded = false;
    QHash<QString, int> m_savedBrightness;
};

} // namespace lumen
