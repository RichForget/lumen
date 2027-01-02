#pragma once

#include "display_backend.h"
#include "filter_core.h"
#include "geoclue_location.h"
#include "global_hotkey.h"
#include "grayscale_controller.h"
#include "keyboard_dimmer.h"
#include "notifier.h"

#include <QDateTime>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

namespace lumen {

// Owns filter state, persistence, scheduling, break reminders, and the Linux
// hardware services. The UI talks only to this class.
class AppController : public QObject {
    Q_OBJECT

public:
    explicit AppController(bool testMode = false, QObject *parent = nullptr);
    ~AppController() override;

    // Initialize hardware services, recover crash leftovers, and apply saved state.
    void start();
    // Restore display/keyboard/grayscale and flush settings. Idempotent.
    void shutdown();

    const FilterState &state() const { return m_state; }
    void setState(const FilterState &state);
    void applyPreset(const QString &name);
    bool effectiveOn() const;

    void toggleFilter();
    void pause(double minutes);

    bool scheduleEnabled() const { return m_scheduleEnabled; }
    QString scheduleMode() const { return m_scheduleMode; }
    int scheduleStartMinutes() const { return m_scheduleStartMinutes; }
    int scheduleEndMinutes() const { return m_scheduleEndMinutes; }
    int breakIntervalMinutes() const { return m_breakIntervalMinutes; }

    void setScheduleEnabled(bool enabled);
    void setScheduleMode(const QString &mode);
    void setScheduleStartMinutes(int minutes);
    void setScheduleEndMinutes(int minutes);
    void setBreakIntervalMinutes(int minutes);

    void requestLocation();

    QString notice() const { return m_notice; }
    QString displayBackendName() const;
    QString displayBackendDescription() const;
    bool hasDisplayBackend() const;
    QString hotkeyStatus() const;
    QString grayscaleError() const { return m_grayscaleError; }

    // Test hooks. Hardware effects are already disabled in testMode.
    void setClockForTest(std::function<QDateTime()> clock);
    void setHardwareSuppressed(bool suppressed);
    void tick();

signals:
    void stateChanged();
    void effectiveChanged(bool on);
    void noticeChanged(const QString &notice);
    void breakReminderSent();
    void fallbackNotificationRequested(const QString &summary, const QString &body);

private slots:
    void onLocationChanged(double latitude, double longitude);
    void onLocationFailed(const QString &reason);
    void onHotkeyActivated();
    void onHotkeyFailed(const QString &reason);

private:
    void loadState();
    void loadSettings();
    void persistSettings();
    void applyState();
    void updateGrayscale(bool on);
    void refreshNotice();
    bool shouldBeOn() const;
    QDateTime nextScheduleBoundary() const;
    QDateTime nowLocal() const;
    QDateTime nowUtc() const;

    std::unique_ptr<QSettings> m_settings;
    QTimer m_timer;
    QTimer m_saveTimer;
    QTimer m_applyTimer;
    bool m_testMode = false;
    bool m_hardwareSuppressed = false;
    bool m_started = false;
    bool m_shutdownDone = false;
    bool m_fallbackTried = false;

    // Last hardware state successfully applied. tick() consults these so an
    // unchanged filter does not re-run hyprctl, memfd gamma writes, or sysfs
    // keyboard writes every 30 seconds.
    bool m_displayCacheValid = false;
    bool m_displayCacheOn = false;
    bool m_displayCacheGrayscale = false;
    QString m_displayCacheBackend;
    quint64 m_displayCacheRevision = 0;
    TransferTable m_displayCacheTable;
    bool m_keyboardCacheValid = false;
    double m_keyboardCacheTarget = -1.0;

    FilterState m_state;
    std::optional<QDateTime> m_pausedUntil;
    std::optional<QDateTime> m_overrideUntil;

    bool m_scheduleEnabled = false;
    QString m_scheduleMode = QStringLiteral("custom");
    int m_scheduleStartMinutes = 19 * 60;
    int m_scheduleEndMinutes = 7 * 60;
    int m_breakIntervalMinutes = 0;
    bool m_hasLocation = false;
    double m_latitude = 0.0;
    double m_longitude = 0.0;

    std::unique_ptr<DisplayBackend> m_display;
    std::unique_ptr<KeyboardDimmer> m_keyboard;
    std::unique_ptr<GrayscaleController> m_grayscale;
    std::unique_ptr<Notifier> m_notifier;
    GeoClueLocation *m_location = nullptr;
    GlobalHotkey *m_hotkey = nullptr;

    QString m_displayError;
    QString m_grayscaleError;
    QString m_hotkeyError;
    QString m_locationError;
    QString m_notice;

    std::function<QDateTime()> m_clock;
};

} // namespace lumen
