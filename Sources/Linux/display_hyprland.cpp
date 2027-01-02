#include "display_hyprland.h"

#include "hyprland_shader.h"
#include "lumen_paths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringList>

#include <algorithm>

namespace lumen {

namespace {

QString lutDeclaration(const QString &name, const std::array<float, 256> &values)
{
    QString out = QStringLiteral("const float %1[256] = float[256](\n").arg(name);
    for (int i = 0; i < 256; ++i) {
        if (i % 8 == 0) out += QStringLiteral("    ");
        out += QString::number(std::clamp(static_cast<double>(values[static_cast<size_t>(i)]), 0.0, 1.0), 'f', 6);
        if (i != 255) out += QStringLiteral(", ");
        if (i % 8 == 7) out += QLatin1Char('\n');
    }
    out += QStringLiteral(");\n");
    return out;
}

QString buildFilterShader(const TransferTable &table, bool grayscale)
{
    QString shader;
    shader.reserve(12000);
    shader += QStringLiteral(
        "#version 300 es\n"
        "precision highp float;\n"
        "in vec2 v_texcoord;\n"
        "layout(location = 0) out vec4 fragColor;\n"
        "uniform sampler2D tex;\n\n");
    shader += lutDeclaration(QStringLiteral("lutR"), table.red);
    shader += lutDeclaration(QStringLiteral("lutG"), table.green);
    shader += lutDeclaration(QStringLiteral("lutB"), table.blue);
    shader += QStringLiteral(
        "\nvoid main() {\n"
        "    vec4 c = texture(tex, v_texcoord);\n"
        "    vec3 v = clamp(c.rgb, 0.0, 1.0);\n"
        "    int ir = int(v.r * 255.0 + 0.5);\n"
        "    int ig = int(v.g * 255.0 + 0.5);\n"
        "    int ib = int(v.b * 255.0 + 0.5);\n"
        "    vec3 filtered = vec3(lutR[ir], lutG[ig], lutB[ib]);\n");
    if (grayscale) {
        shader += QStringLiteral(
            "    filtered = vec3(dot(filtered, vec3(0.2126, 0.7152, 0.0722)));\n");
    }
    shader += QStringLiteral(
        "    fragColor = vec4(filtered, c.a);\n"
        "}\n");
    return shader;
}

bool writeState(const QString &path, const QString &original)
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

bool readState(const QString &path, QString &original)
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

} // namespace

HyprlandShaderBackend::HyprlandShaderBackend(QString dataDir)
    : m_dataDir(dataDir.isEmpty() ? lumen::dataDir() : std::move(dataDir))
    , m_statePath(QDir(m_dataDir).filePath(QStringLiteral("original_hypr_shader.json")))
    , m_shaderDir(QDir(m_dataDir).filePath(QStringLiteral("shaders")))
{
}

HyprlandShaderBackend::~HyprlandShaderBackend()
{
    if (m_applied) restore(nullptr);
}

QString HyprlandShaderBackend::id() const
{
    return QStringLiteral("hyprland-shader");
}

QString HyprlandShaderBackend::description() const
{
    if (!m_availableChecked) isAvailable();
    return m_description;
}

bool HyprlandShaderBackend::isAvailable() const
{
    if (m_availableChecked) return m_available;
    m_availableChecked = true;
    m_available = false;
    if (!hyprland::sessionAvailable()) {
        m_description = QStringLiteral("not a Hyprland session or hyprctl is not in PATH");
        return false;
    }
    bool wasSet = false;
    QString current;
    QString error;
    if (!hyprland::currentShader(wasSet, current, &error)) {
        m_description = QStringLiteral("could not query decoration:screen_shader (%1)").arg(error);
        return false;
    }
    m_available = true;
    m_description = QStringLiteral("Hyprland decoration:screen_shader fallback");
    return true;
}

QVector<DisplayOutput> HyprlandShaderBackend::outputs() const
{
    // screen_shader applies to every output at once.
    return {DisplayOutput{QStringLiteral("screen"), 0}};
}

bool HyprlandShaderBackend::isOwnShader(const QString &path) const
{
    return hyprland::isLumenShaderPath(m_dataDir, path);
}

void HyprlandShaderBackend::cleanupFilterShaders() const
{
    QDir dir(m_shaderDir);
    if (!dir.exists()) return;
    const QFileInfoList files = dir.entryInfoList(QStringList{QStringLiteral("lumen-*.glsl")}, QDir::Files);
    for (const QFileInfo &info : files) QFile::remove(info.absoluteFilePath());
}

bool HyprlandShaderBackend::recoverOriginals(QString *error)
{
    if (error) error->clear();
    if (!QFileInfo::exists(m_statePath)) return true;
    if (!isAvailable()) {
        QFile::remove(m_statePath);
        return true;
    }
    QString original;
    const bool validState = readState(m_statePath, original);
    bool wasSet = false;
    QString current;
    if (!validState || !hyprland::currentShader(wasSet, current, error)) {
        QFile::remove(m_statePath);
        return false;
    }
    // Only undo a shader Lumen wrote. If the user changed it after a crash,
    // keep theirs and drop our stale recovery record.
    if (!isOwnShader(current)) {
        QFile::remove(m_statePath);
        return true;
    }
    QString applyError;
    if (!hyprland::setShader(original, &applyError)) {
        if (error) *error = QStringLiteral("could not restore the previous Hyprland screen shader: %1").arg(applyError);
        return false;
    }
    QFile::remove(m_statePath);
    cleanupFilterShaders();
    return true;
}

QString HyprlandShaderBackend::writeShaderFile(const QString &source, QString *error) const
{
    if (!ensureDirectory(m_shaderDir)) {
        if (error) *error = QStringLiteral("could not create %1").arg(m_shaderDir);
        return {};
    }
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha256).toHex().left(12));
    const QString path = QDir(m_shaderDir).filePath(QStringLiteral("lumen-filter-%1.glsl").arg(hash));
    if (QFileInfo::exists(path) && QFileInfo(path).size() == source.toUtf8().size()) return path;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("could not write %1").arg(path);
        return {};
    }
    const QByteArray bytes = source.toUtf8();
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        if (error) *error = QStringLiteral("could not write %1").arg(path);
        return {};
    }
    return path;
}

bool HyprlandShaderBackend::apply(const TransferTable &table, QString *error, bool grayscale)
{
    if (error) error->clear();
    if (!isAvailable()) {
        if (error) *error = description();
        return false;
    }
    const QString source = buildFilterShader(table, grayscale);
    QString fileError;
    const QString shaderPath = writeShaderFile(source, &fileError);
    if (shaderPath.isEmpty()) {
        if (error) *error = fileError;
        return false;
    }

    if (m_applied && m_activeShaderPath == shaderPath) {
        bool wasSet = false;
        QString current;
        if (hyprland::currentShader(wasSet, current, error) && current == shaderPath) return true;
    }

    const bool freshState = !QFileInfo::exists(m_statePath);
    QString original;
    bool haveOriginal = false;
    if (freshState) {
        bool wasSet = false;
        QString current;
        if (!hyprland::currentShader(wasSet, current, error)) return false;
        // A stale shader of our own is not a real user shader to restore.
        original = isOwnShader(current) ? QString() : current;
        if (!writeState(m_statePath, original)) {
            if (error) *error = QStringLiteral("could not save the previous screen shader for crash recovery");
            return false;
        }
        haveOriginal = true;
    } else if (!readState(m_statePath, original)) {
        // A damaged recovery record should not block filtering; treat the
        // previous shader as unset and replace the record.
        bool wasSet = false;
        QString current;
        if (!hyprland::currentShader(wasSet, current, error)) return false;
        original = isOwnShader(current) ? QString() : current;
        if (!writeState(m_statePath, original)) {
            if (error) *error = QStringLiteral("could not save the previous screen shader for crash recovery");
            return false;
        }
        haveOriginal = true;
    }

    QString setError;
    if (!hyprland::setShader(shaderPath, &setError)) {
        // Roll back to the previous shader (or the user's original on first apply).
        if (!m_activeShaderPath.isEmpty() && m_applied) {
            QString rollbackError;
            hyprland::setShader(m_activeShaderPath, &rollbackError);
        } else if (freshState || haveOriginal) {
            QString rollbackError;
            hyprland::setShader(original, &rollbackError);
            QFile::remove(m_statePath);
        }
        if (error) *error = QStringLiteral("Hyprland rejected the filter shader: %1").arg(setError);
        return false;
    }

    if (!m_activeShaderPath.isEmpty() && m_activeShaderPath != shaderPath) {
        QFile::remove(m_activeShaderPath);
    }
    m_activeShaderPath = shaderPath;
    m_applied = true;
    return true;
}

bool HyprlandShaderBackend::restore(QString *error)
{
    if (error) error->clear();
    QString original;
    const bool hadState = QFileInfo::exists(m_statePath);
    if (hadState && !readState(m_statePath, original)) original.clear();
    if (!hadState && !m_applied) return true;
    QString setError;
    if (!isAvailable()) {
        if (error) *error = description();
        return false;
    }
    bool wasSet = false;
    QString current;
    QString readError;
    if (!hyprland::currentShader(wasSet, current, &readError)) {
        if (error) *error = QStringLiteral("could not query decoration:screen_shader before restore: %1").arg(readError);
        return false;
    }
    // The user may have switched to another shader (or cleared it) while
    // Lumen was running. Never overwrite their choice with our saved path.
    if (!wasSet || !isOwnShader(current)) {
        QFile::remove(m_statePath);
        cleanupFilterShaders();
        m_activeShaderPath.clear();
        m_applied = false;
        return true;
    }
    if (!hyprland::setShader(original, &setError)) {
        if (error) *error = QStringLiteral("could not restore the previous Hyprland screen shader: %1").arg(setError);
        return false;
    }
    QFile::remove(m_statePath);
    cleanupFilterShaders();
    m_activeShaderPath.clear();
    m_applied = false;
    return true;
}

} // namespace lumen
