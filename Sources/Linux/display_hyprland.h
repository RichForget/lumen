#pragma once

#include "display_backend.h"

#include <QString>

namespace lumen {

// Fallback display backend for Hyprland when zwlr-gamma-control is advertised
// but the compositor has no hardware gamma ramp (for example Aquamarine
// reporting "Couldn't get the gamma_size prop"). It applies the transfer table
// (and E-Paper grayscale) through Hyprland's decoration:screen_shader slot.
//
// The previous shader is saved for crash recovery and restored when the filter
// is disabled or Lumen exits.
class HyprlandShaderBackend final : public DisplayBackend {
public:
    explicit HyprlandShaderBackend(QString dataDir = {});
    ~HyprlandShaderBackend() override;

    HyprlandShaderBackend(const HyprlandShaderBackend &) = delete;
    HyprlandShaderBackend &operator=(const HyprlandShaderBackend &) = delete;

    QString id() const override;
    QString description() const override;
    bool isAvailable() const override;
    QVector<DisplayOutput> outputs() const override;
    bool recoverOriginals(QString *error = nullptr) override;

    bool apply(const TransferTable &table, QString *error = nullptr, bool grayscale = false) override;
    bool restore(QString *error = nullptr) override;
    bool handlesGrayscale() const override { return true; }

private:
    bool isOwnShader(const QString &path) const;
    void cleanupFilterShaders() const;
    QString writeShaderFile(const QString &source, QString *error) const;

    QString m_dataDir;
    QString m_statePath;
    QString m_shaderDir;
    QString m_activeShaderPath;
    mutable bool m_availableChecked = false;
    mutable bool m_available = false;
    mutable QString m_description;
    bool m_applied = false;
};

} // namespace lumen
