#pragma once

#include <QString>
#include <QStringList>

namespace lumen {

// Best-effort system grayscale for the E-Paper preset, mirroring the macOS
// app's private UniversalAccess call:
//   - Hyprland: a global screen shader, with the previous shader saved/restored
//   - KDE Plasma: KWin's "grayscale" effect over D-Bus
//   - everything else: no-op; E-Paper still applies its neutral transfer table
class GrayscaleController {
public:
    explicit GrayscaleController(QString dataDir = QString());

    ~GrayscaleController();

    // Restore Hyprland's screen shader if a crash left Lumen's shader active.
    bool recoverOriginal();

    bool set(bool on, QString *error = nullptr);
    bool isActive() const { return m_active != Active::None; }
    bool isSupported() const;

private:
    enum class Active { None, Hyprland, KWin };
    enum class KWinResult { Unavailable, AlreadyLoaded, Loaded, Failed };

    bool setupHyprland() const;
    bool setHyprland(bool on, QString *error);
    static bool writeState(const QString &path, const QString &original);
    static bool readState(const QString &path, QString &original);
    KWinResult setKWin(bool on);

    QString m_dataDir;
    QString m_statePath;
    QString m_shaderPath;
    Active m_active = Active::None;
    bool m_kwinPreexisting = false;
    mutable bool m_hyprlandChecked = false;
    mutable bool m_hyprlandAvailable = false;
};

} // namespace lumen
