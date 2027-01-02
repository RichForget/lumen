#pragma once

#include "display_backend.h"

#include <memory>

namespace lumen {

// X11 backend using the XRandR per-CRTC gamma ramp API. Refuses to run against
// XWayland, where gamma ramps are accepted by the nested server but never reach
// the Wayland compositor.
class X11GammaBackend final : public DisplayBackend {
public:
    struct Impl;

    X11GammaBackend();
    ~X11GammaBackend() override;

    X11GammaBackend(const X11GammaBackend &) = delete;
    X11GammaBackend &operator=(const X11GammaBackend &) = delete;

    QString id() const override;
    QString description() const override;
    bool isAvailable() const override;
    QVector<DisplayOutput> outputs() const override;
    bool recoverOriginals(QString *error = nullptr) override;
    bool apply(const TransferTable &table, QString *error = nullptr, bool grayscale = false) override;
    bool restore(QString *error = nullptr) override;
    void flushEvents() override;

private:
    std::unique_ptr<Impl> d;
};

} // namespace lumen
