#pragma once

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <memory>

namespace lumen {

// Properties sent to the GlobalShortcuts portal for the toggle shortcut.
QVariantMap portalToggleShortcutProperties();

// Global Control+Shift+E toggle. On Wayland this uses the XDG Desktop Portal
// GlobalShortcuts interface; on X11 it grabs the key through Xlib. The class
// reports registration failures instead of throwing, because headless sessions
// and remote desktops may have no portal or X server at all.
class GlobalHotkey : public QObject {
    Q_OBJECT

public:
    explicit GlobalHotkey(QObject *parent = nullptr);
    ~GlobalHotkey() override;

    void registerHotkey();
    void unregisterHotkey();

    QString status() const { return m_status; }
    bool isRegistered() const;

signals:
    void activated();
    void registrationFailed(const QString &reason);

private slots:
    void onPortalResponse(uint response, const QVariantMap &results);
    void onPortalActivated(const QDBusObjectPath &sessionHandle, const QString &shortcutId,
                           qulonglong timestamp, const QVariantMap &options);

private:
    struct X11State;
    enum class Mode { Inactive, Portal, X11 };
    enum class Pending { Idle, CreateSession, BindShortcuts };

    void registerPortal();
    void bindPortalShortcuts();
    bool setupX11();
    void teardownX11();
    void failPortal(const QString &reason);
    void closePortalSession();
    void portalCallFailed(const QString &what, const QString &message);
    QString nextToken(const QString &prefix);
    QString requestPathForToken(const QString &token) const;

    Mode m_mode = Mode::Inactive;
    Pending m_pending = Pending::Idle;
    QDBusConnection m_bus;
    QString m_requestPath;
    QString m_sessionPath;
    int m_tokenCounter = 0;
    int m_generation = 0;
    bool m_portalResponseConnected = false;
    bool m_portalActivatedConnected = false;
    bool m_waylandSession = false;
    QString m_status;
#ifdef LUMEN_HAVE_X11
    std::unique_ptr<X11State> m_x11;
#endif
};

} // namespace lumen
