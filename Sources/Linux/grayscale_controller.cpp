#include "grayscale_controller.h"

#include "hyprland_shader.h"
#include "lumen_paths.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace lumen {

namespace {

const char *kGrayscaleShader = R"(#version 300 es
precision highp float;
in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;
uniform sampler2D tex;

void main() {
    vec4 c = texture(tex, v_texcoord);
    float luminance = dot(c.rgb, vec3(0.2126, 0.7152, 0.0722));
    fragColor = vec4(vec3(luminance), c.a);
}
)";

} // namespace

GrayscaleController::GrayscaleController(QString dataDir)
    : m_dataDir(dataDir.isEmpty() ? lumen::dataDir() : std::move(dataDir))
    , m_statePath(QDir(m_dataDir).filePath(QStringLiteral("original_hypr_shader.json")))
    , m_shaderPath(QDir(m_dataDir).filePath(QStringLiteral("shaders/lumen-grayscale.glsl")))
{
}

GrayscaleController::~GrayscaleController()
{
    if (m_active != Active::None) set(false);
}

bool GrayscaleController::writeState(const QString &path, const QString &original)
{
    if (!ensureDirectory(QFileInfo(path).absolutePath())) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("wasSet"), !original.isEmpty()},
        {QStringLiteral("original"), original},
    };
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool GrayscaleController::readState(const QString &path, QString &original)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) return false;
    const QJsonObject object = document.object();
    if (!object.value(QStringLiteral("wasSet")).toBool(false)) {
        original.clear();
        return true;
    }
    original = object.value(QStringLiteral("original")).toString();
    return true;
}

bool GrayscaleController::setupHyprland() const
{
    if (m_hyprlandChecked) return m_hyprlandAvailable;
    m_hyprlandChecked = true;
    m_hyprlandAvailable = false;
    if (!hyprland::sessionAvailable()) return false;
    bool wasSet = false;
    QString value;
    m_hyprlandAvailable = hyprland::currentShader(wasSet, value);
    return m_hyprlandAvailable;
}

bool GrayscaleController::isSupported() const
{
    if (setupHyprland()) return true;
    const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP").toUpper();
    return desktop.contains(QStringLiteral("KDE"));
}

bool GrayscaleController::recoverOriginal()
{
    QFile state(m_statePath);
    if (!state.exists()) return true;
    QString original;
    const bool validState = readState(m_statePath, original);
    if (!setupHyprland()) {
        QFile::remove(m_statePath);
        return true;
    }
    bool wasSet = false;
    QString current;
    if (!validState || !hyprland::currentShader(wasSet, current)) {
        QFile::remove(m_statePath);
        return false;
    }
    // Only undo a Lumen-generated shader (the grayscale shader or the filter
    // fallback's LUT shader). If the user changed it after a crash, keep theirs.
    if (!hyprland::isLumenShaderPath(m_dataDir, current)) {
        QFile::remove(m_statePath);
        return true;
    }
    QString applyError;
    if (!hyprland::setShader(original, &applyError)) return false;
    QFile::remove(m_statePath);
    return true;
}

bool GrayscaleController::setHyprland(bool on, QString *error)
{
    if (!on) {
        if (m_active != Active::Hyprland) return true;
        bool currentWasSet = false;
        QString current;
        QString readError;
        if (!hyprland::currentShader(currentWasSet, current, &readError)) {
            if (error) *error = QStringLiteral("could not query decoration:screen_shader before restore: %1").arg(readError);
            return false;
        }
        // Leave a shader the user selected (for example with hyprshade) alone.
        if (!currentWasSet || !hyprland::isLumenShaderPath(m_dataDir, current)) {
            QFile::remove(m_statePath);
            m_active = Active::None;
            return true;
        }
        QString original;
        const bool validState = readState(m_statePath, original);
        if (!validState) original.clear();
        QString applyError;
        if (!hyprland::setShader(original, &applyError)) {
            if (error) *error = QStringLiteral("could not restore the previous Hyprland screen shader: %1").arg(applyError);
            return false;
        }
        QFile::remove(m_statePath);
        m_active = Active::None;
        return true;
    }

    bool wasSet = false;
    QString original;
    QString readError;
    if (!hyprland::currentShader(wasSet, original, &readError)) {
        if (error) *error = QStringLiteral("could not read decoration:screen_shader from Hyprland: %1").arg(readError);
        return false;
    }
    if (wasSet && hyprland::normalizedShaderValue(original) == hyprland::normalizedShaderValue(m_shaderPath)) {
        m_active = Active::Hyprland;
        return true;
    }
    if (!ensureDirectory(QFileInfo(m_shaderPath).absolutePath())) {
        if (error) *error = QStringLiteral("could not create the Lumen data directory");
        return false;
    }
    {
        QSaveFile shaderFile(m_shaderPath);
        if (!shaderFile.open(QIODevice::WriteOnly)) {
            if (error) *error = QStringLiteral("could not write %1").arg(m_shaderPath);
            return false;
        }
        const QByteArray bytes(kGrayscaleShader);
        if (shaderFile.write(bytes) != bytes.size() || !shaderFile.commit()) {
            if (error) *error = QStringLiteral("could not write %1").arg(m_shaderPath);
            return false;
        }
    }
    const QString savedOriginal = wasSet ? original : QString();
    if (!writeState(m_statePath, savedOriginal)) {
        if (error) *error = QStringLiteral("could not save the previous screen shader for crash recovery");
        return false;
    }
    QString applyError;
    if (!hyprland::setShader(m_shaderPath, &applyError)) {
        // Roll back to whatever was active before the failed attempt.
        QString rollbackError;
        hyprland::setShader(savedOriginal, &rollbackError);
        QFile::remove(m_statePath);
        if (error) *error = QStringLiteral("Hyprland rejected the grayscale shader: %1").arg(applyError);
        return false;
    }
    m_active = Active::Hyprland;
    return true;
}

GrayscaleController::KWinResult GrayscaleController::setKWin(bool on)
{
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return KWinResult::Unavailable;
    auto callEffects = [&](const QString &method, const QString &argument) {
        QDBusMessage message = QDBusMessage::createMethodCall(
            QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"), QStringLiteral("org.kde.kwin.Effects"), method);
        message << argument;
        return bus.call(message, QDBus::Block, 1500);
    };
    auto callBool = [&](const QString &method, const QString &argument, bool &result) -> bool {
        const QDBusMessage reply = callEffects(method, argument);
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) return false;
        result = reply.arguments().constFirst().toBool();
        return true;
    };
    if (!on) {
        if (m_active != Active::KWin) return KWinResult::Unavailable;
        if (m_kwinPreexisting) {
            m_active = Active::None;
            return KWinResult::AlreadyLoaded;
        }
        // org.kde.kwin.Effects.unloadEffect returns void, not bool.
        const QDBusMessage reply = callEffects(QStringLiteral("unloadEffect"), QStringLiteral("grayscale"));
        const bool ok = reply.type() == QDBusMessage::ReplyMessage;
        m_active = Active::None;
        return ok ? KWinResult::Loaded : KWinResult::Failed;
    }
    bool loaded = false;
    if (!callBool(QStringLiteral("isEffectLoaded"), QStringLiteral("grayscale"), loaded)) {
        return KWinResult::Unavailable;
    }
    if (loaded) {
        m_kwinPreexisting = true;
        m_active = Active::KWin;
        return KWinResult::AlreadyLoaded;
    }
    bool result = false;
    const bool ok = callBool(QStringLiteral("loadEffect"), QStringLiteral("grayscale"), result);
    if (ok && result) {
        m_kwinPreexisting = false;
        m_active = Active::KWin;
        return KWinResult::Loaded;
    }
    return KWinResult::Failed;
}

bool GrayscaleController::set(bool on, QString *error)
{
    if (error) error->clear();
    if (on) {
        if (m_active != Active::None) return true;
        if (setupHyprland()) return setHyprland(true, error);
        const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP").toUpper();
        if (desktop.contains(QStringLiteral("KDE"))) {
            const KWinResult result = setKWin(true);
            if (result == KWinResult::Loaded || result == KWinResult::AlreadyLoaded) return true;
            if (result == KWinResult::Failed) {
                if (error) *error = QStringLiteral("KWin refused to load its grayscale effect");
                return false;
            }
        }
        if (error) *error = QStringLiteral("system grayscale is not available on this desktop (E-Paper still applies its neutral transfer table)");
        return false;
    }
    if (m_active == Active::Hyprland) return setHyprland(false, error);
    if (m_active == Active::KWin) {
        const KWinResult result = setKWin(false);
        if (result == KWinResult::Failed) {
            if (error) *error = QStringLiteral("KWin refused to unload its grayscale effect");
            return false;
        }
    }
    return true;
}

} // namespace lumen
