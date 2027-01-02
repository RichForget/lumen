#include "display_backend.h"

#include "display_hyprland.h"
#include "display_wayland.h"
#include "hyprland_shader.h"
#ifdef LUMEN_HAVE_X11
#include "display_x11.h"
#endif

#include <QStringList>

#include <algorithm>
#include <cmath>

namespace lumen {

QVector<quint16> sampleRamp(const std::array<float, 256> &source, int size)
{
    if (size <= 0) return {};
    QVector<quint16> result;
    result.reserve(size);
    if (size == 1) {
        result.append(static_cast<quint16>(std::lround(std::clamp<double>(source[0], 0.0, 1.0) * 65535.0)));
        return result;
    }
    for (int i = 0; i < size; ++i) {
        const double position = static_cast<double>(i) * 255.0 / static_cast<double>(size - 1);
        const int lower = static_cast<int>(std::floor(position));
        const int upper = std::min(lower + 1, 255);
        const double fraction = position - static_cast<double>(lower);
        const double value = static_cast<double>(source[static_cast<size_t>(lower)]) * (1.0 - fraction)
            + static_cast<double>(source[static_cast<size_t>(upper)]) * fraction;
        const double clamped = std::clamp(value, 0.0, 1.0);
        result.append(static_cast<quint16>(std::lround(clamped * 65535.0)));
    }
    return result;
}

QVector<quint16> identityRamp(int size)
{
    QVector<quint16> result;
    if (size <= 0) return result;
    result.reserve(size);
    if (size == 1) {
        result.append(0);
        return result;
    }
    for (int i = 0; i < size; ++i) {
        const double value = static_cast<double>(i) / static_cast<double>(size - 1);
        result.append(static_cast<quint16>(std::lround(value * 65535.0)));
    }
    return result;
}

namespace {

class NullDisplayBackend final : public DisplayBackend {
public:
    explicit NullDisplayBackend(QString reason)
        : m_reason(std::move(reason))
    {
    }

    QString id() const override { return QStringLiteral("none"); }
    QString description() const override { return m_reason; }
    bool isAvailable() const override { return false; }
    QVector<DisplayOutput> outputs() const override { return {}; }
    bool recoverOriginals(QString *) override { return true; }

    bool apply(const TransferTable &, QString *error, bool) override
    {
        if (error) *error = m_reason;
        return false;
    }

    bool restore(QString *) override { return true; }

private:
    QString m_reason;
};

} // namespace

std::unique_ptr<DisplayBackend> createDisplayBackend(QString *diagnostic)
{
    QStringList notes;
    const bool waylandRequested = !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")
        || qEnvironmentVariable("XDG_SESSION_TYPE").compare(QStringLiteral("wayland"), Qt::CaseInsensitive) == 0;

    if (waylandRequested) {
#ifdef LUMEN_HAVE_WAYLAND
        auto wayland = std::make_unique<WaylandGammaBackend>();
        if (wayland->isAvailable()) return wayland;
        notes << QStringLiteral("Wayland: %1").arg(wayland->description());
#else
        notes << QStringLiteral("Wayland: built without libwayland-client");
#endif
    }

    // Hyprland can lack zwlr_gamma_control_manager_v1 (or report no outputs
    // during early login) while still accepting decoration:screen_shader, so
    // choose that backend directly rather than falling through to Null/X11.
    if (hyprland::sessionAvailable()) {
        auto shaderFallback = std::make_unique<HyprlandShaderBackend>();
        if (shaderFallback->isAvailable()) return shaderFallback;
        notes << QStringLiteral("Hyprland screen_shader fallback: %1").arg(shaderFallback->description());
    }

    if (!qEnvironmentVariableIsEmpty("DISPLAY")) {
#ifdef LUMEN_HAVE_X11
        auto x11 = std::make_unique<X11GammaBackend>();
        if (x11->isAvailable()) return x11;
        notes << QStringLiteral("X11: %1").arg(x11->description());
#else
        notes << QStringLiteral("X11: built without libX11/libXrandr");
#endif
    } else {
        notes << QStringLiteral("X11: DISPLAY is not set");
    }

    if (notes.isEmpty()) notes << QStringLiteral("no graphical session detected");
    const QString reason = QStringLiteral("Display filtering is unavailable (%1)").arg(notes.join(QStringLiteral("; ")));
    if (diagnostic) *diagnostic = reason;
    return std::make_unique<NullDisplayBackend>(reason);
}

QString diagnoseDisplayBackends()
{
    QStringList lines;
#ifdef LUMEN_HAVE_WAYLAND
    {
        auto backend = std::make_unique<WaylandGammaBackend>();
        QString summary;
        if (backend->isAvailable()) {
            QStringList outputs;
            for (const DisplayOutput &output : backend->outputs()) outputs << output.name;
            QString probeError;
            if (backend->probeControls(&probeError)) {
                summary = QStringLiteral("available: %1 outputs (%2); gamma ramp accepted")
                              .arg(outputs.size()).arg(outputs.join(QStringLiteral(", ")));
            } else {
                summary = QStringLiteral("advertised, but the control was rejected (%1)").arg(probeError);
            }
        } else {
            summary = backend->description();
        }
        lines << QStringLiteral("wayland (wlr-gamma-control-unstable-v1): %1").arg(summary);
    }
#else
    lines << QStringLiteral("wayland: not compiled in");
#endif
    {
        HyprlandShaderBackend fallback;
        if (fallback.isAvailable()) {
            lines << QStringLiteral("hyprland (decoration:screen_shader fallback): available; "
                                    "applies transfer tables and E-Paper grayscale");
        } else if (hyprland::sessionAvailable()) {
            lines << QStringLiteral("hyprland (decoration:screen_shader fallback): %1").arg(fallback.description());
        }
    }
#ifdef LUMEN_HAVE_X11
    {
        auto backend = std::make_unique<X11GammaBackend>();
        if (backend->isAvailable()) {
            QStringList outputs;
            for (const DisplayOutput &output : backend->outputs()) {
                outputs << QStringLiteral("%1 (%2 entries)").arg(output.name).arg(output.gammaSize);
            }
            lines << QStringLiteral("x11 (XRandR): available: %1").arg(outputs.isEmpty() ? QStringLiteral("no outputs") : outputs.join(QStringLiteral(", ")));
        } else {
            lines << QStringLiteral("x11 (XRandR): %1").arg(backend->description());
        }
    }
#else
    lines << QStringLiteral("x11: not compiled in");
#endif
    return lines.join(QLatin1Char('\n'));
}

} // namespace lumen
