#include "global_hotkey.h"

#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QSocketNotifier>
#include <QStringList>
#include <QVariantList>

#ifdef LUMEN_HAVE_X11
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#endif

namespace lumen {

namespace {

const QString kPortalService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString kPortalPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString kGlobalShortcutsInterface = QStringLiteral("org.freedesktop.portal.GlobalShortcuts");
const QString kRequestInterface = QStringLiteral("org.freedesktop.portal.Request");
const QString kSessionInterface = QStringLiteral("org.freedesktop.portal.Session");

struct PortalShortcut {
    QString id;
    QVariantMap properties;
};

using PortalShortcutList = QList<PortalShortcut>;

QDBusArgument &operator<<(QDBusArgument &argument, const PortalShortcut &shortcut)
{
    argument.beginStructure();
    argument << shortcut.id << shortcut.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, PortalShortcut &shortcut)
{
    argument.beginStructure();
    argument >> shortcut.id >> shortcut.properties;
    argument.endStructure();
    return argument;
}

void registerPortalTypes()
{
    static const bool registered = [] {
        qDBusRegisterMetaType<PortalShortcut>();
        qDBusRegisterMetaType<PortalShortcutList>();
        return true;
    }();
    Q_UNUSED(registered)
}

#ifdef LUMEN_HAVE_X11
bool gGrabFailed = false;

int grabErrorHandler(Display *, XErrorEvent *event)
{
    if (event && event->error_code == BadAccess) gGrabFailed = true;
    return 0;
}
#endif

} // namespace

QVariantMap portalToggleShortcutProperties()
{
    return QVariantMap{
        {QStringLiteral("description"), QStringLiteral("Toggle the Lumen display filter")},
        {QStringLiteral("preferred_trigger"), QStringLiteral("CTRL+SHIFT+e")},
    };
}

#ifdef LUMEN_HAVE_X11
struct GlobalHotkey::X11State {
    Display *display = nullptr;
    Window root = None;
    int keycode = 0;
    std::unique_ptr<QSocketNotifier> notifier;
    bool keyDown = false;
};
#endif

GlobalHotkey::GlobalHotkey(QObject *parent)
    : QObject(parent)
    , m_bus(QDBusConnection::sessionBus())
{
    registerPortalTypes();
}

GlobalHotkey::~GlobalHotkey()
{
    unregisterHotkey();
}

bool GlobalHotkey::isRegistered() const
{
    return m_mode != Mode::Inactive;
}

QString GlobalHotkey::nextToken(const QString &prefix)
{
    ++m_tokenCounter;
    return QStringLiteral("lumen_%1_%2").arg(prefix).arg(m_tokenCounter);
}

QString GlobalHotkey::requestPathForToken(const QString &token) const
{
    QString sender = m_bus.baseService();
    if (sender.startsWith(QLatin1Char(':'))) sender.remove(0, 1);
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));
    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
}

void GlobalHotkey::registerHotkey()
{
    if (m_mode != Mode::Inactive || m_pending != Pending::Idle) return;
    m_status.clear();
    m_waylandSession = !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")
        || qEnvironmentVariable("XDG_SESSION_TYPE").compare(QStringLiteral("wayland"), Qt::CaseInsensitive) == 0;
    if (m_waylandSession) {
        registerPortal();
        return;
    }
    if (!qEnvironmentVariableIsEmpty("DISPLAY")) {
        if (setupX11()) return;
        return;
    }
    m_status = QStringLiteral("no Wayland session or X display for the global hotkey");
    emit registrationFailed(m_status);
}

void GlobalHotkey::registerPortal()
{
    if (!m_bus.isConnected()) {
        const QString reason = QStringLiteral("no D-Bus session bus for the GlobalShortcuts portal");
        m_status = reason;
        emit registrationFailed(reason);
        return;
    }
    const int generation = ++m_generation;
    const QString token = nextToken(QStringLiteral("create"));
    const QString sessionToken = nextToken(QStringLiteral("session"));
    m_requestPath = requestPathForToken(token);
    m_pending = Pending::CreateSession;
    m_mode = Mode::Portal;

    if (!m_bus.connect(kPortalService, m_requestPath, kRequestInterface, QStringLiteral("Response"),
                       this, SLOT(onPortalResponse(uint,QVariantMap)))) {
        failPortal(QStringLiteral("could not subscribe to portal request responses"));
        return;
    }
    m_portalResponseConnected = true;

    QDBusMessage message = QDBusMessage::createMethodCall(
        kPortalService, kPortalPath, kGlobalShortcutsInterface, QStringLiteral("CreateSession"));
    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), token);
    options.insert(QStringLiteral("session_handle_token"), sessionToken);
    message << options;
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message, 10000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, generation](QDBusPendingCallWatcher *call) {
                call->deleteLater();
                if (generation != m_generation || call->isError()) {
                    if (generation == m_generation) {
                        portalCallFailed(QStringLiteral("GlobalShortcuts.CreateSession"), call->error().message());
                    }
                    return;
                }
                // The request handle is predictable from handle_token. If the
                // portal returned a different path, listen there as well.
                const QList<QVariant> arguments = call->reply().arguments();
                if (arguments.isEmpty()) return;
                const QString actualPath = arguments.constFirst().value<QDBusObjectPath>().path();
                if (!actualPath.isEmpty() && actualPath != m_requestPath && m_pending == Pending::CreateSession) {
                    m_bus.connect(kPortalService, actualPath, kRequestInterface, QStringLiteral("Response"),
                                  this, SLOT(onPortalResponse(uint,QVariantMap)));
                }
            });
}

void GlobalHotkey::bindPortalShortcuts()
{
    const int generation = ++m_generation;
    const QString token = nextToken(QStringLiteral("bind"));
    const QString requestPath = requestPathForToken(token);
    m_requestPath = requestPath;
    m_pending = Pending::BindShortcuts;

    if (!m_bus.connect(kPortalService, requestPath, kRequestInterface, QStringLiteral("Response"),
                       this, SLOT(onPortalResponse(uint,QVariantMap)))) {
        failPortal(QStringLiteral("could not subscribe to portal BindShortcuts responses"));
        return;
    }
    m_portalResponseConnected = true;

    if (!m_portalActivatedConnected) {
        m_portalActivatedConnected = m_bus.connect(
            kPortalService, kPortalPath, kGlobalShortcutsInterface, QStringLiteral("Activated"),
            this, SLOT(onPortalActivated(QDBusObjectPath,QString,qulonglong,QVariantMap)));
        if (!m_portalActivatedConnected) {
            failPortal(QStringLiteral("could not subscribe to portal shortcut activations"));
            return;
        }
    }

    PortalShortcut shortcut;
    shortcut.id = QStringLiteral("toggle");
    shortcut.properties = portalToggleShortcutProperties();
    PortalShortcutList shortcuts;
    shortcuts.append(shortcut);
    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), token);

    QDBusMessage message = QDBusMessage::createMethodCall(
        kPortalService, kPortalPath, kGlobalShortcutsInterface, QStringLiteral("BindShortcuts"));
    message << QDBusObjectPath(m_sessionPath) << QVariant::fromValue(shortcuts) << QString() << options;
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message, 30000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, generation](QDBusPendingCallWatcher *call) {
                call->deleteLater();
                if (generation != m_generation) return;
                if (call->isError()) {
                    portalCallFailed(QStringLiteral("GlobalShortcuts.BindShortcuts"), call->error().message());
                    return;
                }
                const QList<QVariant> arguments = call->reply().arguments();
                if (!arguments.isEmpty()) {
                    const QString actualPath = arguments.constFirst().value<QDBusObjectPath>().path();
                    if (!actualPath.isEmpty() && actualPath != m_requestPath && m_pending == Pending::BindShortcuts) {
                        m_bus.connect(kPortalService, actualPath, kRequestInterface, QStringLiteral("Response"),
                                      this, SLOT(onPortalResponse(uint,QVariantMap)));
                    }
                }
            });
}

void GlobalHotkey::onPortalResponse(uint response, const QVariantMap &results)
{
    const Pending pending = m_pending;
    m_pending = Pending::Idle;
    if (m_portalResponseConnected && !m_requestPath.isEmpty()) {
        m_bus.disconnect(kPortalService, m_requestPath, kRequestInterface, QStringLiteral("Response"),
                         this, SLOT(onPortalResponse(uint,QVariantMap)));
        m_portalResponseConnected = false;
    }
    m_requestPath.clear();

    if (response != 0) {
        failPortal(response == 1 ? QStringLiteral("global shortcut request was cancelled")
                                 : QStringLiteral("global shortcut request was rejected by the portal"));
        return;
    }
    if (pending == Pending::CreateSession) {
        const QVariant handle = results.value(QStringLiteral("session_handle"));
        if (handle.metaType() == QMetaType::fromType<QDBusObjectPath>()) {
            m_sessionPath = handle.value<QDBusObjectPath>().path();
        } else {
            m_sessionPath = handle.toString();
        }
        if (m_sessionPath.isEmpty()) {
            failPortal(QStringLiteral("GlobalShortcuts portal returned no session handle"));
            return;
        }
        bindPortalShortcuts();
    } else if (pending == Pending::BindShortcuts) {
        m_mode = Mode::Portal;
        m_pending = Pending::Idle;
        m_status = QStringLiteral("portal shortcut Control+Shift+E");
    }
}

void GlobalHotkey::onPortalActivated(const QDBusObjectPath &sessionHandle, const QString &shortcutId,
                                     qulonglong timestamp, const QVariantMap &options)
{
    Q_UNUSED(timestamp)
    Q_UNUSED(options)
    if (m_mode != Mode::Portal || m_pending != Pending::Idle) return;
    if (sessionHandle.path() != m_sessionPath) return;
    if (shortcutId == QLatin1String("toggle")) emit activated();
}

void GlobalHotkey::portalCallFailed(const QString &what, const QString &message)
{
    failPortal(QStringLiteral("%1 failed: %2").arg(what, message));
}

void GlobalHotkey::failPortal(const QString &reason)
{
    ++m_generation;
    closePortalSession();
    m_pending = Pending::Idle;
    if (m_portalActivatedConnected) {
        m_bus.disconnect(kPortalService, kPortalPath, kGlobalShortcutsInterface, QStringLiteral("Activated"),
                         this, SLOT(onPortalActivated(QDBusObjectPath,QString,qulonglong,QVariantMap)));
        m_portalActivatedConnected = false;
    }
    if (m_portalResponseConnected && !m_requestPath.isEmpty()) {
        m_bus.disconnect(kPortalService, m_requestPath, kRequestInterface, QStringLiteral("Response"),
                         this, SLOT(onPortalResponse(uint,QVariantMap)));
        m_portalResponseConnected = false;
    }
    m_requestPath.clear();
    m_mode = Mode::Inactive;
    m_status = reason;
    emit registrationFailed(reason);
}

void GlobalHotkey::closePortalSession()
{
    if (m_sessionPath.isEmpty() || !m_bus.isConnected()) {
        m_sessionPath.clear();
        return;
    }
    QDBusMessage close = QDBusMessage::createMethodCall(
        kPortalService, m_sessionPath, kSessionInterface, QStringLiteral("Close"));
    m_bus.asyncCall(close, 2000);
    m_sessionPath.clear();
}

void GlobalHotkey::unregisterHotkey()
{
    ++m_generation;
    if (m_mode == Mode::Portal || !m_sessionPath.isEmpty() || m_portalResponseConnected || m_portalActivatedConnected) {
        closePortalSession();
        if (m_portalActivatedConnected) {
            m_bus.disconnect(kPortalService, kPortalPath, kGlobalShortcutsInterface, QStringLiteral("Activated"),
                             this, SLOT(onPortalActivated(QDBusObjectPath,QString,qulonglong,QVariantMap)));
            m_portalActivatedConnected = false;
        }
        if (m_portalResponseConnected && !m_requestPath.isEmpty()) {
            m_bus.disconnect(kPortalService, m_requestPath, kRequestInterface, QStringLiteral("Response"),
                             this, SLOT(onPortalResponse(uint,QVariantMap)));
            m_portalResponseConnected = false;
        }
        m_requestPath.clear();
        m_pending = Pending::Idle;
        m_mode = Mode::Inactive;
        m_status.clear();
    }
    teardownX11();
}

bool GlobalHotkey::setupX11()
{
#ifdef LUMEN_HAVE_X11
    Display *display = XOpenDisplay(nullptr);
    if (!display) {
        m_status = QStringLiteral("cannot open the X display for the global hotkey");
        emit registrationFailed(m_status);
        return false;
    }
    int opcode = 0, event = 0, error = 0;
    if (XQueryExtension(display, "XWAYLAND", &opcode, &event, &error)) {
        XCloseDisplay(display);
        m_status = QStringLiteral("XWayland cannot register global hotkeys; a GlobalShortcuts portal is required on Wayland");
        emit registrationFailed(m_status);
        return false;
    }
    const Window root = DefaultRootWindow(display);
    const KeyCode keycode = XKeysymToKeycode(display, XK_e);
    if (!keycode) {
        XCloseDisplay(display);
        m_status = QStringLiteral("this keyboard layout has no keycode for E");
        emit registrationFailed(m_status);
        return false;
    }
    Bool detectable = False;
    XkbSetDetectableAutoRepeat(display, True, &detectable);
    Q_UNUSED(detectable)

    gGrabFailed = false;
    XErrorHandler previousHandler = XSetErrorHandler(grabErrorHandler);
    const unsigned int baseModifiers = ControlMask | ShiftMask;
    const unsigned int extraModifiers[] = {0u, LockMask, Mod2Mask, LockMask | Mod2Mask};
    for (unsigned int extra : extraModifiers) {
        XGrabKey(display, keycode, baseModifiers | extra, root, True, GrabModeAsync, GrabModeAsync);
    }
    XSync(display, False);
    XSetErrorHandler(previousHandler);
    if (gGrabFailed) {
        for (unsigned int extra : extraModifiers) {
            XUngrabKey(display, keycode, baseModifiers | extra, root);
        }
        XSync(display, False);
        XCloseDisplay(display);
        m_status = QStringLiteral("Control+Shift+E is already grabbed by another X11 client");
        emit registrationFailed(m_status);
        return false;
    }

    auto state = std::make_unique<X11State>();
    state->display = display;
    state->root = root;
    state->keycode = keycode;
    state->notifier = std::make_unique<QSocketNotifier>(ConnectionNumber(display), QSocketNotifier::Read);
    connect(state->notifier.get(), &QSocketNotifier::activated, this, [this] {
        if (!m_x11 || !m_x11->display) return;
        X11State *x11 = m_x11.get();
        while (XPending(x11->display) > 0) {
            XEvent xevent{};
            XNextEvent(x11->display, &xevent);
            if (xevent.type == KeyPress && xevent.xkey.keycode == static_cast<unsigned int>(x11->keycode)) {
                const unsigned int state = xevent.xkey.state & ~(LockMask | Mod2Mask);
                if (state == (ControlMask | ShiftMask)) {
                    if (!x11->keyDown) {
                        x11->keyDown = true;
                        emit activated();
                    }
                }
            } else if (xevent.type == KeyRelease && xevent.xkey.keycode == static_cast<unsigned int>(x11->keycode)) {
                x11->keyDown = false;
            }
        }
    });
    m_x11 = std::move(state);
    m_mode = Mode::X11;
    m_status = QStringLiteral("X11 key grab Control+Shift+E");
    return true;
#else
    m_status = QStringLiteral("Lumen was built without X11 hotkey support");
    emit registrationFailed(m_status);
    return false;
#endif
}

void GlobalHotkey::teardownX11()
{
#ifdef LUMEN_HAVE_X11
    if (!m_x11) return;
    if (m_x11->display) {
        const unsigned int baseModifiers = ControlMask | ShiftMask;
        const unsigned int extraModifiers[] = {0u, LockMask, Mod2Mask, LockMask | Mod2Mask};
        for (unsigned int extra : extraModifiers) {
            XUngrabKey(m_x11->display, m_x11->keycode, baseModifiers | extra, m_x11->root);
        }
        XSync(m_x11->display, False);
    }
    m_x11->notifier.reset();
    if (m_x11->display) XCloseDisplay(m_x11->display);
    m_x11.reset();
    if (m_mode == Mode::X11) {
        m_mode = Mode::Inactive;
        m_status.clear();
    }
#endif
}

} // namespace lumen
