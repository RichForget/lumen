#include "app_controller.h"

#include "lumen_paths.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalBlocker>
#include <QStringList>
#include <QTime>

#include <algorithm>

namespace lumen {

namespace {
constexpr int kTimerIntervalMs = 30000;

bool sameTable(const TransferTable &a, const TransferTable &b)
{
    return a.red == b.red && a.green == b.green && a.blue == b.blue;
}
} // namespace

AppController::AppController(bool testMode, QObject *parent)
    : QObject(parent)
    , m_testMode(testMode)
    , m_hardwareSuppressed(testMode)
    , m_clock([] { return QDateTime::currentDateTime(); })
{
    ensureDirectory(configDir());
    m_settings = std::make_unique<QSettings>(configFilePath(), QSettings::IniFormat);
    loadState();
    loadSettings();

    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(400);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] { m_settings->sync(); });

    // Hyprland's screen_shader recompiles GLSL when the shader file changes, so
    // coalesce rapid slider updates instead of recompiling on every step.
    m_applyTimer.setSingleShot(true);
    m_applyTimer.setInterval(70);
    connect(&m_applyTimer, &QTimer::timeout, this, &AppController::applyState);

    if (!m_testMode) {
        m_timer.setInterval(kTimerIntervalMs);
        connect(&m_timer, &QTimer::timeout, this, &AppController::tick);
    }
}

AppController::~AppController()
{
    shutdown();
}

void AppController::loadState()
{
    const QString json = m_settings->value(QStringLiteral("lumen/filter")).toString();
    if (json.isEmpty()) return;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isObject()) return;
    if (const auto loaded = FilterState::fromJson(document.object())) m_state = *loaded;
}

void AppController::loadSettings()
{
    m_scheduleEnabled = m_settings->value(QStringLiteral("lumen/scheduleEnabled"), false).toBool();
    const QString mode = m_settings->value(QStringLiteral("lumen/scheduleMode"), QStringLiteral("custom")).toString();
    m_scheduleMode = mode == QLatin1String("sunset") ? QStringLiteral("sunset") : QStringLiteral("custom");
    m_scheduleStartMinutes = std::clamp(m_settings->value(QStringLiteral("lumen/scheduleStart"), 19 * 60).toInt(), 0, 24 * 60 - 1);
    m_scheduleEndMinutes = std::clamp(m_settings->value(QStringLiteral("lumen/scheduleEnd"), 7 * 60).toInt(), 0, 24 * 60 - 1);
    m_breakIntervalMinutes = std::max(0, m_settings->value(QStringLiteral("lumen/breakInterval"), 0).toInt());
}

void AppController::persistSettings()
{
    m_settings->setValue(QStringLiteral("lumen/scheduleEnabled"), m_scheduleEnabled);
    m_settings->setValue(QStringLiteral("lumen/scheduleMode"), m_scheduleMode);
    m_settings->setValue(QStringLiteral("lumen/scheduleStart"), m_scheduleStartMinutes);
    m_settings->setValue(QStringLiteral("lumen/scheduleEnd"), m_scheduleEndMinutes);
    m_settings->setValue(QStringLiteral("lumen/breakInterval"), m_breakIntervalMinutes);
    m_settings->sync();
}

void AppController::start()
{
    if (m_started || m_testMode) {
        if (!m_started) applyState();
        return;
    }
    m_started = true;
    m_shutdownDone = false;

    QString diagnostic;
    m_display = createDisplayBackend(&diagnostic);
    QString recoveryError;
    if (m_display && m_display->isAvailable()) {
        m_display->recoverOriginals(&recoveryError);
        m_displayError.clear();
    } else {
        m_displayError = diagnostic.isEmpty()
            ? (m_display ? m_display->description() : QStringLiteral("No display backend"))
            : diagnostic;
    }
    if (!recoveryError.isEmpty()) qWarning("Lumen: %s", qPrintable(recoveryError));

    m_keyboard = std::make_unique<KeyboardDimmer>();
    m_keyboard->recoverOriginals();
    m_grayscale = std::make_unique<GrayscaleController>();
    m_grayscale->recoverOriginal();

    m_notifier = std::make_unique<Notifier>(this);
    m_notifier->setFallback([this](const QString &summary, const QString &body) {
        emit fallbackNotificationRequested(summary, body);
    });

    m_location = new GeoClueLocation(this);
    connect(m_location, &GeoClueLocation::locationChanged, this, &AppController::onLocationChanged);
    connect(m_location, &GeoClueLocation::failed, this, &AppController::onLocationFailed);

    m_hotkey = new GlobalHotkey(this);
    connect(m_hotkey, &GlobalHotkey::activated, this, &AppController::onHotkeyActivated);
    connect(m_hotkey, &GlobalHotkey::registrationFailed, this, &AppController::onHotkeyFailed);
    m_hotkey->registerHotkey();

    m_timer.start();
    if (m_scheduleEnabled && m_scheduleMode == QLatin1String("sunset")) requestLocation();
    refreshNotice();
    applyState();
}

void AppController::shutdown()
{
    if (m_shutdownDone) return;
    m_shutdownDone = true;
    m_timer.stop();
    m_saveTimer.stop();
    m_applyTimer.stop();
    if (m_started && !m_testMode) {
        if (m_hotkey) m_hotkey->unregisterHotkey();
        if (m_grayscale) m_grayscale->set(false);
        if (m_keyboard) m_keyboard->restore();
        if (m_display) m_display->restore();
    }
    if (m_settings) m_settings->sync();
    m_started = false;
}

void AppController::setState(const FilterState &newState)
{
    m_state = newState;
    m_settings->setValue(QStringLiteral("lumen/filter"),
                         QString::fromUtf8(QJsonDocument(m_state.toJson()).toJson(QJsonDocument::Compact)));
    m_saveTimer.start();
    emit stateChanged();
    if (m_display && m_display->handlesGrayscale()) m_applyTimer.start();
    else applyState();
}

void AppController::applyPreset(const QString &name)
{
    const FilterPreset *preset = findPresetByName(name);
    if (!preset) return;
    FilterState next = preset->state;
    next.enabled = true;
    next.presetName = name;
    // Applying a preset must be visible immediately even when the schedule is
    // currently holding the filter off; in that case override until the next
    // schedule boundary. When the schedule is already on, follow it normally.
    if (m_scheduleEnabled) {
        if (shouldBeOn()) m_overrideUntil.reset();
        else m_overrideUntil = nextScheduleBoundary();
    } else {
        m_overrideUntil.reset();
    }
    setState(next);
}

QDateTime AppController::nowLocal() const
{
    return m_clock();
}

QDateTime AppController::nowUtc() const
{
    return m_clock().toUTC();
}

bool AppController::shouldBeOn() const
{
    if (m_scheduleMode == QLatin1String("sunset") && m_hasLocation) {
        const QDateTime local = nowLocal();
        const SolarTimes times = solarTimes(m_latitude, m_longitude, local.date(), local.timeZone());
        if (times.sunset && times.sunrise) return local >= *times.sunset || local < *times.sunrise;
        return m_state.enabled;
    }
    const QTime time = nowLocal().time();
    const int minutes = time.hour() * 60 + time.minute();
    if (m_scheduleStartMinutes <= m_scheduleEndMinutes) {
        return minutes >= m_scheduleStartMinutes && minutes < m_scheduleEndMinutes;
    }
    return minutes >= m_scheduleStartMinutes || minutes < m_scheduleEndMinutes;
}

bool AppController::effectiveOn() const
{
    const QDateTime now = nowUtc();
    if (m_pausedUntil && now < *m_pausedUntil) return false;
    if (m_scheduleEnabled && (!m_overrideUntil || now >= *m_overrideUntil)) return shouldBeOn();
    return m_state.enabled;
}

QDateTime AppController::nextScheduleBoundary() const
{
    const QDateTime local = nowLocal();
    const QDate today = local.date();
    const QTimeZone zone = local.timeZone();
    QList<QDateTime> candidates;
    if (m_scheduleMode == QLatin1String("sunset")) {
        if (!m_hasLocation) return local.addDays(1).toUTC();
        for (int dayOffset : {0, 1, 2}) {
            const SolarTimes times = solarTimes(m_latitude, m_longitude, today.addDays(dayOffset), zone);
            if (times.sunset && *times.sunset > local) candidates.append(*times.sunset);
            if (times.sunrise && *times.sunrise > local) candidates.append(*times.sunrise);
        }
        std::sort(candidates.begin(), candidates.end());
        if (!candidates.isEmpty()) return candidates.constFirst().toUTC();
        return local.addDays(1).toUTC();
    }
    for (int dayOffset : {0, 1}) {
        const QDate date = today.addDays(dayOffset);
        for (int minutes : {m_scheduleStartMinutes, m_scheduleEndMinutes}) {
            const QDateTime candidate(date, QTime(minutes / 60, minutes % 60, 0), zone);
            if (candidate.isValid() && candidate > local) candidates.append(candidate);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    if (!candidates.isEmpty()) return candidates.constFirst().toUTC();
    return local.addDays(1).toUTC();
}

void AppController::toggleFilter()
{
    // Toggle what the user currently sees, not the saved state that the
    // schedule may be overriding. Otherwise one click can appear to do nothing
    // when the schedule (not state.enabled) is holding the filter on.
    FilterState next = m_state;
    next.enabled = !effectiveOn();
    if (m_scheduleEnabled) m_overrideUntil = nextScheduleBoundary();
    else m_overrideUntil.reset();
    setState(next);
}

void AppController::pause(double minutes)
{
    m_pausedUntil = nowUtc().addSecs(static_cast<qint64>(minutes * 60.0));
    applyState();
}

void AppController::setScheduleEnabled(bool enabled)
{
    if (m_scheduleEnabled == enabled) return;
    m_scheduleEnabled = enabled;
    if (!enabled) m_overrideUntil.reset();
    persistSettings();
    if (enabled && m_scheduleMode == QLatin1String("sunset")) requestLocation();
    applyState();
}

void AppController::setScheduleMode(const QString &mode)
{
    const QString normalized = mode == QLatin1String("sunset") ? QStringLiteral("sunset") : QStringLiteral("custom");
    if (m_scheduleMode == normalized) return;
    m_scheduleMode = normalized;
    m_overrideUntil.reset();
    persistSettings();
    if (m_scheduleMode == QLatin1String("sunset")) requestLocation();
    applyState();
}

void AppController::setScheduleStartMinutes(int minutes)
{
    m_scheduleStartMinutes = std::clamp(minutes, 0, 24 * 60 - 1);
    m_overrideUntil.reset();
    persistSettings();
    applyState();
}

void AppController::setScheduleEndMinutes(int minutes)
{
    m_scheduleEndMinutes = std::clamp(minutes, 0, 24 * 60 - 1);
    m_overrideUntil.reset();
    persistSettings();
    applyState();
}

void AppController::setBreakIntervalMinutes(int minutes)
{
    m_breakIntervalMinutes = std::max(0, minutes);
    persistSettings();
}

void AppController::requestLocation()
{
    if (m_testMode) return;
    if (!m_location) {
        m_locationError = QStringLiteral("GeoClue location is not available yet");
        refreshNotice();
        return;
    }
    m_locationError.clear();
    refreshNotice();
    m_location->request();
}

void AppController::onLocationChanged(double latitude, double longitude)
{
    m_hasLocation = true;
    m_latitude = latitude;
    m_longitude = longitude;
    m_locationError.clear();
    refreshNotice();
    applyState();
}

void AppController::onLocationFailed(const QString &reason)
{
    m_locationError = reason;
    refreshNotice();
}

void AppController::onHotkeyActivated()
{
    toggleFilter();
}

void AppController::onHotkeyFailed(const QString &reason)
{
    m_hotkeyError = reason;
    refreshNotice();
}

void AppController::updateGrayscale(bool on)
{
    if (!m_grayscale) return;
    if (m_display && m_display->handlesGrayscale()) {
        // The shader backend already combined grayscale into its transfer-table
        // shader; the separate Hyprland/KWin controller must stay out of it.
        // Do not restore here: that would overwrite the combined filter shader.
        m_grayscaleError.clear();
        return;
    }
    QString error;
    const bool want = on && m_state.isGrayscale;
    const bool ok = m_grayscale->set(want, &error);
    if (want && !ok) {
        m_grayscaleError = error;
    } else {
        m_grayscaleError.clear();
        if (!ok && !error.isEmpty()) qWarning("Lumen: %s", qPrintable(error));
    }
}

void AppController::applyState()
{
    const QDateTime now = nowUtc();
    if (m_pausedUntil && now >= *m_pausedUntil) m_pausedUntil.reset();
    if (m_overrideUntil && now >= *m_overrideUntil) m_overrideUntil.reset();
    const bool on = effectiveOn();

    if (m_hardwareSuppressed) {
        emit effectiveChanged(on);
        return;
    }

    QString displayError;
    if (m_display) {
        const TransferTable table = buildTransferTable(m_state);
        bool displayUnchanged = m_displayCacheValid
            && on == m_displayCacheOn
            && m_display->id() == m_displayCacheBackend
            && m_display->isAvailable();
        if (displayUnchanged && on) {
            displayUnchanged = m_displayCacheGrayscale == m_state.isGrayscale
                && m_displayCacheRevision == m_display->configurationRevision()
                && sameTable(m_displayCacheTable, table);
        }
        if (!displayUnchanged) {
            QString operationError;
            bool ok = true;
            if (on) {
                ok = m_display->apply(table, &operationError, m_state.isGrayscale);
                if (!ok && !m_fallbackTried) {
                    m_fallbackTried = true;
                    QString fallbackReason;
                    auto fallback = m_display->fallbackBackend(&fallbackReason);
                    if (fallback) {
                        // Release a shader the standalone grayscale controller may
                        // hold before the combined LUT shader takes over the slot.
                        if (m_grayscale && m_grayscale->isActive()) m_grayscale->set(false, nullptr);
                        m_display = std::move(fallback);
                        QString recoveryError;
                        if (!m_display->recoverOriginals(&recoveryError) && !recoveryError.isEmpty()) {
                            qWarning("Lumen: %s", qPrintable(recoveryError));
                        }
                        operationError.clear();
                        ok = m_display->apply(table, &operationError, m_state.isGrayscale);
                    } else if (!fallbackReason.isEmpty()) {
                        operationError += QStringLiteral(" (fallback unavailable: %1)").arg(fallbackReason);
                    }
                }
            } else {
                ok = m_display->restore(&operationError);
            }
            if (!ok) displayError = operationError;
            else if (!m_display->isAvailable()) displayError = m_display->description();
            if (!ok && displayError.isEmpty()) {
                displayError = QStringLiteral("the display filter could not be updated");
            }
            if (ok && m_display->isAvailable()) {
                m_displayCacheValid = true;
                m_displayCacheOn = on;
                m_displayCacheBackend = m_display->id();
                m_displayCacheRevision = m_display->configurationRevision();
                m_displayCacheGrayscale = m_state.isGrayscale;
                m_displayCacheTable = table;
            }
        }
    }

    if (m_keyboard) {
        const double target = (on && m_state.dimming < 0.98) ? (1.0 - m_state.dimming) : 0.0;
        if (!m_keyboardCacheValid || target != m_keyboardCacheTarget) {
            if (target > 0.0) m_keyboard->dim(target);
            else m_keyboard->restore();
            m_keyboardCacheValid = true;
            m_keyboardCacheTarget = target;
        }
    }

    updateGrayscale(on);

    if (displayError != m_displayError) m_displayError = displayError;
    refreshNotice();
    emit effectiveChanged(on);
}

void AppController::refreshNotice()
{
    QStringList lines;
    if (!m_displayError.isEmpty()) lines << m_displayError;
    if (!m_grayscaleError.isEmpty()) lines << QStringLiteral("E-Paper grayscale: %1").arg(m_grayscaleError);
    if (!m_hotkeyError.isEmpty()) lines << QStringLiteral("Global hotkey: %1").arg(m_hotkeyError);
    if (m_scheduleEnabled && m_scheduleMode == QLatin1String("sunset") && !m_locationError.isEmpty()) {
        lines << QStringLiteral("Location: %1").arg(m_locationError);
    }
    const QString notice = lines.join(QLatin1Char('\n'));
    if (notice == m_notice) return;
    m_notice = notice;
    emit noticeChanged(m_notice);
}

void AppController::tick()
{
    if (m_display) m_display->flushEvents();
    applyState();
    if (!effectiveOn() || m_breakIntervalMinutes <= 0) return;
    const QDateTime now = nowUtc();
    const QDateTime last = m_settings->value(QStringLiteral("lumen/lastBreak")).toDateTime();
    if (!last.isValid()) {
        m_settings->setValue(QStringLiteral("lumen/lastBreak"), now);
        m_saveTimer.start();
        return;
    }
    if (last.secsTo(now) >= static_cast<qint64>(m_breakIntervalMinutes) * 60) {
        if (m_notifier) m_notifier->sendBreakReminder();
        emit breakReminderSent();
        m_settings->setValue(QStringLiteral("lumen/lastBreak"), now);
        m_saveTimer.start();
    }
}

void AppController::setClockForTest(std::function<QDateTime()> clock)
{
    m_clock = std::move(clock);
}

void AppController::setHardwareSuppressed(bool suppressed)
{
    m_hardwareSuppressed = suppressed;
}

QString AppController::displayBackendName() const
{
    return m_display ? m_display->id() : QStringLiteral("none");
}

QString AppController::displayBackendDescription() const
{
    return m_display ? m_display->description() : QStringLiteral("not initialized");
}

bool AppController::hasDisplayBackend() const
{
    return m_display && m_display->isAvailable();
}

QString AppController::hotkeyStatus() const
{
    return m_hotkey ? m_hotkey->status() : QStringLiteral("not initialized");
}

} // namespace lumen
