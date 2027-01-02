#pragma once

#include "filter_core.h"

#include <QString>
#include <QVector>

#include <array>
#include <memory>

namespace lumen {

struct DisplayOutput {
    QString name;
    int gammaSize = 0;
};

// A compositor/display-server level gamma ramp implementation. apply() must
// capture the current tables before changing them the first time; restore()
// puts those tables back and clears the crash-recovery file.
class DisplayBackend {
public:
    virtual ~DisplayBackend() = default;

    virtual QString id() const = 0;
    virtual QString description() const = 0;
    virtual bool isAvailable() const = 0;
    virtual QVector<DisplayOutput> outputs() const = 0;

    // Put back tables left behind by a previous crash, if the protocol allows
    // reading them. Wayland's gamma protocol does not, and compositors restore
    // gamma when a client disconnects, so that backend has nothing to recover.
    virtual bool recoverOriginals(QString *error = nullptr) = 0;

    // grayscale is only meaningful for backends that report handlesGrayscale()
    // (Hyprland's screen_shader fallback combines both into one shader).
    virtual bool apply(const TransferTable &table, QString *error = nullptr, bool grayscale = false) = 0;
    virtual bool restore(QString *error = nullptr) = 0;
    virtual void flushEvents() {}
    virtual bool handlesGrayscale() const { return false; }
    // Increments when the backend observes a topology or control change that
    // requires re-applying the current filter (Wayland hotplug or revoked
    // gamma control, for example).
    virtual quint64 configurationRevision() const { return 0; }

    // Optional replacement backend when apply() fails because the compositor
    // advertises a protocol it cannot satisfy (Hyprland screen_shader fallback).
    virtual std::unique_ptr<DisplayBackend> fallbackBackend(QString *reason = nullptr)
    {
        Q_UNUSED(reason)
        return nullptr;
    }
};

// Resamples a 256-entry transfer table into a hardware ramp of any size.
QVector<quint16> sampleRamp(const std::array<float, 256> &source, int size);
QVector<quint16> identityRamp(int size);

std::unique_ptr<DisplayBackend> createDisplayBackend(QString *diagnostic = nullptr);

// Pure probes that never change display state. Used by --diagnose and --self-test.
QString diagnoseDisplayBackends();

} // namespace lumen
