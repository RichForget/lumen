#include "filter_core.h"

#include <QJsonValue>
#include <QTime>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace lumen {

// MARK: - FilterState

double FilterState::value(const QString &id) const
{
    if (id == QLatin1String("intensity")) return intensity;
    if (id == QLatin1String("dimming")) return dimming;
    if (id == QLatin1String("blackPoint")) return blackPoint;
    if (id == QLatin1String("contrast")) return contrast;
    if (id == QLatin1String("gamma")) return gamma;
    if (id == QLatin1String("temperature")) return colorTemperature;
    if (id == QLatin1String("red")) return redIntensity;
    if (id == QLatin1String("green")) return greenIntensity;
    if (id == QLatin1String("blue")) return blueIntensity;
    return 0;
}

void FilterState::setValue(double v, const QString &id)
{
    if (id == QLatin1String("intensity")) intensity = v;
    else if (id == QLatin1String("dimming")) dimming = v;
    else if (id == QLatin1String("blackPoint")) blackPoint = v;
    else if (id == QLatin1String("contrast")) contrast = v;
    else if (id == QLatin1String("gamma")) gamma = v;
    else if (id == QLatin1String("temperature")) colorTemperature = v;
    else if (id == QLatin1String("red")) redIntensity = v;
    else if (id == QLatin1String("green")) greenIntensity = v;
    else if (id == QLatin1String("blue")) blueIntensity = v;
}

QString FilterState::format(const QString &id, double v)
{
    if (id == QLatin1String("temperature")) return QString::number(qRound(v)) + QLatin1Char('K');
    if (id == QLatin1String("gamma")) return QString::number(v, 'f', 2);
    if (id == QLatin1String("contrast")) {
        return (v >= 0 ? QStringLiteral("+") : QString()) + QString::number(v, 'f', 2);
    }
    if (id == QLatin1String("blackPoint")) return QString::number(v * 100.0, 'f', 0) + QLatin1Char('%');
    return QString::number(qRound(v * 100.0)) + QLatin1Char('%');
}

namespace {

double finiteOr(const QJsonObject &object, const char *key, double fallback)
{
    const QJsonValue value = object.value(QLatin1String(key));
    if (!value.isDouble()) return fallback;
    const double number = value.toDouble();
    return std::isfinite(number) ? number : fallback;
}

} // namespace

QJsonObject FilterState::toJson() const
{
    return QJsonObject{
        {QStringLiteral("enabled"), enabled},
        {QStringLiteral("presetName"), presetName},
        {QStringLiteral("redFactor"), redFactor},
        {QStringLiteral("greenFactor"), greenFactor},
        {QStringLiteral("blueFactor"), blueFactor},
        {QStringLiteral("intensity"), intensity},
        {QStringLiteral("dimming"), dimming},
        {QStringLiteral("blackPoint"), blackPoint},
        {QStringLiteral("gamma"), gamma},
        {QStringLiteral("contrast"), contrast},
        {QStringLiteral("colorTemperature"), colorTemperature},
        {QStringLiteral("redIntensity"), redIntensity},
        {QStringLiteral("greenIntensity"), greenIntensity},
        {QStringLiteral("blueIntensity"), blueIntensity},
        {QStringLiteral("isGrayscale"), isGrayscale},
    };
}

std::optional<FilterState> FilterState::fromJson(const QJsonObject &object)
{
    FilterState state;
    const QJsonValue enabled = object.value(QStringLiteral("enabled"));
    if (enabled.isBool()) state.enabled = enabled.toBool();
    const QJsonValue preset = object.value(QStringLiteral("presetName"));
    if (preset.isString()) state.presetName = preset.toString();
    state.redFactor = finiteOr(object, "redFactor", state.redFactor);
    state.greenFactor = finiteOr(object, "greenFactor", state.greenFactor);
    state.blueFactor = finiteOr(object, "blueFactor", state.blueFactor);
    state.intensity = finiteOr(object, "intensity", state.intensity);
    state.dimming = finiteOr(object, "dimming", state.dimming);
    state.blackPoint = finiteOr(object, "blackPoint", state.blackPoint);
    state.gamma = finiteOr(object, "gamma", state.gamma);
    state.contrast = finiteOr(object, "contrast", state.contrast);
    state.colorTemperature = finiteOr(object, "colorTemperature", state.colorTemperature);
    state.redIntensity = finiteOr(object, "redIntensity", state.redIntensity);
    state.greenIntensity = finiteOr(object, "greenIntensity", state.greenIntensity);
    state.blueIntensity = finiteOr(object, "blueIntensity", state.blueIntensity);
    const QJsonValue grayscale = object.value(QStringLiteral("isGrayscale"));
    if (grayscale.isBool()) state.isGrayscale = grayscale.toBool();
    return state;
}

// MARK: - Blackbody approximation (Tanner Helland constants, normalized to 6500K)

namespace {
constexpr double kKelvinR = 1.292936186;
constexpr double kGreen6500 = 0.9965101329635118;
constexpr double kBlue6500 = 0.980556503404006;
constexpr double kPi = 3.14159265358979323846;

double clamp01(double value)
{
    return std::min(1.0, std::max(0.0, value));
}
} // namespace

KelvinFactors kelvinFactors(double kelvin)
{
    const double t = kelvin / 100.0;
    const double r = t <= 66.0 ? 1.0 : clamp01(kKelvinR * std::pow(t - 60.0, -0.1332047592));
    const double g = t <= 66.0
        ? clamp01(0.3900815788 * std::log(t) - 0.6318414438)
        : clamp01(kKelvinR * std::pow(t - 60.0, -0.0755148492));
    double b;
    if (t >= 66.0) b = 1.0;
    else if (t <= 19.0) b = 0.0;
    else b = clamp01(0.5432067891 * std::log(t - 10.0) - 1.196254089);
    return {r, g, b};
}

// MARK: - Melanopic display-primary factors (Migraine Precision)

namespace {

const QVector<QPair<double, double>> &melanopicCurve()
{
    static const QVector<QPair<double, double>> curve = {
        {380, 0.3}, {390, 0.28}, {400, 0.25}, {410, 0.22}, {420, 0.18},
        {430, 0.12}, {440, 0.08}, {450, 0.06}, {460, 0.04}, {470, 0.03},
        {480, 0.02}, {490, 0.04}, {500, 0.1}, {510, 0.25}, {520, 0.5},
        {530, 0.7}, {540, 0.75}, {550, 0.72}, {560, 0.6}, {570, 0.45},
        {580, 0.3}, {590, 0.18}, {600, 0.15}, {610, 0.2}, {620, 0.3},
        {630, 0.42}, {640, 0.52}, {650, 0.58}, {660, 0.6}, {670, 0.58},
        {680, 0.55}, {690, 0.5}, {700, 0.45}, {710, 0.4}, {720, 0.35},
        {730, 0.3}, {740, 0.25}, {750, 0.22}, {760, 0.2}, {770, 0.18},
    };
    return curve;
}

double melanopicPrimaryFactor(double center, double sigma)
{
    double numerator = 0.0;
    double denominator = 0.0;
    for (double lam = 380.0; lam <= 780.0; lam += 1.0) {
        const double d = (lam - center) / sigma;
        const double weight = std::exp(d * (-0.5 * d));
        numerator += melanopicCurveValue(lam) * weight;
        denominator += weight;
    }
    return numerator / denominator;
}

struct DisplayPrimaryFactors {
    double r;
    double g;
    double b;
};

const DisplayPrimaryFactors &displayPrimaryFactors()
{
    static const DisplayPrimaryFactors factors{
        melanopicPrimaryFactor(630, 30),
        melanopicPrimaryFactor(530, 35),
        melanopicPrimaryFactor(455, 25),
    };
    return factors;
}

FilterPreset preset(const char *name, const char *id, double redFactor = 1, double greenFactor = 1,
                    double blueFactor = 1, double intensity = 0, double dimming = 0, double blackPoint = 0,
                    double gamma = 1, double contrast = 0, double colorTemperature = 6500,
                    double redIntensity = 1, double greenIntensity = 1, double blueIntensity = 1,
                    bool isGrayscale = false)
{
    FilterState state;
    state.enabled = false;
    state.presetName = QString::fromUtf8(name);
    state.redFactor = redFactor;
    state.greenFactor = greenFactor;
    state.blueFactor = blueFactor;
    state.intensity = intensity;
    state.dimming = dimming;
    state.blackPoint = blackPoint;
    state.gamma = gamma;
    state.contrast = contrast;
    state.colorTemperature = colorTemperature;
    state.redIntensity = redIntensity;
    state.greenIntensity = greenIntensity;
    state.blueIntensity = blueIntensity;
    state.isGrayscale = isGrayscale;
    return FilterPreset{QString::fromUtf8(id), QString::fromUtf8(name), state};
}

} // namespace

double melanopicCurveValue(double wavelength)
{
    if (wavelength < 380.0) return 0.3;
    if (wavelength > 780.0) return 0.15;
    const auto &curve = melanopicCurve();
    for (int i = 0; i + 1 < curve.size(); ++i) {
        const double w0 = curve[i].first;
        const double v0 = curve[i].second;
        const double w1 = curve[i + 1].first;
        const double v1 = curve[i + 1].second;
        if (wavelength >= w0 && wavelength <= w1) {
            return v0 + (wavelength - w0) * (v1 - v0) / (w1 - w0);
        }
    }
    return 0.15;
}

// MARK: - Built-in presets

const QVector<FilterPreset> &builtInPresets()
{
    static const QVector<FilterPreset> presets = [] {
        const DisplayPrimaryFactors &primary = displayPrimaryFactors();
        return QVector<FilterPreset>{
            preset("Migraine Precision", "migrainePrecision",
                   primary.r, primary.g, primary.b, 0.8),
            preset("FL-41", "fl41", 0.85, 0.3, 0.2, 0.85),
            preset("Green Band", "greenBand", 0.02, 0.75, 0.01,
                   0.95, 0.08, 0, 1, -0.05, 6500, 1, 0.85, 1),
            preset("Notch 480", "notch480", 0.9, 0.8, 0.05, 0.75),
            preset("Low Blue", "lowBlue", 0.95, 0.95, 0.3, 0.6),
            preset("Sunset", "sunset", 0.7, 0.4, 0.05,
                   1.0, 0.15, 0.05, 1.1, 0, 3000),
            preset("Warm Rose", "warmRose", 0.9, 0.35, 0.25, 0.8),
            preset("Evening", "evening", 0.95, 0.8, 0.2,
                   0.7, 0.1, 0.02, 1.1, -0.1, 3500),
            preset("Reading", "reading", 0.95, 0.9, 0.6,
                   0.5, 0, 0, 0.95, 0.1, 5500),
            preset("Gaming", "gaming", 1.0, 0.95, 0.5,
                   0.45, 0, 0, 1.0, 0.05, 6000),
            preset("Eye Comfort", "eyeComfort", 1.0, 0.98, 0.65,
                   0.7, 0, 0, 1.0, 0.02, 5500),
            preset("E-Paper", "epaper", 1.0, 1.0, 1.0,
                   0.0, 0.1, 0.03, 0.95, -0.1, 6500, 1, 1, 1, true),
        };
    }();
    return presets;
}

const FilterPreset *findPresetById(const QString &id)
{
    for (const FilterPreset &preset : builtInPresets()) {
        if (preset.id == id) return &preset;
    }
    return nullptr;
}

const FilterPreset *findPresetByName(const QString &name)
{
    for (const FilterPreset &preset : builtInPresets()) {
        if (preset.name == name) return &preset;
    }
    return nullptr;
}

// MARK: - Gamma table

TransferTable buildTransferTable(const FilterState &state)
{
    const KelvinFactors k = kelvinFactors(state.colorTemperature);
    const double kr = std::min(1.0, k.r / 1.0);
    const double kg = std::min(1.0, k.g / kGreen6500);
    const double kb = std::min(1.0, k.b / kBlue6500);

    auto channel = [&](double factor, double channelIntensity, double kc, std::array<float, 256> &out) {
        const double scale = 1.0 - (1.0 - factor) * channelIntensity * state.intensity;
        const double dimFactor = 1.0 - state.dimming;
        const double contrastScale = 1.0 + state.contrast;
        const double bp = state.blackPoint;
        const double gamma = state.gamma;
        for (int i = 0; i < 256; ++i) {
            double v = (static_cast<double>(i) / 255.0) * scale * kc;
            v *= dimFactor;
            v = 0.5 + contrastScale * (v - 0.5);
            v = bp + (1.0 - bp) * v;
            v = std::min(1.0, std::max(0.0, v));
            v = std::pow(v, gamma);
            v = std::min(1.0, std::max(0.0, v));
            out[static_cast<size_t>(i)] = static_cast<float>(v);
        }
    };

    TransferTable table;
    channel(state.redFactor, state.redIntensity, kr, table.red);
    channel(state.greenFactor, state.greenIntensity, kg, table.green);
    channel(state.blueFactor, state.blueIntensity, kb, table.blue);
    return table;
}

// MARK: - Sunset / sunrise (NOAA approximation, kept numerically identical to the macOS app)

SolarTimes solarTimes(double latitude, double longitude, const QDate &date, const QTimeZone &zone)
{
    const int yday = date.dayOfYear();
    const double latitudeRad = latitude * kPi / 180.0;
    auto calc = [&](bool isSunset) -> std::optional<QDateTime> {
        const double lngHour = longitude / 15.0;
        // NOAA solar calculator: use 18:00 for sunset and 06:00 for sunrise.
        const double t = static_cast<double>(yday) + ((isSunset ? 18.0 : 6.0) - lngHour) / 24.0;
        const double M = (0.9856 * t) - 3.289;
        const double Mrad = M * kPi / 180.0;
        double L = M + (1.916 * std::sin(Mrad)) + (0.020 * std::sin(2.0 * Mrad)) + 282.634;
        L = std::fmod(L, 360.0);
        if (L < 0.0) L += 360.0;

        double RA = std::atan(0.91764 * std::tan(L * kPi / 180.0)) * 180.0 / kPi;
        RA = std::fmod(RA, 360.0);
        if (RA < 0.0) RA += 360.0;
        const double lQuadrant = std::floor(L / 90.0) * 90.0;
        const double raQuadrant = std::floor(RA / 90.0) * 90.0;
        RA = (RA + (lQuadrant - raQuadrant)) / 15.0;

        const double sinDec = 0.39782 * std::sin(L * kPi / 180.0);
        const double cosDec = std::cos(std::asin(sinDec));
        const double cosLat = std::cos(latitudeRad);
        if (std::abs(cosLat) < 1e-12) return std::nullopt;
        const double cosH = (std::cos(90.833 * kPi / 180.0) - sinDec * std::sin(latitudeRad)) / (cosDec * cosLat);
        // cosH > 1: the sun never rises; cosH < -1: it never sets.
        if (cosH > 1.0 || cosH < -1.0) return std::nullopt;
        const double acosHDegrees = std::acos(cosH) * 180.0 / kPi;
        const double H = isSunset ? acosHDegrees : 360.0 - acosHDegrees;
        const double T = H / 15.0 + RA - 0.06571 * t - 6.622;
        double UT = std::fmod(T - lngHour, 24.0);
        if (UT < 0.0) UT += 24.0;
        const qint64 seconds = static_cast<qint64>(std::llround(UT * 3600.0));
        // NOAA returns the event's UTC time of day modulo 24. Attach it to
        // the UTC date that converts back to the requested local date; a
        // western evening (e.g. New York sunset) or an eastern morning (e.g.
        // Tokyo sunrise) crosses midnight UTC and would otherwise land a day
        // early or late, breaking the sunset-to-sunrise schedule.
        for (int dayOffset = -2; dayOffset <= 2; ++dayOffset) {
            const QDateTime candidate = QDateTime(date.addDays(dayOffset), QTime(0, 0), QTimeZone::utc())
                                            .addSecs(seconds)
                                            .toTimeZone(zone);
            if (candidate.isValid() && candidate.date() == date) return candidate;
        }
        return QDateTime(date, QTime(0, 0), QTimeZone::utc()).addSecs(seconds).toTimeZone(zone);
    };
    return {calc(true), calc(false)};
}

double meanAbsDiff(const std::array<float, 256> &a, const std::array<float, 256> &b)
{
    double sum = 0.0;
    for (size_t i = 0; i < a.size(); ++i) sum += std::abs(static_cast<double>(a[i]) - static_cast<double>(b[i]));
    return sum / static_cast<double>(a.size());
}

double tableMeanAbsDiff(const TransferTable &a, const TransferTable &b)
{
    return (meanAbsDiff(a.red, b.red) + meanAbsDiff(a.green, b.green) + meanAbsDiff(a.blue, b.blue)) / 3.0;
}

} // namespace lumen
