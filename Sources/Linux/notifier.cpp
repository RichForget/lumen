#include "notifier.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QStringList>
#include <QVariantMap>

namespace lumen {

Notifier::Notifier(QObject *parent)
    : QObject(parent)
{
}

void Notifier::sendBreakReminder()
{
    notify(breakTitle(), breakBody());
}

void Notifier::notify(const QString &summary, const QString &body)
{
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        if (m_fallback) m_fallback(summary, body);
        return;
    }
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"),
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("Notify"));
    QVariantMap hints;
    hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("lumen"));
    hints.insert(QStringLiteral("category"), QStringLiteral("reminder"));
    message << QStringLiteral("Lumen")
            << 0u
            << QStringLiteral("lumen")
            << summary
            << body
            << QStringList()
            << hints
            << -1;
    const QDBusPendingCall pending = bus.asyncCall(message, 5000);
    auto *watcher = new QDBusPendingCallWatcher(pending, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, summary, body](QDBusPendingCallWatcher *call) {
                call->deleteLater();
                if (call->isError() && m_fallback) m_fallback(summary, body);
            });
}

} // namespace lumen
