#pragma once

#include <QDate>
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QTimeZone>
#include <QVector>

#include <array>
#include <optional>

namespace lumen {

// Lumen — display filter for Linux. No license, no trial, no network.

struct FilterState {
    bool enabled = false;
    QString presetName = QStringLiteral("Eye Comfort");
    double redFactor = 1.0;            // per-preset channel base factors
    double greenFactor = 0.98;
    double blueFactor = 0.65;
    double intensity = 0.7;            // 0...1, how strongly the filter applies
    double dimming = 0.0;              // 0...0.85 delta; brightness *= (1 - dimming)
    double blackPoint = 0.0;           // 0...0.1, lift pure black
    double gamma = 1.0;                // 0.5...2.0
    double contrast = 0.0;             // -0.1...0.1 delta; scale = 1 + contrast
    double colorTemperature = 5500.0;  // 2700...6500 K
    double redIntensity = 1.0;         // 0...1 per-channel blend
    double greenIntensity = 1.0;
    double blueIntensity = 1.0;
    bool isGrayscale = false;

    double value(const QString &id) const;
    void setValue(double v, const QString &id);
    static QString format(const QString &id, double v);

    QJsonObject toJson() const;
    static std::optional<FilterState> fromJson(const QJsonObject &object);

    bool operator==(const FilterState &other) const = default;
};

struct FilterPreset {
    QString id;
    QString name;
    FilterState state;
};

struct KelvinFactors {
    double r;
    double g;
    double b;
};

struct TransferTable {
    std::array<float, 256> red{};
    std::array<float, 256> green{};
    std::array<float, 256> blue{};

    const std::array<float, 256> &channel(int index) const
    {
        return index == 0 ? red : (index == 1 ? green : blue);
    }
};

struct SolarTimes {
    std::optional<QDateTime> sunset;
    std::optional<QDateTime> sunrise;
};

KelvinFactors kelvinFactors(double kelvin);
double melanopicCurveValue(double wavelength);
const QVector<FilterPreset> &builtInPresets();
const FilterPreset *findPresetById(const QString &id);
const FilterPreset *findPresetByName(const QString &name);
TransferTable buildTransferTable(const FilterState &state);
SolarTimes solarTimes(double latitude, double longitude, const QDate &date,
                      const QTimeZone &zone = QTimeZone::systemTimeZone());
double meanAbsDiff(const std::array<float, 256> &a, const std::array<float, 256> &b);
double tableMeanAbsDiff(const TransferTable &a, const TransferTable &b);

} // namespace lumen
