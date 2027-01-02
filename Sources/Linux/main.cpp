#include "app_controller.h"
#include "display_backend.h"
#include "lumen_paths.h"
#include "popover.h"
#include "selftest.h"
#include "theme.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QIcon>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QScreen>
#include <QSocketNotifier>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QTimer>
 
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstring>
#include <functional>

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef LUMEN_VERSION
#define LUMEN_VERSION "1.0.0"
#endif

namespace {

const char *kVersion = LUMEN_VERSION;

QString helpText()
{
    return QStringLiteral(
        "Lumen %1 — display filters for migraine and light sensitivity\n"
        "\n"
        "Usage: Lumen [options]\n"
        "\n"
        "Options:\n"
        "  --hidden       start in the background without opening the popover\n"
        "  --self-test    run the built-in checks and exit\n"
        "  --diagnose     print detected display backends and exit\n"
        "  --version      print the version and exit\n"
        "  -h, --help     show this help and exit\n"
        "\n"
        "Environment:\n"
        "  LUMEN_CONFIG_DIR, LUMEN_DATA_DIR, LUMEN_RUNTIME_DIR  override XDG locations\n"
        "  LUMEN_LIVE_TEST=1  let --self-test apply and restore a real gamma table\n"
        "  QT_QPA_PLATFORM    Qt platform plugin (offscreen is forced for --self-test)\n")
        .arg(QString::fromLatin1(kVersion));
}

QIcon makeLumenIcon(bool on, const QColor &color)
{
    QIcon icon;
    const QList<int> sizes = {16, 22, 24, 32, 48, 64, 128};
    for (int size : sizes) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const qreal side = size;
        const qreal cx = side / 2.0;
        const qreal cy = on ? side * 0.54 : side * 0.5;
        const qreal radius = side * 0.21;
        const QColor fill = color.isValid() ? color : QColor(0xE6, 0xE6, 0xE9);
        QPen pen(fill, std::max(1.4, side * 0.085), Qt::SolidLine, Qt::RoundCap);
        painter.setPen(pen);
        painter.setBrush(fill);

        const auto drawRay = [&](double angleDegrees) {
            const double angle = angleDegrees * 3.14159265358979323846 / 180.0;
            const QPointF a(cx + std::cos(angle) * radius * 1.55, cy - std::sin(angle) * radius * 1.55);
            const QPointF b(cx + std::cos(angle) * radius * 1.95, cy - std::sin(angle) * radius * 1.95);
            painter.drawLine(a, b);
        };

        if (on) {
            for (double angle : {25.0, 55.0, 90.0, 125.0, 155.0}) drawRay(angle);
            QPainterPath halfSun;
            const QRectF ellipse(cx - radius, cy - radius, radius * 2.0, radius * 2.0);
            halfSun.moveTo(cx - radius, cy);
            halfSun.arcTo(ellipse, 0.0, 180.0);
            halfSun.closeSubpath();
            painter.drawPath(halfSun);
            pen.setWidthF(std::max(1.6, side * 0.095));
            painter.setPen(pen);
            painter.drawLine(QPointF(side * 0.14, cy), QPointF(side * 0.86, cy));
        } else {
            for (double angle = 0.0; angle < 360.0; angle += 45.0) drawRay(angle);
            painter.drawEllipse(QPointF(cx, cy), radius, radius);
        }
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

class UnixSignalHandler : public QObject {
public:
    explicit UnixSignalHandler(QObject *parent = nullptr)
        : QObject(parent)
    {
        if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, m_fds) != 0) return;
        g_writeFd = m_fds[1];
        m_notifier = new QSocketNotifier(m_fds[0], QSocketNotifier::Read, this);
        connect(m_notifier, &QSocketNotifier::activated, this, [this] {
            char buffer[32];
            while (::read(m_fds[0], buffer, sizeof(buffer)) > 0) {}
            QCoreApplication::quit();
        });
        struct sigaction action {};
        action.sa_handler = &UnixSignalHandler::handler;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESTART;
        ::sigaction(SIGINT, &action, nullptr);
        ::sigaction(SIGTERM, &action, nullptr);
        ::sigaction(SIGHUP, &action, nullptr);
        std::signal(SIGPIPE, SIG_IGN);
    }

    ~UnixSignalHandler() override
    {
        g_writeFd = -1;
        for (int fd : m_fds) {
            if (fd >= 0) ::close(fd);
        }
    }

private:
    static void handler(int)
    {
        const char byte = 1;
        if (g_writeFd >= 0) {
            const ssize_t ignored = ::write(g_writeFd, &byte, 1);
            Q_UNUSED(ignored)
        }
    }

    int m_fds[2] = {-1, -1};
    QSocketNotifier *m_notifier = nullptr;
    static int g_writeFd;
};

int UnixSignalHandler::g_writeFd = -1;

} // namespace

int main(int argc, char **argv)
{
    QStringList arguments;
    for (int i = 1; i < argc; ++i) arguments.append(QString::fromLocal8Bit(argv[i]));

    if (arguments.contains(QStringLiteral("--version")) || arguments.contains(QStringLiteral("-V"))) {
        QTextStream(stdout) << "Lumen " << kVersion << " (Linux)\n";
        return 0;
    }
    if (arguments.contains(QStringLiteral("--help")) || arguments.contains(QStringLiteral("-h"))) {
        QTextStream(stdout) << helpText();
        return 0;
    }
    if (arguments.contains(QStringLiteral("--diagnose"))) {
        QTextStream out(stdout);
        out << "Lumen " << kVersion << " diagnostics\n";
        out << "session type: " << qEnvironmentVariable("XDG_SESSION_TYPE", QStringLiteral("(unset)")) << "\n";
        out << "WAYLAND_DISPLAY: " << qEnvironmentVariable("WAYLAND_DISPLAY", QStringLiteral("(unset)")) << "\n";
        out << "DISPLAY: " << qEnvironmentVariable("DISPLAY", QStringLiteral("(unset)")) << "\n";
        out << lumen::diagnoseDisplayBackends() << "\n";
        return 0;
    }
    for (const QString &argument : arguments) {
        if (argument != QLatin1String("--self-test") && argument != QLatin1String("--hidden")) {
            QTextStream(stderr) << "Lumen: unknown option " << argument << "\n\n" << helpText();
            return 2;
        }
    }

    const bool selfTest = arguments.contains(QStringLiteral("--self-test"));
    const bool hidden = arguments.contains(QStringLiteral("--hidden"));
    if (selfTest) qputenv("QT_QPA_PLATFORM", "offscreen");

    QCoreApplication::setApplicationName(QStringLiteral("Lumen"));
    QCoreApplication::setOrganizationName(QStringLiteral("Lumen"));
    QCoreApplication::setApplicationVersion(QString::fromLatin1(kVersion));
    QGuiApplication::setDesktopFileName(QStringLiteral("lumen"));
    QApplication app(argc, argv);

    if (selfTest) return lumen::runSelfTests();

    // ---- single instance -------------------------------------------------
    lumen::ensureDirectory(lumen::runtimeDir());
    const QString socketPath = QDir(lumen::runtimeDir()).filePath(QStringLiteral("lumen.sock"));
    const QString lockPath = QDir(lumen::runtimeDir()).filePath(QStringLiteral("lumen.lock"));
    QLockFile instanceLock(lockPath);
    instanceLock.setStaleLockTime(30000);
    if (!instanceLock.tryLock(100)) {
        QLocalSocket client;
        client.connectToServer(socketPath);
        if (client.waitForConnected(300)) {
            client.write("show\n");
            client.flush();
            client.waitForBytesWritten(300);
        }
        return 0;
    }
    QLocalServer::removeServer(socketPath);
    QLocalServer instanceServer;
    instanceServer.setSocketOptions(QLocalServer::UserAccessOption);
    if (!instanceServer.listen(socketPath)) {
        qWarning("Lumen: could not listen on %s: %s", qPrintable(socketPath), qPrintable(instanceServer.errorString()));
    }

    lumen::installLumenAccessibility();
    lumen::Theme theme;
    lumen::AppController controller(false);
    // LUMEN_FORCE_TRAY=1 exercises the Qt::Popup tray path on desktops (and
    // headless compositor tests) that have no StatusNotifier host.
    const bool forceTray = qEnvironmentVariableIntValue("LUMEN_FORCE_TRAY") == 1;
    const bool trayAvailable = forceTray || QSystemTrayIcon::isSystemTrayAvailable();
    lumen::Popover popover(&controller, trayAvailable, &theme);
    QApplication::setWindowIcon(makeLumenIcon(false, theme.accent()));
    QObject::connect(&theme, &lumen::Theme::changed, &popover, [&theme] {
        QApplication::setWindowIcon(makeLumenIcon(false, theme.accent()));
    });

    std::unique_ptr<QSystemTrayIcon> tray;
    QMenu trayMenu;
    if (trayAvailable) {
        QApplication::setQuitOnLastWindowClosed(false);
        tray = std::make_unique<QSystemTrayIcon>(makeLumenIcon(false, theme.muted()), &app);
        tray->setToolTip(QStringLiteral("Lumen — starting"));
        QAction *openAction = trayMenu.addAction(QStringLiteral("Open Lumen"));
        QAction *quitAction = trayMenu.addAction(QStringLiteral("Quit Lumen"));
        tray->setContextMenu(&trayMenu);
        QObject::connect(openAction, &QAction::triggered, &popover, [&popover, &tray] {
            popover.showNearTray(tray ? tray->geometry() : QRect());
        });
        QObject::connect(quitAction, &QAction::triggered, &app, &QCoreApplication::quit);
        QObject::connect(tray.get(), &QSystemTrayIcon::activated, &popover, [&popover, &tray](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::MiddleClick) {
                popover.toggleNearTray(tray ? tray->geometry() : QRect());
            }
        });
        const auto updateTray = [&controller, &tray, &theme] {
            const bool on = controller.effectiveOn();
            tray->setIcon(makeLumenIcon(on, on ? theme.accent() : theme.muted()));
            QString tooltip = on ? QStringLiteral("Lumen — filter on") : QStringLiteral("Lumen — filter off");
            if (!controller.notice().isEmpty()) tooltip += QLatin1Char('\n') + controller.notice();
            tray->setToolTip(tooltip);
        };
        QObject::connect(&controller, &lumen::AppController::effectiveChanged, &popover, [updateTray](bool) { updateTray(); });
        QObject::connect(&controller, &lumen::AppController::noticeChanged, &popover, [updateTray](const QString &) { updateTray(); });
        QObject::connect(&theme, &lumen::Theme::changed, &popover, [updateTray] { updateTray(); });
        QObject::connect(&controller, &lumen::AppController::fallbackNotificationRequested, &popover,
                         [&tray](const QString &summary, const QString &body) {
                             tray->showMessage(summary, body, QSystemTrayIcon::Information, 10000);
                         });
        tray->show();
    } else {
        QApplication::setQuitOnLastWindowClosed(true);
        QObject::connect(&controller, &lumen::AppController::fallbackNotificationRequested, &popover,
                         [](const QString &summary, const QString &body) {
                             qWarning("Lumen: %s — %s", qPrintable(summary), qPrintable(body));
                         });
    }

    const auto showFromSecondInstance = [&popover, &tray] {
        popover.showNearTray(tray ? tray->geometry() : QRect());
    };
    QObject::connect(&instanceServer, &QLocalServer::newConnection, &popover, [&instanceServer, &showFromSecondInstance] {
        while (QLocalSocket *socket = instanceServer.nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::readyRead, socket, [socket, &showFromSecondInstance] {
                const QByteArray message = socket->readAll();
                if (message.contains("show")) showFromSecondInstance();
                socket->disconnectFromServer();
                socket->deleteLater();
            });
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        }
    });

    UnixSignalHandler signalHandler;
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &controller, &lumen::AppController::shutdown);

    controller.start();

    if (!hidden) {
        if (tray) {
            QTimer::singleShot(250, &popover, [&popover, &tray] {
                popover.showNearTray(tray ? tray->geometry() : QRect());
            });
        } else {
            popover.showNearTray();
        }
    }

    const int exitCode = app.exec();
    popover.hide();
    tray.reset();
    instanceServer.close();
    instanceLock.unlock();
    return exitCode;
}
