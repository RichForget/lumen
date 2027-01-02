#include "selftest.h"

#include "app_controller.h"
#include "display_backend.h"
#include "display_hyprland.h"
#include "filter_core.h"
#include "global_hotkey.h"
#include "grayscale_controller.h"
#include "hyprland_shader.h"
#include "keyboard_dimmer.h"
#include "lumen_paths.h"
#include "original_store.h"
#include "popover.h"
#include "theme.h"

#include <QAccessible>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMetaObject>
#include <QPalette>
#include <QPushButton>
#include <QSettings>
#include <QTextStream>
#include <QTemporaryDir>
#include <QTime>
#include <QTimeEdit>
#include <QTimeZone>
#include <QUuid>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

namespace lumen {

namespace {

void writeTextFile(const QString &path, const QString &text)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    file.write(text.toUtf8());
}

QString readTextFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return QString();
    return QString::fromUtf8(file.readAll()).trimmed();
}

void setTestDirs(const QString &root, const QString &suffix)
{
    const QString base = QDir(root).filePath(suffix);
    const QString config = QDir(base).filePath(QStringLiteral("config"));
    const QString data = QDir(base).filePath(QStringLiteral("data"));
    const QString runtime = QDir(base).filePath(QStringLiteral("runtime"));
    ensureDirectory(config);
    ensureDirectory(data);
    ensureDirectory(runtime);
    qputenv("LUMEN_CONFIG_DIR", config.toUtf8());
    qputenv("LUMEN_DATA_DIR", data.toUtf8());
    qputenv("LUMEN_RUNTIME_DIR", runtime.toUtf8());
}

} // namespace

int runSelfTests()
{
    int failures = 0;
    QTextStream output(stdout);
    auto check = [&failures, &output](bool condition, const QString &name) {
        if (condition) {
            output << "PASS " << name << '\n';
        } else {
            ++failures;
            output << "FAIL " << name << '\n';
        }
        output.flush();
    };
    auto info = [&output](const QString &text) {
        output << "INFO " << text << '\n';
        output.flush();
    };

    QTemporaryDir temp(QDir::tempPath() + QStringLiteral("/lumen-selftest-XXXXXX"));
    if (!temp.isValid()) {
        QTextStream(stderr) << "SELFTEST FAILED: cannot create a temporary directory\n";
        return 1;
    }
    // Isolate settings and data from the user's real Lumen configuration.
    setTestDirs(temp.path(), QStringLiteral("core"));

    // MARK: Kelvin
    const KelvinFactors k6500 = kelvinFactors(6500);
    check(std::abs(k6500.r - 1.0) < 0.001 && std::abs(k6500.g - 0.9965101329635118) < 0.001
              && std::abs(k6500.b - 0.980556503404006) < 0.001,
          QStringLiteral("kelvin 6500 matches reference constants (r=%1 g=%2 b=%3)")
              .arg(k6500.r, 0, 'f', 6).arg(k6500.g, 0, 'f', 6).arg(k6500.b, 0, 'f', 6));
    bool allFinite = true;
    for (double k = 2700.0; k <= 6500.0; k += 100.0) {
        const KelvinFactors f = kelvinFactors(k);
        if (!(std::isfinite(f.r) && std::isfinite(f.g) && std::isfinite(f.b))
            || std::min({f.r, f.g, f.b}) < 0.0 || std::max({f.r, f.g, f.b}) > 1.0) {
            allFinite = false;
        }
    }
    check(allFinite, QStringLiteral("kelvin finite in 0...1 across 2700...6500K"));
    const KelvinFactors k3000 = kelvinFactors(3000);
    check(k3000.r == 1.0 && k3000.g > 0.5 && k3000.g < 0.8 && k3000.b > 0.3 && k3000.b < 0.55,
          QStringLiteral("kelvin 3000 warm ordering (r=%1 g=%2 b=%3)")
              .arg(k3000.r, 0, 'f', 4).arg(k3000.g, 0, 'f', 4).arg(k3000.b, 0, 'f', 4));

    // MARK: Presets
    const QVector<FilterPreset> &presets = builtInPresets();
    QVector<QPair<QString, TransferTable>> tables;
    for (const FilterPreset &preset : presets) tables.append({preset.id, buildTransferTable(preset.state)});
    check(presets.size() == 12, QStringLiteral("12 built-in presets (%1)").arg(presets.size()));

    bool tableOK = true;
    for (const auto &entry : tables) {
        for (const auto *channel : {&entry.second.red, &entry.second.green, &entry.second.blue}) {
            for (float value : *channel) {
                if (!std::isfinite(value) || value < 0.0f || value > 1.0f) tableOK = false;
            }
        }
    }
    check(tableOK, QStringLiteral("all preset tables finite in 0...1"));

    bool pairwiseDistinct = true;
    for (int i = 0; i < tables.size(); ++i) {
        for (int j = i + 1; j < tables.size(); ++j) {
            const double difference = tableMeanAbsDiff(tables.at(i).second, tables.at(j).second);
            if (difference < 0.005) {
                pairwiseDistinct = false;
                info(QStringLiteral("presets too similar: %1 vs %2 (%3)")
                         .arg(tables.at(i).first, tables.at(j).first).arg(difference));
            }
        }
    }
    check(pairwiseDistinct, QStringLiteral("preset tables pairwise distinct"));

    auto tableFor = [&tables](const QString &id) -> const TransferTable * {
        for (const auto &entry : tables) {
            if (entry.first == id) return &entry.second;
        }
        return nullptr;
    };
    auto approx = [](double value, double expected, double tolerance = 0.005) {
        return std::abs(value - expected) <= tolerance;
    };
    if (const TransferTable *t = tableFor(QStringLiteral("warmRose"))) {
        check(approx(t->red[255], 0.920) && approx(t->green[255], 0.480) && approx(t->blue[255], 0.400),
              QStringLiteral("Warm Rose white point = 0.920,0.480,0.400 (got %1,%2,%3)")
                  .arg(t->red[255], 0, 'f', 3).arg(t->green[255], 0, 'f', 3).arg(t->blue[255], 0, 'f', 3));
    }
    if (const TransferTable *t = tableFor(QStringLiteral("lowBlue"))) {
        check(approx(t->red[255], 0.970) && approx(t->green[255], 0.970) && approx(t->blue[255], 0.580),
              QStringLiteral("Low Blue white point = 0.970,0.970,0.580 (got %1,%2,%3)")
                  .arg(t->red[255], 0, 'f', 3).arg(t->green[255], 0, 'f', 3).arg(t->blue[255], 0, 'f', 3));
    }
    if (const TransferTable *t = tableFor(QStringLiteral("greenBand"))) {
        check(approx(t->red[255], 0.085) && approx(t->green[255], 0.723) && approx(t->blue[255], 0.077),
              QStringLiteral("Green Band white point = 0.085,0.723,0.077 (got %1,%2,%3)")
                  .arg(t->red[255], 0, 'f', 3).arg(t->green[255], 0, 'f', 3).arg(t->blue[255], 0, 'f', 3));
    }
    if (const TransferTable *t = tableFor(QStringLiteral("epaper"))) {
        check(approx(t->red[255], 0.871) && approx(t->green[255], 0.871) && approx(t->blue[255], 0.871),
              QStringLiteral("E-Paper white point neutral 0.871 (got %1,%2,%3)")
                  .arg(t->red[255], 0, 'f', 3).arg(t->green[255], 0, 'f', 3).arg(t->blue[255], 0, 'f', 3));
    }
    if (const TransferTable *t = tableFor(QStringLiteral("migrainePrecision"))) {
        check(approx(t->red[255], 0.524, 0.01) && approx(t->green[255], 0.537, 0.01) && approx(t->blue[255], 0.265, 0.01),
              QStringLiteral("Migraine Precision white point = 0.524,0.537,0.265 (got %1,%2,%3)")
                  .arg(t->red[255], 0, 'f', 3).arg(t->green[255], 0, 'f', 3).arg(t->blue[255], 0, 'f', 3));
    }
    const FilterPreset *epaperPreset = findPresetById(QStringLiteral("epaper"));
    check(epaperPreset && epaperPreset->state.isGrayscale, QStringLiteral("E-Paper sets isGrayscale"));

    // MARK: State model / formatting / JSON
    check(FilterState::format(QStringLiteral("intensity"), 0.705) == QLatin1String("71%")
              && FilterState::format(QStringLiteral("temperature"), 5500.0) == QLatin1String("5500K")
              && FilterState::format(QStringLiteral("contrast"), 0.05) == QLatin1String("+0.05")
              && FilterState::format(QStringLiteral("contrast"), -0.1) == QLatin1String("-0.10")
              && FilterState::format(QStringLiteral("blackPoint"), 0.03) == QLatin1String("3%")
              && FilterState::format(QStringLiteral("gamma"), 1.1) == QLatin1String("1.10"),
          QStringLiteral("FilterState.format matches the reference strings"));
    FilterState roundTrip;
    roundTrip.enabled = true;
    roundTrip.presetName = QStringLiteral("Sunset");
    roundTrip.redFactor = 0.71;
    roundTrip.greenFactor = 0.42;
    roundTrip.blueFactor = 0.07;
    roundTrip.intensity = 0.93;
    roundTrip.dimming = 0.14;
    roundTrip.blackPoint = 0.041;
    roundTrip.gamma = 1.12;
    roundTrip.contrast = -0.07;
    roundTrip.colorTemperature = 3100.0;
    roundTrip.redIntensity = 0.91;
    roundTrip.greenIntensity = 0.82;
    roundTrip.blueIntensity = 0.73;
    roundTrip.isGrayscale = true;
    const QJsonObject serialized = roundTrip.toJson();
    const auto parsed = FilterState::fromJson(serialized);
    check(parsed && *parsed == roundTrip, QStringLiteral("FilterState JSON round-trips every field"));
    const auto defaults = FilterState::fromJson(QJsonObject{});
    check(defaults && *defaults == FilterState(), QStringLiteral("FilterState JSON missing fields fall back to defaults"));
    const QVariantMap portalProperties = portalToggleShortcutProperties();
    check(portalProperties.value(QStringLiteral("preferred_trigger")).toString() == QLatin1String("CTRL+SHIFT+e")
              && !portalProperties.value(QStringLiteral("description")).toString().isEmpty(),
          QStringLiteral("GlobalShortcuts portal properties request the Control+Shift+E preferred trigger"));
    QJsonObject corrupt = serialized;
    corrupt.insert(QStringLiteral("intensity"), QStringLiteral("not-a-number"));
    corrupt.insert(QStringLiteral("enabled"), 7);
    const auto sanitized = FilterState::fromJson(corrupt);
    check(sanitized && sanitized->intensity == FilterState().intensity && sanitized->enabled == false,
          QStringLiteral("FilterState JSON ignores wrong-typed fields and keeps defaults"));

    // MARK: Ramp resampling
    const QVector<quint16> identity = identityRamp(5);
    check(identity.size() == 5 && identity[0] == 0 && identity[1] == 16384 && identity[2] == 32768
              && identity[3] == 49151 && identity[4] == 65535,
          QStringLiteral("identityRamp(5) spans 0...65535 linearly"));
    std::array<float, 256> constant{};
    constant.fill(0.5f);
    const QVector<quint16> constantRamp = sampleRamp(constant, 1024);
    check(constantRamp.size() == 1024
              && std::all_of(constantRamp.cbegin(), constantRamp.cend(), [](quint16 v) { return v == 32768; }),
          QStringLiteral("sampleRamp resamples to 1024 hardware entries"));
    TransferTable table = buildTransferTable(FilterState());
    const QVector<quint16> bigRamp = sampleRamp(table.blue, 1024);
    check(bigRamp.size() == 1024 && bigRamp.first() == sampleRamp(table.blue, 256).first()
              && bigRamp.last() == sampleRamp(table.blue, 256).last(),
          QStringLiteral("sampleRamp preserves endpoints at non-256 sizes"));

    // MARK: Solar times (approximate NOAA calculation, Greenwich)
    const SolarTimes solstice = solarTimes(51.4769, 0.0, QDate(2027, 6, 21), QTimeZone::utc());
    check(solstice.sunrise && solstice.sunset && solstice.sunrise->time().hour() <= 7
              && solstice.sunset->time().hour() >= 18 && *solstice.sunrise < *solstice.sunset,
          QStringLiteral("solarTimes returns a plausible Greenwich solstice (%1 / %2)")
              .arg(solstice.sunrise ? solstice.sunrise->toString(Qt::ISODate) : QStringLiteral("none"),
                   solstice.sunset ? solstice.sunset->toString(Qt::ISODate) : QStringLiteral("none")));
    const SolarTimes polar = solarTimes(78.0, 15.0, QDate(2027, 6, 21), QTimeZone::utc());
    check(!polar.sunset && !polar.sunrise, QStringLiteral("solarTimes returns no sunset/sunrise during polar day"));
    const QDate summerDate(2027, 6, 20);
    const SolarTimes newYork = solarTimes(40.7128, -74.0060, summerDate, QTimeZone(-4 * 3600));
    check(newYork.sunrise && newYork.sunset && newYork.sunrise->date() == summerDate
              && newYork.sunset->date() == summerDate && newYork.sunrise->time().hour() <= 7
              && newYork.sunset->time().hour() >= 18 && *newYork.sunrise < *newYork.sunset
              && newYork.sunset->toUTC().date() == summerDate.addDays(1),
          QStringLiteral("solarTimes keeps New York summer events on the local date (%1 / %2)")
              .arg(newYork.sunrise ? newYork.sunrise->toString(Qt::ISODate) : QStringLiteral("none"),
                   newYork.sunset ? newYork.sunset->toString(Qt::ISODate) : QStringLiteral("none")));
    const SolarTimes tokyo = solarTimes(35.6762, 139.6503, summerDate, QTimeZone(9 * 3600));
    check(tokyo.sunrise && tokyo.sunset && tokyo.sunrise->date() == summerDate
              && tokyo.sunset->date() == summerDate && tokyo.sunrise->time().hour() <= 6
              && tokyo.sunset->time().hour() >= 18 && *tokyo.sunrise < *tokyo.sunset
              && tokyo.sunrise->toUTC().date() == summerDate.addDays(-1),
          QStringLiteral("solarTimes keeps Tokyo sunrise across UTC midnight on the local date (%1 / %2)")
              .arg(tokyo.sunrise ? tokyo.sunrise->toString(Qt::ISODate) : QStringLiteral("none"),
                   tokyo.sunset ? tokyo.sunset->toString(Qt::ISODate) : QStringLiteral("none")));

    // MARK: OriginalStore validation
    {
        const QString storePath = QDir(temp.path()).filePath(QStringLiteral("original_store.json"));
        OriginalStore store(storePath);
        Lut lut;
        lut.size = 4;
        lut.red = {0, 1000, 60000, 65535};
        lut.green = {0, 2000, 50000, 65535};
        lut.blue = {0, 3000, 40000, 65535};
        QMap<QString, Lut> saved;
        saved.insert(QStringLiteral("eDP-1"), lut);
        check(store.save(saved), QStringLiteral("OriginalStore saves valid tables"));
        const QMap<QString, Lut> loaded = store.load();
        check(loaded.value(QStringLiteral("eDP-1")).red == lut.red
                  && loaded.value(QStringLiteral("eDP-1")).green == lut.green
                  && loaded.value(QStringLiteral("eDP-1")).blue == lut.blue,
              QStringLiteral("OriginalStore loads saved tables exactly"));

        // Mix one valid table with several corrupt ones.
        QJsonObject outputs;
        outputs.insert(QStringLiteral("valid"), QJsonObject{
                                                   {QStringLiteral("red"), QJsonArray{0, 65535}},
                                                   {QStringLiteral("green"), QJsonArray{10, 20}},
                                                   {QStringLiteral("blue"), QJsonArray{30, 40}},
                                               });
        outputs.insert(QStringLiteral("short-green"), QJsonObject{
                                                         {QStringLiteral("red"), QJsonArray{0, 1}},
                                                         {QStringLiteral("green"), QJsonArray{0}},
                                                         {QStringLiteral("blue"), QJsonArray{0, 1}},
                                                     });
        outputs.insert(QStringLiteral("out-of-range"), QJsonObject{
                                                          {QStringLiteral("red"), QJsonArray{0, 70000}},
                                                          {QStringLiteral("green"), QJsonArray{0, 1}},
                                                          {QStringLiteral("blue"), QJsonArray{0, 1}},
                                                      });
        outputs.insert(QStringLiteral("fractional"), QJsonObject{
                                                        {QStringLiteral("red"), QJsonArray{0, 1.5}},
                                                        {QStringLiteral("green"), QJsonArray{0, 1}},
                                                        {QStringLiteral("blue"), QJsonArray{0, 1}},
                                                    });
        outputs.insert(QStringLiteral("empty"), QJsonObject{
                                                   {QStringLiteral("red"), QJsonArray{}},
                                                   {QStringLiteral("green"), QJsonArray{}},
                                                   {QStringLiteral("blue"), QJsonArray{}},
                                               });
        writeTextFile(storePath, QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("outputs"), outputs}}).toJson()));
        const QMap<QString, Lut> validated = store.load();
        check(validated.size() == 1 && validated.contains(QStringLiteral("valid")),
              QStringLiteral("OriginalStore rejects corrupt tables while keeping valid ones (%1 kept)").arg(validated.size()));
        writeTextFile(storePath, QStringLiteral("{not json"));
        check(store.load().isEmpty(), QStringLiteral("OriginalStore rejects malformed JSON"));
        writeTextFile(storePath, QStringLiteral("{\"outputs\":{\"empty\":{\"red\":[],\"green\":[],\"blue\":[]}}}"));
        check(store.load().isEmpty(), QStringLiteral("OriginalStore rejects empty-sized tables"));
    }

    // MARK: KeyboardDimmer against a fake sysfs tree
    {
        const QString fakeRoot = QDir(temp.path()).filePath(QStringLiteral("fake-leds"));
        const QString ledDir = QDir(fakeRoot).filePath(QStringLiteral("input0::kbd_backlight"));
        ensureDirectory(ledDir);
        writeTextFile(QDir(ledDir).filePath(QStringLiteral("max_brightness")), QStringLiteral("3\n"));
        writeTextFile(QDir(ledDir).filePath(QStringLiteral("brightness")), QStringLiteral("2\n"));
        const QString storePath = QDir(temp.path()).filePath(QStringLiteral("original_keyboard.json"));

        {
            KeyboardDimmer dimmer(fakeRoot, storePath);
            dimmer.dim(0.34);
            check(readTextFile(QDir(ledDir).filePath(QStringLiteral("brightness"))) == QLatin1String("1"),
                  QStringLiteral("KeyboardDimmer sets the nearest sysfs level (34% -> 1/3)"));
            check(QFile::exists(storePath), QStringLiteral("KeyboardDimmer writes a crash-recovery backup"));
        }
        // Simulated crash: a fresh instance recovers the original level.
        {
            KeyboardDimmer recovered(fakeRoot, storePath);
            recovered.recoverOriginals();
            check(readTextFile(QDir(ledDir).filePath(QStringLiteral("brightness"))) == QLatin1String("2"),
                  QStringLiteral("KeyboardDimmer recovers brightness after a crash"));
            check(!QFile::exists(storePath), QStringLiteral("KeyboardDimmer removes the backup after recovery"));
            recovered.dim(0.0);
            recovered.restore();
            check(readTextFile(QDir(ledDir).filePath(QStringLiteral("brightness"))) == QLatin1String("2"),
                  QStringLiteral("KeyboardDimmer restore returns to the original level"));
            check(!QFile::exists(storePath), QStringLiteral("KeyboardDimmer removes the backup after restore"));
            KeyboardDimmer missing(QDir(temp.path()).filePath(QStringLiteral("no-such-leds")), storePath);
            check(!missing.dim(0.5) && missing.restore(),
                  QStringLiteral("KeyboardDimmer is a no-op without a keyboard backlight"));
        }
    }

    // MARK: Grayscale has no state to recover when idle
    {
        const QString grayscaleDir = QDir(temp.path()).filePath(QStringLiteral("grayscale"));
        ensureDirectory(grayscaleDir);
        GrayscaleController grayscale(grayscaleDir);
        check(grayscale.recoverOriginal() && !grayscale.isActive(),
              QStringLiteral("GrayscaleController recovery is a no-op without a saved shader state"));
    }

    // MARK: AppController scheduling, persistence, breaks
    {
        setTestDirs(temp.path(), QStringLiteral("controller"));
        QDateTime now(QDate(2027, 1, 15), QTime(20, 0), QTimeZone::systemTimeZone());
        {
            AppController controller(true);
            controller.setClockForTest([&now] { return now; });
            check(!controller.scheduleEnabled() && controller.scheduleMode() == QLatin1String("custom"),
                  QStringLiteral("AppController starts with reference schedule defaults"));

            controller.setScheduleMode(QStringLiteral("custom"));
            controller.setScheduleStartMinutes(19 * 60);
            controller.setScheduleEndMinutes(7 * 60);
            controller.setScheduleEnabled(true);
            controller.applyPreset(QStringLiteral("Evening"));
            check(controller.effectiveOn(), QStringLiteral("overnight schedule is on at 20:00"));
            now = QDateTime(QDate(2027, 1, 15), QTime(6, 59), QTimeZone::systemTimeZone());
            check(controller.effectiveOn(), QStringLiteral("overnight schedule is still on at 06:59"));
            now = QDateTime(QDate(2027, 1, 15), QTime(7, 0), QTimeZone::systemTimeZone());
            check(!controller.effectiveOn(), QStringLiteral("overnight schedule ends at 07:00"));
            now = QDateTime(QDate(2027, 1, 15), QTime(18, 59), QTimeZone::systemTimeZone());
            check(!controller.effectiveOn(), QStringLiteral("overnight schedule is off at 18:59"));
            now = QDateTime(QDate(2027, 1, 15), QTime(19, 0), QTimeZone::systemTimeZone());
            check(controller.effectiveOn(), QStringLiteral("overnight schedule starts at 19:00"));

            // Toggling during a schedule overrides it until the next boundary.
            now = QDateTime(QDate(2027, 1, 15), QTime(20, 0), QTimeZone::systemTimeZone());
            controller.applyPreset(QStringLiteral("Evening"));
            controller.toggleFilter();
            check(!controller.state().enabled && !controller.effectiveOn(),
                  QStringLiteral("toggling during an active schedule turns the filter off"));
            now = QDateTime(QDate(2027, 1, 16), QTime(6, 59), QTimeZone::systemTimeZone());
            check(!controller.effectiveOn(), QStringLiteral("schedule override holds until the next boundary"));
            now = QDateTime(QDate(2027, 1, 16), QTime(19, 5), QTimeZone::systemTimeZone());
            check(controller.effectiveOn() && !controller.state().enabled,
                  QStringLiteral("schedule takes over again after the override expires"));
            // One click must turn off what the user sees even though the
            // schedule, not state.enabled, is currently holding the filter on.
            controller.toggleFilter();
            check(!controller.effectiveOn() && !controller.state().enabled,
                  QStringLiteral("one toggle turns off a schedule-driven filter whose saved state was off"));
            controller.toggleFilter();
            check(controller.effectiveOn(), QStringLiteral("a second toggle turns the override back on"));
 
            // Pause temporarily turns the filter off without rewriting state.
            now = QDateTime(QDate(2027, 1, 16), QTime(20, 0), QTimeZone::systemTimeZone());
            controller.applyPreset(QStringLiteral("Evening"));
            controller.pause(15);
            check(!controller.effectiveOn() && controller.state().enabled,
                  QStringLiteral("pause suppresses output without changing saved enabled state"));
            now = now.addSecs(15 * 60);
            check(controller.effectiveOn(), QStringLiteral("filter resumes when the pause timer expires"));

            // Break reminders: initialize, then fire once per interval.
            controller.setScheduleEnabled(false);
            controller.setState(FilterState{true, QStringLiteral("Eye Comfort"), 1.0, 0.98, 0.65, 0.7, 0.0, 0.0, 1.0, 0.02, 5500.0, 1.0, 1.0, 1.0, false});
            controller.setBreakIntervalMinutes(20);
            int reminders = 0;
            QObject::connect(&controller, &AppController::breakReminderSent, [&reminders] { ++reminders; });
            now = QDateTime(QDate(2027, 1, 16), QTime(21, 0), QTimeZone::systemTimeZone());
            controller.tick();
            check(reminders == 0, QStringLiteral("break reminder waits one full interval before the first notification"));
            now = now.addSecs(20 * 60);
            controller.tick();
            check(reminders == 1, QStringLiteral("break reminder fires after 20 minutes"));
            now = now.addSecs(60);
            controller.tick();
            check(reminders == 1, QStringLiteral("break reminder does not fire again early"));
            now = now.addSecs(19 * 60);
            controller.tick();
            check(reminders == 2, QStringLiteral("break reminder fires again after the next interval"));
            controller.setBreakIntervalMinutes(0);
        }
        {
            AppController reloaded(true);
            check(reloaded.scheduleEnabled() == false && reloaded.scheduleMode() == QLatin1String("custom")
                      && reloaded.scheduleStartMinutes() == 19 * 60 && reloaded.scheduleEndMinutes() == 7 * 60
                      && reloaded.breakIntervalMinutes() == 0,
                  QStringLiteral("schedule and break settings persist across controllers"));
            check(reloaded.state().enabled && reloaded.state().presetName == QLatin1String("Eye Comfort"),
                  QStringLiteral("filter state persists across controllers (preset=%1)").arg(reloaded.state().presetName));
            const QJsonDocument persisted = QJsonDocument::fromJson(
                QSettings(configFilePath(), QSettings::IniFormat).value(QStringLiteral("lumen/filter")).toString().toUtf8());
            check(persisted.isObject() && persisted.object().value(QStringLiteral("presetName")).toString() == QLatin1String("Eye Comfort"),
                  QStringLiteral("settings file stores readable JSON"));
        }
    }

    // MARK: Sunset schedule in a western timezone, preset override, and next boundary
    {
        setTestDirs(temp.path(), QStringLiteral("controller-sunset"));
        const QTimeZone nyZone(-4 * 3600);
        const QDate summerDate(2027, 6, 20);
        QDateTime now(summerDate, QTime(12, 0), nyZone);
        AppController controller(true);
        controller.setClockForTest([&now] { return now; });
        controller.setScheduleMode(QStringLiteral("sunset"));
        controller.setScheduleStartMinutes(19 * 60);
        controller.setScheduleEndMinutes(7 * 60);
        controller.setScheduleEnabled(true);
        QMetaObject::invokeMethod(&controller, "onLocationChanged", Qt::DirectConnection,
                                  Q_ARG(double, 40.7128), Q_ARG(double, -74.0060));

        check(!controller.effectiveOn(),
              QStringLiteral("sunset schedule is off at New York local noon"));
        now = QDateTime(summerDate, QTime(23, 0), nyZone);
        check(controller.effectiveOn(),
              QStringLiteral("sunset schedule is on after New York local sunset"));
        now = QDateTime(summerDate.addDays(1), QTime(3, 0), nyZone);
        check(controller.effectiveOn(),
              QStringLiteral("sunset schedule is still on before the next local sunrise"));

        // Clicking a preset while the schedule is off must turn the filter on
        // immediately, and its override must expire at the next solar boundary
        // (the hidden custom 19:00 boundary must not cut it short).
        now = QDateTime(summerDate, QTime(12, 0), nyZone);
        controller.applyPreset(QStringLiteral("Evening"));
        check(controller.effectiveOn(),
              QStringLiteral("clicking a preset during scheduled-off hours turns the filter on immediately"));
        now = QDateTime(summerDate, QTime(20, 0), nyZone);
        check(controller.effectiveOn(),
              QStringLiteral("sunset-schedule preset override lasts until the solar boundary, not hidden custom times"));
    }

    // MARK: Omarchy theme (palette, shell surface tokens, live reload, rounding)
    {
        auto waitFor = [](const std::function<bool()> &predicate, int timeoutMs = 1500) {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < timeoutMs) {
                if (predicate()) return true;
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            }
            return predicate();
        };
        auto makeExecutable = [](const QString &path) {
            QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                                            | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                            | QFileDevice::ReadOther | QFileDevice::ExeOther);
        };

        Theme fallback(QDir(temp.path()).filePath(QStringLiteral("missing-omarchy")));
        check(fallback.accent() == QColor("#FFD60A") && fallback.background() == QColor("#0e0e10")
                  && fallback.foreground() == QColor("#e6e6e9") && !fallback.light(),
              QStringLiteral("Theme falls back to Omarchy's dark palette without Omarchy"));
        check(fallback.radius() == 0 && fallback.baseFontSize() == 12
                  && std::abs(fallback.spacingScale() - 1.0) < 1e-9,
              QStringLiteral("Theme defaults to sharp corners, 12 px text, and 1.0 spacing"));
        check(fallback.menuBackground() == fallback.background() && fallback.menuBorder() == fallback.selection(),
              QStringLiteral("Theme fallback menu uses background and selection colors"));

        const QString themeDir = QDir(temp.path()).filePath(QStringLiteral("omarchy-theme"));
        ensureDirectory(QDir(themeDir).filePath(QStringLiteral("theme")));
        const QString colorsPath = QDir(themeDir).filePath(QStringLiteral("theme/colors.toml"));
        const QString shellPath = QDir(themeDir).filePath(QStringLiteral("theme/shell.toml"));
        writeTextFile(colorsPath, QStringLiteral(
            "mode = \"dark\"\n"
            "accent = '#ff8800'\n"
            "background = \"#101418\" # trailing comment\n"
            "foreground = \"#f0f0f0\"\n"
            "selection = \"#303840\"\n"
            "muted = \"#808890\"\n"));
        writeTextFile(shellPath, QStringLiteral(
            "[hyprland]\n"
            "active-border = \"#334455\"\n"
            "active-border-foreground = \"#ddeeff\"\n"
            "[menu]\n"
            "background = \"#0b0e12\" # menu surface\n"
            "background-alpha = 1.0\n"
            "text = \"#ffffff\"\n"
            "border = \"hyprland.active-border\"\n"
            "border-alpha = 1.0\n"
            "selected-background = \"#ffffff\"\n"
            "selected-background-alpha = 0.08\n"
            "selected-text = \"accent\"\n"
            "selected-border = \"hyprland.active-border-foreground\"\n"
            "selected-border-alpha = 0.25\n"
            "[controls]\n"
            "normal-color = \"#ffffff\"\n"
            "normal-fill-alpha = 0.05\n"
            "normal-border = \"#ffffff\"\n"
            "normal-border-width = 1\n"
            "normal-border-alpha = 0.3\n"
            "hover-cursor-fill-alpha = 0.09\n"
            "hover-cursor-border-width = 1\n"
            "hover-cursor-border-alpha = 0.2\n"
            "focus-fill-alpha = 0.09\n"
            "selected-fill-alpha = 0.2\n"
            "selected-border-width = 0\n"
            "pressed-fill-alpha = 0.24\n"
            "[font]\n"
            "base-size = 14\n"
            "[spacing]\n"
            "scale = 1.0\n"
            "scale-with-font = false\n"));

        Theme theme(themeDir);
        check(theme.accent() == QColor("#ff8800") && theme.background() == QColor("#101418")
                  && theme.foreground() == QColor("#f0f0f0") && theme.accentForeground() == QColor(Qt::black)
                  && !theme.light(),
              QStringLiteral("Theme reads colors.toml (quoted, bare, comments, dark mode)"));
        check(theme.menuBackground() == QColor("#0b0e12") && theme.menuText() == QColor("#ffffff")
                  && theme.menuBorder() == QColor("#334455") && theme.menuSelectedText() == QColor("#ff8800"),
              QStringLiteral("Theme resolves menu surface tokens and hyprland references"));
        check(theme.menuSelectedBackground().alpha() >= 18 && theme.menuSelectedBackground().alpha() <= 23
                  && theme.menuSelectedBorder().alpha() >= 60 && theme.menuSelectedBorder().alpha() <= 68,
              QStringLiteral("Theme applies menu alpha companions"));
        check(theme.controlFill(QStringLiteral("normal")).alpha() >= 11
                  && theme.controlFill(QStringLiteral("normal")).alpha() <= 15
                  && theme.controlFill(QStringLiteral("pressed")).alpha() >= 58
                  && theme.controlFill(QStringLiteral("pressed")).alpha() <= 64
                  && theme.controlBorderWidth(QStringLiteral("normal")) == 1
                  && theme.controlBorderWidth(QStringLiteral("selected")) == 0,
              QStringLiteral("Theme resolves control fill/border alphas and widths"));
        check(theme.baseFontSize() == 14 && std::abs(theme.spacingScale() - 1.0) < 1e-9,
              QStringLiteral("Theme reads font base-size and spacing scale-with-font=false"));
        const QPalette themePalette = theme.palette();
        check(themePalette.color(QPalette::Window) == QColor("#0b0e12")
                  && themePalette.color(QPalette::Highlight) == QColor("#ff8800")
                  && themePalette.color(QPalette::HighlightedText) == QColor(Qt::black),
              QStringLiteral("Theme.palette carries Omarchy menu and accent colors"));
        const QString sheet = theme.styleSheet();
        check(sheet.contains("#0b0e12") && sheet.contains("#334455") && sheet.contains("#ff8800")
                  && sheet.contains(QStringLiteral("border-radius: 0px")) && !sheet.contains(QStringLiteral("${")),
              QStringLiteral("Theme.styleSheet substitutes every Omarchy token"));

        // Rewrite both files: the watcher re-arms, reloads, and updates every token.
        writeTextFile(colorsPath, QStringLiteral(
            "mode = \"light\"\n"
            "accent = \"#112233\"\n"
            "background = \"#fafafa\"\n"
            "foreground = \"#202020\"\n"
            "selection = \"#cccccc\"\n"
            "muted = \"#666666\"\n"));
        writeTextFile(shellPath, QStringLiteral(
            "[menu]\n"
            "background = \"#202020\"\n"
            "text = \"#fafafa\"\n"
            "[font]\n"
            "base-size = 16\n"
            "[spacing]\n"
            "scale = 1.0\n"
            "scale-with-font = true\n"));
        check(waitFor([&] {
                  return theme.light() && theme.accent() == QColor("#112233")
                      && theme.menuBackground() == QColor("#202020") && theme.baseFontSize() == 16;
              }),
              QStringLiteral("Theme watches colors.toml/shell.toml and reloads live"));
        check(std::abs(theme.spacingScale() - (16.0 / 12.0)) < 1e-9,
              QStringLiteral("Theme scales spacing with font when scale-with-font=true"));

        // Hyprland rounding: initial query, then re-query on configreloaded.
        const QString roundDir = QDir(temp.path()).filePath(QStringLiteral("rounding"));
        ensureDirectory(roundDir);
        const QString script = QDir(roundDir).filePath(QStringLiteral("hyprctl"));
        writeTextFile(script, QStringLiteral("#!/bin/sh\nprintf '{\"int\": 8}\\n'\n"));
        makeExecutable(script);
        Theme rounded(QDir(roundDir).filePath(QStringLiteral("missing-theme")), nullptr, script);
        check(waitFor([&] { return rounded.radius() == 8; }),
              QStringLiteral("Theme asks hyprctl for Hyprland window rounding (8)"));

        const QString eventsPath = QDir(roundDir).filePath(QStringLiteral("hypr-events.sock"));
        QLocalServer::removeServer(eventsPath);
        QLocalServer eventsServer;
        const bool listening = eventsServer.listen(eventsPath);
        const QString eventScript = QDir(roundDir).filePath(QStringLiteral("hyprctl-events"));
        writeTextFile(eventScript, QStringLiteral("#!/bin/sh\nprintf '{\"int\": 5}\\n'\n"));
        makeExecutable(eventScript);
        Theme eventTheme(QDir(roundDir).filePath(QStringLiteral("missing-theme")), nullptr, eventScript, eventsPath);
        check(listening && waitFor([&] { return eventTheme.radius() == 5; }),
              QStringLiteral("Theme reads initial Hyprland rounding through its event socket"));
        QLocalSocket *peer = nullptr;
        check(waitFor([&] {
                  if (!peer && eventsServer.hasPendingConnections()) peer = eventsServer.nextPendingConnection();
                  return peer != nullptr;
              }),
              QStringLiteral("Theme connects to Hyprland's event socket"));
        if (peer) {
            writeTextFile(eventScript, QStringLiteral("#!/bin/sh\nprintf '{\"int\": 3}\\n'\n"));
            peer->write("configreloaded>>\n");
            peer->flush();
            check(waitFor([&] { return eventTheme.radius() == 3; }),
                  QStringLiteral("Theme re-asks hyprctl rounding on configreloaded"));
            peer->disconnectFromServer();
        }
    }

    // MARK: Hyprland screen_shader helper and fallback backend (fake hyprctl)
    {
        const QString hyprDir = QDir(temp.path()).filePath(QStringLiteral("hyprland-shader"));
        ensureDirectory(QDir(hyprDir).filePath(QStringLiteral("bin")));
        const QString script = QDir(hyprDir).filePath(QStringLiteral("bin/hyprctl"));
        writeTextFile(script, QStringLiteral(R"SH(#!/bin/sh
STATE="${FAKE_HYPR_STATE:?}"
MODE="${FAKE_HYPR_MODE:-eval}"
if [ -n "${FAKE_HYPR_LOG:-}" ]; then
  printf '%s\n' "$*" >> "$FAKE_HYPR_LOG"
fi
case "$1" in
  -j)
    if [ "$3" != "decoration:screen_shader" ]; then
      echo "{}"
      exit 0
    fi
    val=""
    [ -f "$STATE" ] && val=$(cat "$STATE")
    if [ -n "$val" ]; then
      printf '{"option":"decoration:screen_shader","str":"%s","set":true}\n' "$val"
    else
      printf '{"option":"decoration:screen_shader","str":"[[EMPTY]]","set":false}\n'
    fi
    ;;
  eval)
    if [ "$MODE" != "eval" ]; then
      echo "unknown request"
      exit 0
    fi
    ok=0
    val=""
    case "$2" in
      *'screen_shader = "" '*) ok=1 ;;
      *)
        val=$(printf '%s' "$2" | sed -n 's/^.*screen_shader = "\([^"]*\)" } })$/\1/p')
        [ -n "$val" ] && ok=1
        ;;
    esac
    if [ "$ok" != 1 ]; then
      echo "error: bad lua"
      exit 7
    fi
    printf '%s' "$val" > "$STATE"
    echo "ok"
    ;;
  keyword)
    if [ "$MODE" = "keyword" ] && [ "$2" = "decoration:screen_shader" ]; then
      val="$3"
      if [ "$val" = "[[EMPTY]]" ]; then val=""; fi
      case "$val" in
        \"*\") val="${val#\"}"; val="${val%\"}" ;;
      esac
      printf '%s' "$val" > "$STATE"
      echo "ok"
    else
      echo "unknown request"
    fi
    ;;
  *)
    echo "unknown request"
    ;;
esac
)SH"));
        QFile::setPermissions(script, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                                          | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                          | QFileDevice::ReadOther | QFileDevice::ExeOther);
        const QString fakeState = QDir(hyprDir).filePath(QStringLiteral("shader-state"));
        const QByteArray oldPath = qgetenv("PATH");
        const QByteArray oldState = qgetenv("FAKE_HYPR_STATE");
        const bool hadState = qEnvironmentVariableIsSet("FAKE_HYPR_STATE");
        const QByteArray oldMode = qgetenv("FAKE_HYPR_MODE");
        const bool hadSignature = qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE");
        const QByteArray oldSignature = qgetenv("HYPRLAND_INSTANCE_SIGNATURE");
        const QByteArray oldWayland = qgetenv("WAYLAND_DISPLAY");
        const bool hadWayland = qEnvironmentVariableIsSet("WAYLAND_DISPLAY");
        const QByteArray oldSessionType = qgetenv("XDG_SESSION_TYPE");
        const bool hadSessionType = qEnvironmentVariableIsSet("XDG_SESSION_TYPE");
        const QByteArray oldDisplay = qgetenv("DISPLAY");
        const bool hadDisplay = qEnvironmentVariableIsSet("DISPLAY");
        const QByteArray oldLog = qgetenv("FAKE_HYPR_LOG");
        const bool hadLog = qEnvironmentVariableIsSet("FAKE_HYPR_LOG");
        qputenv("PATH", QDir(hyprDir).filePath(QStringLiteral("bin")).toUtf8() + ":" + oldPath);
        qputenv("HYPRLAND_INSTANCE_SIGNATURE", QByteArray("lumen-selftest"));
        qputenv("FAKE_HYPR_STATE", fakeState.toUtf8());
        qputenv("FAKE_HYPR_MODE", QByteArray("eval"));

        {
            check(hyprland::sessionAvailable(), QStringLiteral("Hyprland helper detects HYPRLAND_INSTANCE_SIGNATURE + hyprctl"));
            bool wasSet = false;
            QString current;
            check(hyprland::currentShader(wasSet, current) && !wasSet && current.isEmpty(),
                  QStringLiteral("Hyprland getoption reads an unset screen_shader"));
            const QString luaPath = QStringLiteral("/tmp/lumen shader/test.glsl");
            check(hyprland::setShader(luaPath) && hyprland::currentShader(wasSet, current) && wasSet && current == luaPath,
                  QStringLiteral("Hyprland 0.57 Lua eval sets decoration:screen_shader"));
            check(hyprland::setShader(QString()) && hyprland::currentShader(wasSet, current) && !wasSet,
                  QStringLiteral("Hyprland Lua eval clears decoration:screen_shader"));

            qputenv("FAKE_HYPR_MODE", QByteArray("keyword"));
            const QString keywordPath = QStringLiteral("/tmp/lumen keyword/shader.glsl");
            check(hyprland::setShader(keywordPath) && hyprland::currentShader(wasSet, current) && wasSet
                      && current == keywordPath,
                  QStringLiteral("Hyprland legacy keyword fallback sets decoration:screen_shader"));
            check(hyprland::setShader(QString()) && hyprland::currentShader(wasSet, current) && !wasSet,
                  QStringLiteral("Hyprland legacy keyword fallback clears decoration:screen_shader"));

            qputenv("FAKE_HYPR_MODE", QByteArray("broken"));
            QString brokenError;
            check(!hyprland::setShader(QStringLiteral("/tmp/nope.glsl"), &brokenError) && !brokenError.isEmpty(),
                  QStringLiteral("Hyprland helper reports when eval and keyword both fail (%1)").arg(brokenError));

            qputenv("FAKE_HYPR_MODE", QByteArray("eval"));
            writeTextFile(fakeState, QString());

            const QString dataDir = QDir(hyprDir).filePath(QStringLiteral("data"));
            const QString savedState = QDir(dataDir).filePath(QStringLiteral("original_hypr_shader.json"));
            const QString shaderDir = QDir(dataDir).filePath(QStringLiteral("shaders"));
            HyprlandShaderBackend backend(dataDir);
            check(backend.id() == QLatin1String("hyprland-shader") && backend.isAvailable()
                      && backend.handlesGrayscale(),
                  QStringLiteral("HyprlandShaderBackend is available with fake hyprctl and handles grayscale"));

            // Preserve a pre-existing user shader across apply/restore.
            writeTextFile(fakeState, QStringLiteral("/tmp/user-screen.glsl"));
            const FilterPreset *notch = findPresetByName(QStringLiteral("Notch 480"));
            const TransferTable table = buildTransferTable(notch ? notch->state : FilterState());
            QString applyError;
            check(backend.apply(table, &applyError, false),
                  QStringLiteral("HyprlandShaderBackend applies the color transfer table (%1)").arg(applyError));
            check(QFileInfo::exists(savedState)
                      && QDir(shaderDir).entryList(QDir::Files).size() == 1
                      && hyprland::currentShader(wasSet, current) && wasSet
                      && current.startsWith(QDir(shaderDir).absolutePath() + QLatin1Char('/')),
                  QStringLiteral("HyprlandShaderBackend writes one shader and activates it"));
            QString shaderSource;
            const QStringList colorFiles = QDir(shaderDir).entryList(QStringList{QStringLiteral("lumen-filter-*.glsl")}, QDir::Files);
            if (!colorFiles.isEmpty()) shaderSource = readTextFile(QDir(shaderDir).filePath(colorFiles.constFirst()));
            check(shaderSource.contains(QStringLiteral("const float lutR[256] = float[256]("))
                      && shaderSource.contains(QStringLiteral("const float lutG[256]"))
                      && shaderSource.contains(QStringLiteral("const float lutB[256]"))
                      && shaderSource.contains(QStringLiteral("vec3(lutR[ir], lutG[ig], lutB[ib])"))
                      && !shaderSource.contains(QStringLiteral("0.2126")),
                  QStringLiteral("color-only shader embeds all three LUTs without grayscale"));

            check(backend.apply(table, &applyError, true),
                  QStringLiteral("HyprlandShaderBackend applies combined color+grayscale shader (%1)").arg(applyError));
            const QStringList grayFiles = QDir(shaderDir).entryList(QStringList{QStringLiteral("lumen-filter-*.glsl")}, QDir::Files);
            QString graySource;
            if (!grayFiles.isEmpty()) graySource = readTextFile(QDir(shaderDir).filePath(grayFiles.constFirst()));
            check(grayFiles.size() == 1 && graySource.contains(QStringLiteral("0.2126, 0.7152, 0.0722")),
                  QStringLiteral("E-Paper shader combines transfer table with luminance grayscale"));

            check(backend.restore(&applyError), QStringLiteral("HyprlandShaderBackend restores (%1)").arg(applyError));
            bool restoredSet = false;
            QString restoredValue;
            check(hyprland::currentShader(restoredSet, restoredValue) && restoredSet
                      && restoredValue == QLatin1String("/tmp/user-screen.glsl")
                      && !QFileInfo::exists(savedState) && QDir(shaderDir).entryList(QDir::Files).isEmpty(),
                  QStringLiteral("restore puts back the previous screen shader and removes Lumen files"));

            // A user switching shaders while Lumen is active must not be overwritten on restore.
            writeTextFile(fakeState, QStringLiteral("/tmp/user-original.glsl"));
            check(backend.apply(table, &applyError, false),
                  QStringLiteral("HyprlandShaderBackend re-applies before the user-shader restore check (%1)").arg(applyError));
            writeTextFile(fakeState, QStringLiteral("/tmp/user-switched.glsl"));
            check(backend.restore(&applyError) && hyprland::currentShader(wasSet, current) && wasSet
                      && current == QLatin1String("/tmp/user-switched.glsl")
                      && !QFileInfo::exists(savedState) && QDir(shaderDir).entryList(QDir::Files).isEmpty(),
                  QStringLiteral("restore leaves a user shader selected while Lumen was active untouched (%1)").arg(applyError));

            // Crash recovery: a saved state + Lumen shader currently active.
            ensureDirectory(shaderDir);
            const QString crashShader = QDir(shaderDir).filePath(QStringLiteral("lumen-filter-crash.glsl"));
            writeTextFile(crashShader, QStringLiteral("#version 300 es\n"));
            writeTextFile(fakeState, crashShader);
            writeTextFile(savedState, QStringLiteral("{\"version\":1,\"wasSet\":false,\"original\":\"\"}"));
            QString recoveryError;
            check(backend.recoverOriginals(&recoveryError) && hyprland::currentShader(wasSet, current)
                      && !wasSet && !QFileInfo::exists(savedState) && !QFileInfo::exists(crashShader),
                  QStringLiteral("recoverOriginals restores/clears the shader left by a crash (%1)").arg(recoveryError));

            writeTextFile(fakeState, QString());
            GrayscaleController grayscale(dataDir);
            QString grayscaleError;
            check(grayscale.set(true, &grayscaleError) && grayscale.isActive(),
                  QStringLiteral("GrayscaleController activates its shader via hyprctl eval (%1)").arg(grayscaleError));
            check(hyprland::currentShader(wasSet, current) && wasSet
                      && current == QDir(shaderDir).filePath(QStringLiteral("lumen-grayscale.glsl")),
                  QStringLiteral("GrayscaleController points screen_shader at lumen-grayscale.glsl"));
            check(grayscale.set(false, &grayscaleError) && !grayscale.isActive()
                      && hyprland::currentShader(wasSet, current) && !wasSet,
                  QStringLiteral("GrayscaleController restores screen_shader via hyprctl eval (%1)").arg(grayscaleError));

            writeTextFile(fakeState, QString());
            GrayscaleController guardedGrayscale(dataDir);
            check(guardedGrayscale.set(true, &grayscaleError) && guardedGrayscale.isActive(),
                  QStringLiteral("GrayscaleController activates for the user-shader restore check (%1)").arg(grayscaleError));
            writeTextFile(fakeState, QStringLiteral("/tmp/user-after-grayscale.glsl"));
            check(guardedGrayscale.set(false, &grayscaleError) && !guardedGrayscale.isActive()
                      && hyprland::currentShader(wasSet, current) && wasSet
                      && current == QLatin1String("/tmp/user-after-grayscale.glsl")
                      && !QFileInfo::exists(savedState),
                  QStringLiteral("GrayscaleController leaves a user shader substituted while active untouched (%1)").arg(grayscaleError));

            // Repeated tick() calls with unchanged state must not re-run hyprctl.
            qunsetenv("WAYLAND_DISPLAY");
            qunsetenv("XDG_SESSION_TYPE");
            qunsetenv("DISPLAY");
            setTestDirs(temp.path(), QStringLiteral("controller-cache"));
            const QString hyprLog = QDir(temp.path()).filePath(QStringLiteral("hypr-cache-calls.log"));
            writeTextFile(hyprLog, QString());
            qputenv("FAKE_HYPR_LOG", hyprLog.toUtf8());
            {
                AppController cachedController(false);
                cachedController.start();
                const FilterPreset *evening = findPresetByName(QStringLiteral("Evening"));
                FilterState onState = evening ? evening->state : FilterState{};
                onState.enabled = true;
                onState.presetName = QStringLiteral("Evening");
                cachedController.setState(onState);
                cachedController.tick();
                const QString afterApply = readTextFile(hyprLog);
                cachedController.tick();
                cachedController.tick();
                const QString afterTicks = readTextFile(hyprLog);
                check(!afterApply.isEmpty() && afterTicks == afterApply,
                      QStringLiteral("repeated tick() calls do not re-run hyprctl for an unchanged Hyprland shader"));
                cachedController.shutdown();
            }
            qunsetenv("FAKE_HYPR_LOG");

            // Without Wayland gamma control (or with no Wayland server), the
            // Hyprland shader backend must still be reachable as a fallback.
            qputenv("XDG_SESSION_TYPE", QByteArray("wayland"));
            qputenv("WAYLAND_DISPLAY", QByteArray("/tmp/lumen-selftest-missing-wayland"));
            qunsetenv("DISPLAY");
            QString selectionDiagnostic;
            auto selectedBackend = createDisplayBackend(&selectionDiagnostic);
            check(selectedBackend && selectedBackend->id() == QLatin1String("hyprland-shader"),
                  QStringLiteral("createDisplayBackend selects the Hyprland shader fallback when Wayland gamma is unavailable (%1)")
                      .arg(selectionDiagnostic));
        }

        qputenv("PATH", oldPath);
        if (hadState) qputenv("FAKE_HYPR_STATE", oldState);
        else qunsetenv("FAKE_HYPR_STATE");
        if (oldMode.isEmpty()) qunsetenv("FAKE_HYPR_MODE");
        else qputenv("FAKE_HYPR_MODE", oldMode);
        if (hadSignature) qputenv("HYPRLAND_INSTANCE_SIGNATURE", oldSignature);
        else qunsetenv("HYPRLAND_INSTANCE_SIGNATURE");
        if (hadWayland) qputenv("WAYLAND_DISPLAY", oldWayland);
        else qunsetenv("WAYLAND_DISPLAY");
        if (hadSessionType) qputenv("XDG_SESSION_TYPE", oldSessionType);
        else qunsetenv("XDG_SESSION_TYPE");
        if (hadDisplay) qputenv("DISPLAY", oldDisplay);
        else qunsetenv("DISPLAY");
        if (hadLog) qputenv("FAKE_HYPR_LOG", oldLog);
        else qunsetenv("FAKE_HYPR_LOG");
    }

    // MARK: UI (real widget hierarchy, Omarchy theme, action path, accessibility, render)
    {
        setTestDirs(temp.path(), QStringLiteral("ui"));
        const QString uiThemeDir = QDir(temp.path()).filePath(QStringLiteral("ui-theme"));
        ensureDirectory(QDir(uiThemeDir).filePath(QStringLiteral("theme")));
        writeTextFile(QDir(uiThemeDir).filePath(QStringLiteral("theme/colors.toml")), QStringLiteral(
            "mode = \"dark\"\n"
            "accent = \"#ff8800\"\n"
            "background = \"#101418\"\n"
            "foreground = \"#f4f4f4\"\n"
            "selection = \"#2a3038\"\n"
            "muted = \"#8a929a\"\n"));
        writeTextFile(QDir(uiThemeDir).filePath(QStringLiteral("theme/shell.toml")), QStringLiteral(
            "[menu]\n"
            "background = \"#0b0e12\"\n"
            "text = \"#f4f4f4\"\n"
            "border = \"#ff8800\"\n"
            "selected-background = \"#ffffff\"\n"
            "selected-background-alpha = 0.10\n"
            "selected-text = \"#ff8800\"\n"
            "[controls]\n"
            "normal-border-width = 1\n"
            "normal-border-alpha = 0.4\n"
            "selected-border-width = 0\n"
            "[font]\n"
            "base-size = 12\n"
            "[spacing]\n"
            "scale = 1.0\n"
            "scale-with-font = false\n"));
        Theme theme(uiThemeDir);
        AppController controller(true);
        Popover popover(&controller, false, &theme);
        popover.show();
        for (int i = 0; i < 5; ++i) QCoreApplication::processEvents();

        check(QApplication::palette().color(QPalette::Window) == QColor("#0b0e12")
                  && QApplication::palette().color(QPalette::Highlight) == QColor("#ff8800")
                  && QApplication::font().pixelSize() == 12,
              QStringLiteral("popover applies the Omarchy palette and base font globally"));
        const QString appliedSheet = qApp ? qApp->styleSheet() : QString();
        check(appliedSheet.contains("#0b0e12") && appliedSheet.contains("#ff8800")
                  && appliedSheet.contains(QStringLiteral("QPushButton:checked"))
                  && appliedSheet.contains(QStringLiteral("QSlider::sub-page:horizontal"))
                  && appliedSheet.contains(QStringLiteral("QComboBox::down-arrow"))
                  && appliedSheet.contains(QStringLiteral("image: url("))
                  && appliedSheet.contains(QStringLiteral("QMenu")),
              QStringLiteral("popover applies the Omarchy stylesheet (controls, sliders, icons, menus)"));
        const QStringList checkIcons = QDir(QDir(lumen::dataDir()).filePath(QStringLiteral("theme-icons")))
                                           .entryList(QStringList{QStringLiteral("*.png")}, QDir::Files);
        check(checkIcons.size() >= 2,
              QStringLiteral("theme check mark and chevron icons are generated (%1)").arg(checkIcons.join(QStringLiteral(", "))));

        const QList<QPushButton *> buttons = popover.findChildren<QPushButton *>();
        const QList<LumenSlider *> sliders = popover.findChildren<LumenSlider *>();
        const QList<QCheckBox *> checks = popover.findChildren<QCheckBox *>();
        check(buttons.size() >= 15, QStringLiteral("popover has preset/pause/quit buttons (%1)").arg(buttons.size()));
        check(sliders.size() == 9, QStringLiteral("popover has 9 sliders (%1)").arg(sliders.size()));
        check(checks.size() == 2, QStringLiteral("popover has filter and schedule checkboxes (%1)").arg(checks.size()));
        QWidget *content = popover.findChild<QWidget *>(QStringLiteral("lumenContent"));
        check(content && content->height() > 400,
              QStringLiteral("content lays out tall (%1 px)").arg(content ? content->height() : 0));
        check(popover.width() == 420 && popover.height() == 600,
              QStringLiteral("popover keeps the reference 420x600 size"));

        const QVector<QWidget *> chain = popover.focusChain();
        bool chainOK = chain.size() == 30;
        for (QWidget *widget : chain) {
            if (!widget || (widget->focusPolicy() & Qt::TabFocus) != Qt::TabFocus) chainOK = false;
        }
        check(chainOK, QStringLiteral("keyboard focus chain covers all 30 controls in visual order (%1)").arg(chain.size()));

        const QPixmap shot = popover.grab();
        const QImage image = shot.toImage();
        check(image.width() == 420 && image.height() == 600
                  && image.pixelColor(5, 300).rgb() == QColor("#0b0e12").rgb(),
              QStringLiteral("popover paints the Omarchy menu background (%1)").arg(image.pixelColor(5, 300).name()));
        const QString pngPath = QDir(temp.path()).filePath(
            QStringLiteral("lumen-popover-test-%1.png").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        const bool saved = image.save(pngPath, "PNG");
        const qint64 pngSize = QFileInfo(pngPath).size();
        check(saved && pngSize > 5000,
              QStringLiteral("popover render saved (%1 bytes, %2)").arg(pngSize).arg(pngPath));
        QVector<double> samples;
        for (int x = 10; x < image.width() - 10; x += 24) {
            for (int y = 10; y < image.height() - 10; y += 24) {
                const QColor c = image.pixelColor(x, y);
                samples.append(c.red() + c.green() + c.blue());
            }
        }
        QVector<int> levels;
        for (double value : samples) levels.append(static_cast<int>(std::lround(value * 1000.0)));
        std::sort(levels.begin(), levels.end());
        const int uniqueLevels = static_cast<int>(std::unique(levels.begin(), levels.end()) - levels.begin());
        double mean = 0.0;
        for (double value : samples) mean += value;
        mean /= static_cast<double>(std::max<qsizetype>(1, samples.size()));
        double variance = 0.0;
        for (double value : samples) variance += (value - mean) * (value - mean);
        variance /= static_cast<double>(std::max<qsizetype>(1, samples.size()));
        check(uniqueLevels > 3 || variance > 0.001,
              QStringLiteral("render has visible content (%1 distinct levels, variance %2)")
                  .arg(uniqueLevels).arg(variance, 0, 'f', 5));

        // Clicking E-Paper through the real button action path.
        QPushButton *epaperButton = popover.findChild<QPushButton *>(QStringLiteral("E-Paper"));
        if (epaperButton) {
            epaperButton->click();
            QCoreApplication::processEvents();
            check(controller.state().presetName == QLatin1String("E-Paper") && controller.state().enabled
                      && controller.state().isGrayscale,
                  QStringLiteral("clicking E-Paper applies preset with grayscale flag"));
            const TransferTable neutral = buildTransferTable(controller.state());
            check(std::abs(neutral.red[255] - neutral.green[255]) < 0.001f
                      && std::abs(neutral.green[255] - neutral.blue[255]) < 0.001f,
                  QStringLiteral("E-Paper table is neutral (r=%1 g=%2 b=%3)")
                      .arg(neutral.red[255], 0, 'f', 4).arg(neutral.green[255], 0, 'f', 4).arg(neutral.blue[255], 0, 'f', 4));
            check(epaperButton->isChecked() && epaperButton->accessibleDescription() == QLatin1String("Active preset"),
                  QStringLiteral("active preset exposes its selected state to accessibility"));
        } else {
            check(false, QStringLiteral("E-Paper button not found in view"));
        }

        // Slider edit path + accessible formatted value.
        LumenSlider *intensity = popover.slider(QStringLiteral("intensity"));
        QLabel *intensityValue = popover.findChild<QLabel *>(QStringLiteral("intensityValue"));
        if (intensity && intensityValue) {
            intensity->setValue(50);
            QCoreApplication::processEvents();
            check(std::abs(controller.state().intensity - 0.5) < 1e-9,
                  QStringLiteral("slider edit reaches controller state (intensity=%1)").arg(controller.state().intensity));
            check(intensityValue->text() == QLatin1String("50%") && intensity->formattedValue() == QLatin1String("50%"),
                  QStringLiteral("slider value label and formatted accessibility value read 50%"));
            QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(intensity);
            check(iface && iface->role() == QAccessible::Slider
                      && iface->text(QAccessible::Value) == QLatin1String("50%")
                      && iface->valueInterface() != nullptr,
                  QStringLiteral("LumenSlider exposes role Slider, ValueInterface, and formatted value text"));
        } else {
            check(false, QStringLiteral("intensity slider or value label missing"));
        }

        // Toggle path + state reflection.
        QCheckBox *toggle = popover.findChild<QCheckBox *>(QStringLiteral("toggle"));
        if (toggle) {
            toggle->click();
            QCoreApplication::processEvents();
            check(!controller.state().enabled && !controller.effectiveOn() && toggle->text() == QLatin1String("Filter off"),
                  QStringLiteral("toggle button turns the filter off and updates its label"));
            toggle->click();
            QCoreApplication::processEvents();
            check(controller.state().enabled && controller.effectiveOn() && toggle->text() == QLatin1String("Filter on"),
                  QStringLiteral("toggle button turns the filter back on"));
        } else {
            check(false, QStringLiteral("filter toggle missing"));
        }

        // Preset/controller controls reach their widgets.
        QComboBox *mode = popover.findChild<QComboBox *>(QStringLiteral("mode"));
        QComboBox *breaks = popover.findChild<QComboBox *>(QStringLiteral("breaks"));
        QTimeEdit *start = popover.findChild<QTimeEdit *>(QStringLiteral("scheduleStart"));
        QTimeEdit *end = popover.findChild<QTimeEdit *>(QStringLiteral("scheduleEnd"));
        check(mode && breaks && start && end, QStringLiteral("schedule mode, times, and break controls exist"));
        if (mode && breaks && start && end) {
            mode->setCurrentIndex(1);
            breaks->setCurrentIndex(1);
            start->setTime(QTime(21, 30));
            end->setTime(QTime(6, 15));
            QCoreApplication::processEvents();
            check(controller.scheduleMode() == QLatin1String("sunset") && controller.breakIntervalMinutes() == 20
                      && controller.scheduleStartMinutes() == 21 * 60 + 30 && controller.scheduleEndMinutes() == 6 * 60 + 15,
                  QStringLiteral("schedule mode, start/end time, and break interval edits reach controller"));
        }
        popover.hide();
    }

    // MARK: Backend discovery (non-mutating). Live apply is opt-in.
    info(QStringLiteral("display backend probes:\n%1").arg(diagnoseDisplayBackends()));
    if (qEnvironmentVariableIntValue("LUMEN_LIVE_TEST") == 1) {
        QString diagnostic;
        std::unique_ptr<DisplayBackend> live = createDisplayBackend(&diagnostic);
        if (!live || !live->isAvailable()) {
            info(QStringLiteral("SKIP live display test (%1)")
                     .arg(diagnostic.isEmpty() ? QStringLiteral("no supported display backend") : diagnostic));
        } else {
            bool applied = live->apply(buildTransferTable(epaperPreset->state), &diagnostic,
                                       epaperPreset->state.isGrayscale);
            if (!applied) {
                QString fallbackReason;
                auto fallback = live->fallbackBackend(&fallbackReason);
                if (fallback) {
                    live = std::move(fallback);
                    live->recoverOriginals(nullptr);
                    diagnostic.clear();
                    applied = live->apply(buildTransferTable(epaperPreset->state), &diagnostic,
                                          epaperPreset->state.isGrayscale);
                }
            }
            if (applied) {
                check(true, QStringLiteral("live %1: apply E-Paper table (%2 outputs)")
                                .arg(live->id()).arg(live->outputs().size()));
            } else if (diagnostic.contains(QStringLiteral("rejected the gamma control"))) {
                info(QStringLiteral("SKIP live %1: this output has no hardware gamma ramp (%2)")
                         .arg(live->id(), diagnostic));
            } else {
                check(false, QStringLiteral("live %1: apply E-Paper table (%2 outputs): %3")
                                 .arg(live->id()).arg(live->outputs().size()).arg(diagnostic));
            }
            const QString usedId = live->id();
            const bool restored = live->restore(&diagnostic);
            check(restored, QStringLiteral("live %1: restore original display table%2")
                                .arg(usedId)
                                .arg(diagnostic.isEmpty() ? QString() : QStringLiteral(": ") + diagnostic));
        }
    } else {
        info(QStringLiteral("SKIP live display test (set LUMEN_LIVE_TEST=1 to apply and restore a real gamma table)"));
    }

    output << (failures == 0 ? QStringLiteral("SELF-TEST OK")
                             : QStringLiteral("SELF-TEST FAILED: %1 failure(s)").arg(failures))
           << '\n';
    output.flush();
    return failures;
}

} // namespace lumen
