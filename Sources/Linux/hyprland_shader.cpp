#include "hyprland_shader.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

namespace lumen::hyprland {

namespace {

bool findHyprctl(QString &path)
{
    path = QStandardPaths::findExecutable(QStringLiteral("hyprctl"));
    return !path.isEmpty();
}

} // namespace

bool sessionAvailable()
{
    if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE")) return false;
    QString path;
    return findHyprctl(path);
}

bool runHyprctl(const QStringList &arguments, QString &standardOut, QString *error)
{
    QString executable;
    if (!findHyprctl(executable)) {
        if (error) *error = QStringLiteral("hyprctl was not found in PATH");
        return false;
    }
    QProcess process;
    process.start(executable, arguments);
    if (!process.waitForStarted(1500)) {
        if (error) *error = QStringLiteral("could not start hyprctl: %1").arg(process.errorString());
        return false;
    }
    if (!process.waitForFinished(3000)) {
        process.kill();
        process.waitForFinished(500);
        if (error) *error = QStringLiteral("hyprctl timed out");
        return false;
    }
    standardOut = QString::fromUtf8(process.readAllStandardOutput());
    const QString standardErr = QString::fromUtf8(process.readAllStandardError());
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (error) {
            QString detail = standardErr.trimmed();
            if (detail.isEmpty()) detail = standardOut.trimmed();
            if (detail.isEmpty()) detail = QStringLiteral("exit code %1").arg(process.exitCode());
            *error = QStringLiteral("hyprctl %1 failed: %2").arg(arguments.value(0), detail);
        }
        return false;
    }
    return true;
}

QString normalizedShaderValue(const QString &raw)
{
    QString value = raw.trimmed();
    if (value == QLatin1String("[[EMPTY]]") || value == QLatin1String("undefined")) return {};
    if (value.size() >= 2) {
        const QChar first = value.front();
        const QChar last = value.back();
        if ((first == QLatin1Char('"') && last == QLatin1Char('"'))
            || (first == QLatin1Char('\'') && last == QLatin1Char('\''))) {
            value = value.mid(1, value.size() - 2);
        }
    }
    return value;
}

bool currentShader(bool &wasSet, QString &normalizedPath, QString *error)
{
    wasSet = false;
    normalizedPath.clear();
    QString output;
    if (!runHyprctl({QStringLiteral("-j"), QStringLiteral("getoption"), QStringLiteral("decoration:screen_shader")},
                    output, error)) {
        return false;
    }
    const QJsonDocument document = QJsonDocument::fromJson(output.toUtf8());
    if (document.isObject()) {
        const QJsonObject object = document.object();
        const QString raw = object.value(QStringLiteral("str")).toString(object.value(QStringLiteral("custom")).toString());
        normalizedPath = normalizedShaderValue(raw);
        wasSet = !normalizedPath.isEmpty();
        return true;
    }
    // Older hyprctl releases print plain text instead of JSON.
    normalizedPath = normalizedShaderValue(output);
    wasSet = !normalizedPath.isEmpty();
    return true;
}

QString luaString(const QString &value)
{
    QString escaped;
    escaped.reserve(value.size() + 8);
    for (const QChar character : value) {
        switch (character.unicode()) {
        case '\\': escaped += QStringLiteral("\\\\"); break;
        case '"': escaped += QStringLiteral("\\\""); break;
        case '\n': escaped += QStringLiteral("\\n"); break;
        case '\r': escaped += QStringLiteral("\\r"); break;
        case '\t': escaped += QStringLiteral("\\t"); break;
        default: escaped += character; break;
        }
    }
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

bool isLumenShaderPath(const QString &dataDir, const QString &normalizedPath)
{
    const QString normalized = normalizedShaderValue(normalizedPath);
    if (normalized.isEmpty()) return false;
    const QFileInfo info(normalized);
    const QString shaderDir = QDir(QDir(dataDir).filePath(QStringLiteral("shaders"))).absolutePath();
    return info.absoluteFilePath().startsWith(shaderDir + QLatin1Char('/'))
        && info.fileName().startsWith(QStringLiteral("lumen-"));
}

QString keywordValue(const QString &normalizedPath)
{
    if (normalizedPath.isEmpty()) return QStringLiteral("[[EMPTY]]");
    if (normalizedPath.contains(QLatin1Char(' ')) || normalizedPath.contains(QLatin1Char('\t'))) {
        return QLatin1Char('"') + normalizedPath + QLatin1Char('"');
    }
    return normalizedPath;
}

bool setShader(const QString &normalizedPath, QString *error)
{
    if (error) error->clear();
    QString evalOutput;
    QString evalError;
    const QString lua = QStringLiteral("hl.config({ decoration = { screen_shader = %1 } })")
                            .arg(luaString(normalizedPath));
    const bool evalRan = runHyprctl({QStringLiteral("eval"), lua}, evalOutput, &evalError);
    if (evalRan && evalOutput.trimmed() == QLatin1String("ok")) {
        bool wasSet = false;
        QString current;
        QString checkError;
        if (currentShader(wasSet, current, &checkError) && normalizedShaderValue(current) == normalizedPath) {
            return true;
        }
        if (error) {
            *error = QStringLiteral("Hyprland did not apply decoration:screen_shader (%1)")
                         .arg(checkError.isEmpty() ? QStringLiteral("value did not stick") : checkError);
        }
        return false;
    }

    // Older Hyprland (pre-Lua config) used `hyprctl keyword`. It prints
    // "unknown request" with exit code 0 when the command is not recognised,
    // so verify with getoption below instead of trusting the exit code.
    QString keywordOutput;
    QString keywordError;
    const bool keywordRan = runHyprctl({QStringLiteral("keyword"), QStringLiteral("decoration:screen_shader"),
                                        keywordValue(normalizedPath)},
                                       keywordOutput, &keywordError);
    if (keywordRan) {
        bool wasSet = false;
        QString current;
        QString checkError;
        if (currentShader(wasSet, current, &checkError) && normalizedShaderValue(current) == normalizedPath) {
            return true;
        }
    }

    if (error) {
        QStringList details;
        if (!evalRan && !evalError.isEmpty()) details << evalError;
        else if (evalRan && !evalOutput.trimmed().isEmpty()) details << QStringLiteral("eval: %1").arg(evalOutput.trimmed());
        if (!keywordRan && !keywordError.isEmpty()) details << keywordError;
        else if (keywordRan && !keywordOutput.trimmed().isEmpty()) details << QStringLiteral("keyword: %1").arg(keywordOutput.trimmed());
        *error = details.isEmpty() ? QStringLiteral("Hyprland rejected decoration:screen_shader")
                                   : details.join(QStringLiteral("; "));
    }
    return false;
}

} // namespace lumen::hyprland
