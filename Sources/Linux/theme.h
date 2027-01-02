#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QHash>
#include <QLocalSocket>
#include <QObject>
#include <QPalette>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QVariantMap>

namespace lumen {

// Follows the active Omarchy theme live: colors.toml, the shell surface tokens
// in shell.toml (menu, controls, typography, spacing), light/dark mode, and
// Hyprland's window rounding. Without Omarchy it falls back to a dark palette
// with Omarchy's fallback yellow accent.
class Theme : public QObject {
    Q_OBJECT

public:
    // Tests pass a temp current directory, a fake hyprctl, and their own event socket.
    explicit Theme(const QString &currentDirectory = {}, QObject *parent = nullptr, const QString &hyprctl = {},
                   const QString &hyprlandEvents = {});
    ~Theme() override;

    QColor accent() const { return color(QStringLiteral("accent")); }
    QColor accentForeground() const;
    QColor background() const { return color(QStringLiteral("background")); }
    QColor foreground() const { return color(QStringLiteral("foreground")); }
    QColor muted() const { return color(QStringLiteral("muted")); }
    QColor selection() const { return color(QStringLiteral("selection")); }
    QColor color(const QString &key) const;
    QVariantMap colors() const;
    bool light() const { return m_light; }
    int radius() const { return m_radius; }
    int borderWidth() const;
    int baseFontSize() const;
    double spacingScale() const;

    QColor menuBackground() const;
    QColor menuText() const;
    QColor menuBorder() const;
    QColor menuSelectedBackground() const;
    QColor menuSelectedText() const;
    QColor menuSelectedBorder() const;

    // States: normal, hover, focus, selected, pressed.
    QColor controlFill(const QString &state) const;
    QColor controlBorder(const QString &state) const;
    int controlBorderWidth(const QString &state) const;

    QPalette palette() const;
    QString styleSheet(const QString &checkIconPath = {}, const QString &chevronIconPath = {}) const;

    struct Palette {
        QHash<QString, QColor> colors;
        bool light = false;
    };
    static Palette readThemeColors(const QString &path);
    static QHash<QString, QString> readShellValues(const QString &path);

signals:
    void changed();

private:
    QColor shellColor(const QString &key, const QColor &fallback) const;
    QString shellValue(const QString &key) const;
    double shellNumber(const QString &key, double fallback) const;
    int shellInt(const QString &key, int fallback) const;
    bool hasShellValue(const QString &key) const;
    void reload();
    void refreshRounding();

    QString m_directory;
    QHash<QString, QColor> m_colors;
    QHash<QString, QString> m_shell;
    bool m_light = false;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QString m_hyprctl;
    int m_radius = 0;
    bool m_roundingAgain = false;
    QProcess m_roundingProcess;
    QTimer m_roundingTimeout;
    QLocalSocket m_events;
    QTimer m_reconnect;
};

} // namespace lumen
