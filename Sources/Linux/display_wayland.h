#pragma once

#include "display_backend.h"

#include <memory>

namespace lumen {

// Wayland backend using zwlr_gamma_control_unstable_v1. Supported by Hyprland,
// Sway/wlroots, and other compositors that expose the protocol.
class WaylandGammaBackend final : public DisplayBackend {
public:
    struct Impl;

    WaylandGammaBackend();
    ~WaylandGammaBackend() override;

    WaylandGammaBackend(const WaylandGammaBackend &) = delete;
    WaylandGammaBackend &operator=(const WaylandGammaBackend &) = delete;

    QString id() const override;
    QString description() const override;
    bool isAvailable() const override;
    QVector<DisplayOutput> outputs() const override;
    bool recoverOriginals(QString *error = nullptr) override;
    bool apply(const TransferTable &table, QString *error = nullptr, bool grayscale = false) override;
    bool restore(QString *error = nullptr) override;
    void flushEvents() override;
    quint64 configurationRevision() const override;
    std::unique_ptr<DisplayBackend> fallbackBackend(QString *reason = nullptr) override;

    // Requests a gamma control for each output and waits for the compositor's
    // gamma_size/failed reply without changing any ramp. Some compositors
    // advertise the protocol but reject the control (Hyprland/Aquamarine with
    // no gamma_size property); callers use this to choose a fallback.
    bool probeControls(QString *error = nullptr);

private:
    std::unique_ptr<Impl> d;
};

} // namespace lumen
