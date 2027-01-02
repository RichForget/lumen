#pragma once

#include <QObject>
#include <QString>

#include <functional>

namespace lumen {

// Sends break reminders through org.freedesktop.Notifications, falling back to
// the tray balloon (or another injected sink) when no notification service runs.
class Notifier : public QObject {
public:
    explicit Notifier(QObject *parent = nullptr);

    using Fallback = std::function<void(const QString &summary, const QString &body)>;
    void setFallback(Fallback fallback) { m_fallback = std::move(fallback); }

    void sendBreakReminder();
    void notify(const QString &summary, const QString &body);

    static QString breakTitle()
    {
        return QStringLiteral("Time for a 20-second break");
    }
    static QString breakBody()
    {
        return QStringLiteral("Look at something 20 feet away to relax your eyes.");
    }

private:
    Fallback m_fallback;
};

} // namespace lumen
