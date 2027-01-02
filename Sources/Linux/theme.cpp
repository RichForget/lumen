#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <functional>

namespace lumen {

namespace {

// Without Omarchy: a dark surface and Omarchy's fallback yellow.
const QHash<QString, QColor> &fallbackColors()
{
    static const QHash<QString, QColor> colors{
        {QStringLiteral("accent"), QColor("#FFD60A")},
        {QStringLiteral("background"), QColor("#0e0e10")},
        {QStringLiteral("foreground"), QColor("#e6e6e9")},
        {QStringLiteral("selection"), QColor("#3a3a40")},
        {QStringLiteral("muted"), QColor("#5c5c66")},
        {QStringLiteral("red"), QColor("#f7768e")},
        {QStringLiteral("green"), QColor("#9ece6a")},
        {QStringLiteral("yellow"), QColor("#e0af68")},
        {QStringLiteral("orange"), QColor("#ff9e64")},
        {QStringLiteral("blue"), QColor("#7aa2f7")},
        {QStringLiteral("magenta"), QColor("#bb9af7")},
        {QStringLiteral("cyan"), QColor("#7dcfff")},
    };
    return colors;
}

// Older and hand-made themes name some colors differently. Each key takes the
// first of its other names the theme has, in the order omarchy-theme-color
// (Omarchy's full resolver) tries them.
const QList<QStringList> &aliases()
{
    static const QList<QStringList> aliases{
        {QStringLiteral("background"), QStringLiteral("bg"), QStringLiteral("color0")},
        {QStringLiteral("foreground"), QStringLiteral("fg"), QStringLiteral("color7")},
        {QStringLiteral("red"), QStringLiteral("color1")},
        {QStringLiteral("green"), QStringLiteral("color2")},
        {QStringLiteral("yellow"), QStringLiteral("color3")},
        {QStringLiteral("blue"), QStringLiteral("color4")},
        {QStringLiteral("magenta"), QStringLiteral("color5"), QStringLiteral("purple")},
        {QStringLiteral("cyan"), QStringLiteral("color6")},
        {QStringLiteral("muted"), QStringLiteral("color8"), QStringLiteral("dark_foreground")},
        {QStringLiteral("selection"), QStringLiteral("selection_background"), QStringLiteral("color8"), QStringLiteral("background")},
        {QStringLiteral("orange"), QStringLiteral("yellow")},
    };
    return aliases;
}

double luminance(const QColor &color)
{
    auto linear = [](double value) {
        return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

QColor withAlpha(QColor color, double alpha)
{
    const double clamped = std::clamp(alpha, 0.0, 1.0);
    color.setAlphaF(static_cast<float>(std::clamp(color.alphaF() * clamped, 0.0, 1.0)));
    return color;
}

QColor opaqueOver(const QColor &top, const QColor &bottom)
{
    const double alpha = top.alphaF();
    const double baseAlpha = bottom.alphaF();
    const double outAlpha = alpha + baseAlpha * (1.0 - alpha);
    if (outAlpha <= 0.0) return QColor(0, 0, 0, 0);
    auto blend = [&](double fg, double bg) {
        return (fg * alpha + bg * baseAlpha * (1.0 - alpha)) / outAlpha;
    };
    return QColor::fromRgbF(static_cast<float>(blend(top.redF(), bottom.redF())),
                            static_cast<float>(blend(top.greenF(), bottom.greenF())),
                            static_cast<float>(blend(top.blueF(), bottom.blueF())),
                            static_cast<float>(outAlpha));
}

QString cssColor(const QColor &color)
{
    if (color.alpha() == 255) return color.name(QColor::HexRgb);
    return QStringLiteral("rgba(%1, %2, %3, %4)").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

QString stripTomlComment(const QString &line)
{
    bool single = false;
    bool doubleQuoted = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar character = line.at(i);
        if (character == QLatin1Char('\'') && !doubleQuoted) single = !single;
        else if (character == QLatin1Char('"') && !single) doubleQuoted = !doubleQuoted;
        else if (character == QLatin1Char('#') && !single && !doubleQuoted && (i == 0 || line.at(i - 1).isSpace())) {
            return line.left(i).trimmed();
        }
    }
    return line.trimmed();
}

QString firstToken(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) return {};
    if (trimmed.startsWith(QLatin1String("rgb(")) || trimmed.startsWith(QLatin1String("rgba("))) {
        return trimmed;
    }
    if (trimmed.startsWith(QLatin1String("bevel(")) && trimmed.endsWith(QLatin1Char(')'))) {
        const QString inner = trimmed.mid(6, trimmed.size() - 7).trimmed();
        const QStringList tokens = inner.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        return tokens.isEmpty() ? QString() : tokens.constLast();
    }
    const QStringList tokens = trimmed.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    return tokens.isEmpty() ? QString() : tokens.constFirst();
}

QString unquote(QString value)
{
    value = value.trimmed();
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

} // namespace

Theme::Theme(const QString &directory, QObject *parent, const QString &hyprctl, const QString &hyprlandEvents)
    : QObject(parent)
    , m_directory(directory.isEmpty() ? QDir::homePath() + QStringLiteral("/.local/state/omarchy/current") : directory)
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &Theme::reload);

    // Corners follow Hyprland's effective rounding, which themes and personal
    // overrides can both set, so ask hyprctl rather than reading its config.
    const bool hyprland = directory.isEmpty() && !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE");
    m_hyprctl = !hyprctl.isEmpty() ? hyprctl : (hyprland ? QStandardPaths::findExecutable(QStringLiteral("hyprctl")) : QString());
    m_roundingTimeout.setSingleShot(true);
    m_roundingTimeout.setInterval(500);
    connect(&m_roundingTimeout, &QTimer::timeout, &m_roundingProcess, &QProcess::kill);
    connect(&m_roundingProcess, &QProcess::errorOccurred, this, [this] { m_roundingTimeout.stop(); });
    connect(&m_roundingProcess, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        m_roundingTimeout.stop();
        const auto value = QJsonDocument::fromJson(m_roundingProcess.readAllStandardOutput()).object().value(QStringLiteral("int"));
        if (code == 0 && status == QProcess::NormalExit && value.isDouble() && value.toInt(-1) >= 0
            && value.toInt() != m_radius) {
            m_radius = value.toInt();
            emit changed();
        }
        if (m_roundingAgain) {
            m_roundingAgain = false;
            refreshRounding();
        }
    });

    // Hyprland announces a reload on its event socket once the new values are
    // in effect, so ask again then rather than polling.
    const QString events = !hyprlandEvents.isEmpty()
        ? hyprlandEvents
        : (hyprland ? qEnvironmentVariable("XDG_RUNTIME_DIR") + QStringLiteral("/hypr/")
                              + qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE")
                              + QStringLiteral("/.socket2.sock")
                    : QString());
    connect(&m_events, &QLocalSocket::readyRead, this, [this] {
        while (m_events.canReadLine()) {
            if (m_events.readLine().startsWith("configreloaded>>")) refreshRounding();
        }
    });
    connect(&m_events, &QLocalSocket::connected, this, [this] {
        m_reconnect.setInterval(1000);
        refreshRounding();
    });
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(1000);
    connect(&m_events, &QLocalSocket::disconnected, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_events, &QLocalSocket::errorOccurred, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_reconnect, &QTimer::timeout, this, [this, events] {
        m_reconnect.setInterval(std::min(m_reconnect.interval() * 2, 60000));
        m_events.abort();
        m_events.connectToServer(events, QIODevice::ReadOnly);
    });
    if (!events.isEmpty()) m_events.connectToServer(events, QIODevice::ReadOnly);
    refreshRounding();
    reload();
}

Theme::~Theme()
{
    m_events.disconnect();
    m_roundingProcess.disconnect();
    if (m_roundingProcess.state() != QProcess::NotRunning) {
        m_roundingProcess.kill();
        m_roundingProcess.waitForFinished(1000);
    }
}

void Theme::refreshRounding()
{
    if (m_hyprctl.isEmpty()) return;
    if (m_roundingProcess.state() != QProcess::NotRunning) {
        m_roundingAgain = true;
        return;
    }
    m_roundingProcess.start(m_hyprctl, {QStringLiteral("-j"), QStringLiteral("getoption"), QStringLiteral("decoration:rounding")});
    m_roundingTimeout.start();
}

Theme::Palette Theme::readThemeColors(const QString &path)
{
    Palette palette;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return palette;
    static const QRegularExpression entry(
        QStringLiteral(R"re(^\s*([a-z0-9_]+)\s*=\s*(["']?)(#[0-9a-fA-F]{6}|light|dark)\2\s*(#.*)?$)re"));
    QHash<QString, QString> modes;
    while (!file.atEnd()) {
        const auto match = entry.match(QString::fromUtf8(file.readLine()).trimmed());
        if (!match.hasMatch()) continue;
        const QString key = match.captured(1);
        const QString value = match.captured(3);
        if (value.startsWith(QLatin1Char('#'))) palette.colors.insert(key, QColor(value));
        else modes.insert(key, value);
    }
    for (const QStringList &names : aliases()) {
        for (const QString &name : names.mid(1)) {
            if (!palette.colors.contains(names.first()) && palette.colors.contains(name)) {
                palette.colors.insert(names.first(), palette.colors.value(name));
            }
        }
    }
    QString mode = modes.value(QStringLiteral("mode"), modes.value(QStringLiteral("theme_type")));
    if (mode.isEmpty() && QFileInfo::exists(QFileInfo(path).absolutePath() + QStringLiteral("/light.mode"))) {
        mode = QStringLiteral("light");
    }
    if (mode.isEmpty() && palette.colors.contains(QStringLiteral("background"))) {
        const QColor background = palette.colors.value(QStringLiteral("background"));
        mode = background.red() + background.green() + background.blue() > 382 ? QStringLiteral("light") : QStringLiteral("dark");
    }
    palette.light = mode == QLatin1String("light");
    return palette;
}

QHash<QString, QString> Theme::readShellValues(const QString &path)
{
    QHash<QString, QString> values;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return values;
    QString section;
    while (!file.atEnd()) {
        QString line = stripTomlComment(QString::fromUtf8(file.readLine()));
        if (line.isEmpty()) continue;
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            section = line.mid(1, line.size() - 2).trimmed();
            continue;
        }
        const int equals = line.indexOf(QLatin1Char('='));
        if (equals <= 0) continue;
        QString key = line.left(equals).trimmed();
        QString value = line.mid(equals + 1).trimmed();
        if (key.isEmpty() || value.isEmpty()) continue;
        value = unquote(value);
        if (!section.isEmpty()) key = section + QLatin1Char('.') + key;
        values.insert(key, value);
    }
    return values;
}

QColor Theme::color(const QString &key) const
{
    if (const auto it = m_colors.constFind(key); it != m_colors.constEnd()) return *it;
    return fallbackColors().value(key, fallbackColors().value(QStringLiteral("foreground")));
}

QVariantMap Theme::colors() const
{
    QVariantMap result;
    for (auto it = fallbackColors().begin(); it != fallbackColors().end(); ++it) result.insert(it.key(), it.value());
    for (auto it = m_colors.begin(); it != m_colors.end(); ++it) result.insert(it.key(), it.value());
    return result;
}

QColor Theme::accentForeground() const
{
    return luminance(accent()) > 0.179 ? QColor(Qt::black) : QColor(Qt::white);
}

void Theme::reload()
{
    const QStringList paths = m_watcher.files() + m_watcher.directories();
    if (!paths.isEmpty()) m_watcher.removePaths(paths);

    // A theme switch replaces symlinks and files, so watch the parents too and
    // re-arm after every change. Watching the nearest existing ancestor means
    // installing Omarchy later works without restarting the app.
    QString ancestor = m_directory;
    while (!QFileInfo::exists(ancestor) && ancestor != QStringLiteral("/")) {
        ancestor = QFileInfo(ancestor).absolutePath();
    }
    QStringList candidates{ancestor, QFileInfo(ancestor).absolutePath(), m_directory,
                           m_directory + QStringLiteral("/theme"), m_directory + QStringLiteral("/theme/colors.toml"),
                           m_directory + QStringLiteral("/theme/shell.toml")};
    candidates.removeDuplicates();
    for (const QString &path : candidates) {
        if (QFileInfo::exists(path)) m_watcher.addPath(path);
    }

    const Palette palette = readThemeColors(m_directory + QStringLiteral("/theme/colors.toml"));
    const bool light = palette.colors.isEmpty() ? false : palette.light;
    const QHash<QString, QString> shell = readShellValues(m_directory + QStringLiteral("/theme/shell.toml"));
    if (palette.colors != m_colors || light != m_light || shell != m_shell) {
        m_colors = palette.colors;
        m_light = light;
        m_shell = shell;
        emit changed();
    }
}

QString Theme::shellValue(const QString &key) const
{
    return m_shell.value(key);
}

bool Theme::hasShellValue(const QString &key) const
{
    return m_shell.contains(key);
}

double Theme::shellNumber(const QString &key, double fallback) const
{
    const QString value = firstToken(shellValue(key));
    if (value.isEmpty()) return fallback;
    bool ok = false;
    double parsed = value.toDouble(&ok);
    if (!ok && value.endsWith(QLatin1Char('%'))) {
        parsed = value.left(value.size() - 1).toDouble(&ok) / 100.0;
    }
    return ok && std::isfinite(parsed) ? parsed : fallback;
}

int Theme::shellInt(const QString &key, int fallback) const
{
    const QString value = firstToken(shellValue(key));
    if (value.isEmpty()) return fallback;
    bool ok = false;
    const int parsed = value.toInt(&ok);
    return ok ? parsed : fallback;
}

QColor Theme::shellColor(const QString &key, const QColor &fallback) const
{
    const QString raw = shellValue(key);
    if (raw.isEmpty()) return fallback;

    std::function<QColor(const QString &, int)> resolve = [&](const QString &value, int depth) -> QColor {
        if (depth > 8) return fallback;
        QString token = unquote(firstToken(value));
        if (token.isEmpty()) return fallback;
        const QString lower = token.toLower();
        if (lower == QLatin1String("foreground") || lower == QLatin1String("text")) return foreground();
        if (lower == QLatin1String("accent")) return accent();
        if (lower == QLatin1String("background")) return background();
        if (lower == QLatin1String("muted")) return muted();
        if (lower == QLatin1String("urgent")) return color(QStringLiteral("red"));
        if (lower == QLatin1String("warning")) return color(QStringLiteral("yellow"));
        if (lower == QLatin1String("transparent")) return Qt::transparent;
        if (token.startsWith(QLatin1Char('#'))) {
            const QColor parsed(token);
            return parsed.isValid() ? parsed : fallback;
        }
        if (lower.startsWith(QLatin1String("rgb(")) || lower.startsWith(QLatin1String("rgba("))) {
            const int open = token.indexOf(QLatin1Char('('));
            const int close = token.lastIndexOf(QLatin1Char(')'));
            if (open >= 0 && close > open) {
                const QStringList parts = token.mid(open + 1, close - open - 1).split(QLatin1Char(','));
                if (parts.size() >= 3) {
                    bool ok = true;
                    int channels[3] = {0, 0, 0};
                    for (int i = 0; i < 3; ++i) {
                        QString part = parts.at(i).trimmed();
                        if (part.endsWith(QLatin1Char('%'))) {
                            channels[i] = qRound(part.left(part.size() - 1).toDouble(&ok) * 2.55);
                        } else {
                            channels[i] = qRound(part.toDouble(&ok));
                        }
                        if (!ok) return fallback;
                    }
                    double alpha = 1.0;
                    if (parts.size() >= 4) {
                        QString part = parts.at(3).trimmed();
                        bool alphaOk = false;
                        if (part.endsWith(QLatin1Char('%'))) {
                            alpha = part.left(part.size() - 1).toDouble(&alphaOk) / 100.0;
                        } else {
                            double parsed = part.toDouble(&alphaOk);
                            if (parsed > 1.0) parsed /= 255.0;
                            alpha = parsed;
                        }
                        if (!alphaOk) return fallback;
                    }
                    return QColor(std::clamp(channels[0], 0, 255), std::clamp(channels[1], 0, 255),
                                  std::clamp(channels[2], 0, 255),
                                  static_cast<int>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0)));
                }
            }
            return fallback;
        }
        if (hasShellValue(token) && token != key) {
            return resolve(shellValue(token), depth + 1);
        }
        const QColor named(token);
        return named.isValid() ? named : fallback;
    };
    return resolve(raw, 0);
}

QColor Theme::menuBackground() const
{
    return withAlpha(shellColor(QStringLiteral("menu.background"), background()),
                     shellNumber(QStringLiteral("menu.background-alpha"), 1.0));
}

QColor Theme::menuText() const
{
    return shellColor(QStringLiteral("menu.text"), foreground());
}

QColor Theme::menuBorder() const
{
    if (!hasShellValue(QStringLiteral("menu.border"))) return selection();
    return withAlpha(shellColor(QStringLiteral("menu.border"), foreground()),
                     shellNumber(QStringLiteral("menu.border-alpha"), 1.0));
}

QColor Theme::menuSelectedBackground() const
{
    if (!hasShellValue(QStringLiteral("menu.selected-background"))) return selection();
    return withAlpha(shellColor(QStringLiteral("menu.selected-background"), foreground()),
                     shellNumber(QStringLiteral("menu.selected-background-alpha"), 1.0));
}

QColor Theme::menuSelectedText() const
{
    return shellColor(QStringLiteral("menu.selected-text"), accent());
}

QColor Theme::menuSelectedBorder() const
{
    if (!hasShellValue(QStringLiteral("menu.selected-border"))) return menuBorder();
    return withAlpha(shellColor(QStringLiteral("menu.selected-border"), foreground()),
                     shellNumber(QStringLiteral("menu.selected-border-alpha"), 1.0));
}

int Theme::borderWidth() const
{
    const int menuWidth = shellInt(QStringLiteral("menu.border-width"), -1);
    if (menuWidth >= 0) return std::clamp(menuWidth, 0, 8);
    return std::clamp(shellInt(QStringLiteral("popups.border-width"), 1), 0, 8);
}

int Theme::baseFontSize() const
{
    return std::clamp(shellInt(QStringLiteral("font.base-size"), 12), 8, 32);
}

double Theme::spacingScale() const
{
    double scale = shellNumber(QStringLiteral("spacing.scale"), 1.0);
    const QString withFont = shellValue(QStringLiteral("spacing.scale-with-font"));
    if (withFont.isEmpty() || withFont.compare(QStringLiteral("false"), Qt::CaseInsensitive) != 0) {
        scale *= static_cast<double>(baseFontSize()) / 12.0;
    }
    return std::clamp(scale, 0.5, 3.0);
}

QColor Theme::controlFill(const QString &state) const
{
    const QString token = state == QLatin1String("hover") ? QStringLiteral("hover-cursor") : state;
    const QString backgroundKey = QStringLiteral("controls.%1-background").arg(token);
    if (hasShellValue(backgroundKey)) return shellColor(backgroundKey, foreground());

    QString colorKey;
    QString alphaKey;
    double fallbackAlpha = 0.04;
    if (state == QLatin1String("normal")) {
        colorKey = QStringLiteral("normal-color");
        alphaKey = QStringLiteral("normal-fill-alpha");
        fallbackAlpha = 0.04;
    } else if (state == QLatin1String("hover")) {
        colorKey = QStringLiteral("hover-cursor-color");
        alphaKey = QStringLiteral("hover-cursor-fill-alpha");
        fallbackAlpha = 0.08;
    } else if (state == QLatin1String("focus")) {
        colorKey = QStringLiteral("focus-color");
        alphaKey = QStringLiteral("focus-fill-alpha");
        fallbackAlpha = 0.08;
    } else if (state == QLatin1String("selected")) {
        colorKey = QStringLiteral("selected-color");
        alphaKey = QStringLiteral("selected-fill-alpha");
        fallbackAlpha = 0.18;
    } else if (state == QLatin1String("pressed")) {
        colorKey = QStringLiteral("pressed-color");
        alphaKey = QStringLiteral("pressed-fill-alpha");
        fallbackAlpha = 0.22;
    } else {
        return QColor(0, 0, 0, 0);
    }
    const QColor base = state == QLatin1String("pressed")
        ? shellColor(QStringLiteral("controls.pressed-color"),
                     shellColor(QStringLiteral("controls.hover-cursor-color"), foreground()))
        : shellColor(QStringLiteral("controls.") + colorKey, foreground());
    return withAlpha(base, shellNumber(QStringLiteral("controls.") + alphaKey, fallbackAlpha));
}

QColor Theme::controlBorder(const QString &state) const
{
    QString colorKey;
    QString alphaKey;
    double fallbackAlpha = 0.4;
    QColor fallback = foreground();
    if (state == QLatin1String("normal")) {
        colorKey = QStringLiteral("normal-border");
        alphaKey = QStringLiteral("normal-border-alpha");
        fallbackAlpha = 0.4;
    } else if (state == QLatin1String("hover")) {
        colorKey = QStringLiteral("hover-cursor-border");
        alphaKey = QStringLiteral("hover-cursor-border-alpha");
        fallbackAlpha = 0.25;
    } else if (state == QLatin1String("focus")) {
        colorKey = QStringLiteral("focus-border");
        alphaKey = QStringLiteral("focus-border-alpha");
        fallbackAlpha = 0.25;
    } else if (state == QLatin1String("selected")) {
        colorKey = QStringLiteral("selected-border");
        alphaKey = QStringLiteral("selected-border-alpha");
        fallbackAlpha = 1.0;
    } else if (state == QLatin1String("pressed")) {
        colorKey = QStringLiteral("pressed-border");
        alphaKey = QStringLiteral("pressed-border-alpha");
        fallbackAlpha = 0.25;
        fallback = controlBorder(QStringLiteral("hover"));
    } else {
        return QColor(0, 0, 0, 0);
    }
    const QColor base = shellColor(QStringLiteral("controls.") + colorKey, fallback);
    return withAlpha(base, shellNumber(QStringLiteral("controls.") + alphaKey, fallbackAlpha));
}

int Theme::controlBorderWidth(const QString &state) const
{
    const int normal = std::clamp(shellInt(QStringLiteral("controls.normal-border-width"), 1), 0, 8);
    if (state == QLatin1String("normal")) return normal;
    if (state == QLatin1String("hover")) {
        return std::clamp(shellInt(QStringLiteral("controls.hover-cursor-border-width"), normal), 0, 8);
    }
    if (state == QLatin1String("focus")) {
        const int hover = std::clamp(shellInt(QStringLiteral("controls.hover-cursor-border-width"), normal), 0, 8);
        return std::clamp(shellInt(QStringLiteral("controls.focus-border-width"), hover), 0, 8);
    }
    if (state == QLatin1String("selected")) {
        return std::clamp(shellInt(QStringLiteral("controls.selected-border-width"), 0), 0, 8);
    }
    if (state == QLatin1String("pressed")) {
        const int hover = std::clamp(shellInt(QStringLiteral("controls.hover-cursor-border-width"), normal), 0, 8);
        return std::clamp(shellInt(QStringLiteral("controls.pressed-border-width"), hover), 0, 8);
    }
    return normal;
}

QPalette Theme::palette() const
{
    QPalette result;
    const QColor backgroundOpaque = opaqueOver(menuBackground(), background());
    const QColor field = opaqueOver(controlFill(QStringLiteral("normal")), backgroundOpaque);
    const QColor selected = opaqueOver(menuSelectedBackground(), backgroundOpaque);
    const QColor text = menuText();
    result.setColor(QPalette::Window, backgroundOpaque);
    result.setColor(QPalette::WindowText, text);
    result.setColor(QPalette::Base, field);
    result.setColor(QPalette::AlternateBase, selected);
    result.setColor(QPalette::Text, text);
    result.setColor(QPalette::Button, field);
    result.setColor(QPalette::ButtonText, text);
    result.setColor(QPalette::BrightText, accentForeground());
    result.setColor(QPalette::Highlight, accent());
    result.setColor(QPalette::HighlightedText, accentForeground());
    result.setColor(QPalette::ToolTipBase, backgroundOpaque);
    result.setColor(QPalette::ToolTipText, text);
    result.setColor(QPalette::PlaceholderText, muted());
    result.setColor(QPalette::Mid, menuBorder());
    result.setColor(QPalette::Midlight, menuBorder());
    result.setColor(QPalette::Dark, menuBorder());
    result.setColor(QPalette::Light, menuBorder());
    result.setColor(QPalette::Shadow, QColor(0, 0, 0, 160));
    result.setColor(QPalette::Disabled, QPalette::Text, muted());
    result.setColor(QPalette::Disabled, QPalette::WindowText, muted());
    result.setColor(QPalette::Disabled, QPalette::ButtonText, muted());
    result.setColor(QPalette::Disabled, QPalette::Highlight, selection());
    result.setColor(QPalette::Disabled, QPalette::HighlightedText, muted());
    return result;
}

QString Theme::styleSheet(const QString &checkIconPath, const QString &chevronIconPath) const
{
    const QColor bg = menuBackground();
    const QColor bgOpaque = opaqueOver(bg, background());
    const QColor fg = menuText();
    const QColor mutedColor = muted();
    const QColor accentColor = accent();
    const QColor accentFg = accentForeground();
    const QColor selectedBg = menuSelectedBackground();
    const QColor selectedBgOpaque = opaqueOver(selectedBg, bgOpaque);
    const QColor selectedTextColor = menuSelectedText();
    const QColor selectedBorderColor = menuSelectedBorder();
    const QColor menuBorderColor = menuBorder();
    const QColor normalFill = controlFill(QStringLiteral("normal"));
    const QColor hoverFill = controlFill(QStringLiteral("hover"));
    const QColor focusFill = controlFill(QStringLiteral("focus"));
    const QColor selectedFill = controlFill(QStringLiteral("selected"));
    const QColor pressedFill = controlFill(QStringLiteral("pressed"));
    const QColor normalBorderColor = controlBorder(QStringLiteral("normal"));
    const QColor hoverBorderColor = controlBorder(QStringLiteral("hover"));
    const QColor focusBorderColor = controlBorder(QStringLiteral("focus"));
    const QColor pressedBorderColor = controlBorder(QStringLiteral("pressed"));
    const QColor fieldBg = opaqueOver(normalFill, bgOpaque);
    const QColor fieldHoverBg = opaqueOver(hoverFill, bgOpaque);
    const QColor fieldFocusBg = opaqueOver(focusFill, bgOpaque);
    const QColor track = withAlpha(fg, 0.14);
    const QColor scrollHandle = withAlpha(fg, 0.18);

    const int radiusPx = radius();
    const int smallRadius = std::min(4, radiusPx);
    const double scale = spacingScale();
    const int padX = std::max(6, qRound(10.0 * scale));
    const int padY = std::max(4, qRound(5.0 * scale));
    const int contentMinHeight = std::max(14, qRound(16.0 * scale));
    const int gap = std::max(4, qRound(6.0 * scale));

    QString checkImage;
    if (!checkIconPath.isEmpty()) {
        QString escaped = checkIconPath;
        escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
        checkImage = QStringLiteral("image: url(\"%1\");").arg(escaped);
    }
    QString chevronImage = QStringLiteral("image: none;");
    if (!chevronIconPath.isEmpty()) {
        QString escaped = chevronIconPath;
        escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
        chevronImage = QStringLiteral("image: url(\"%1\");").arg(escaped);
    }

    QString sheet = QStringLiteral(R"QSS(
* {
    outline: 0;
}
QWidget#LumenPopover {
    background: transparent;
    border: none;
}
QWidget#lumenContent {
    background: transparent;
}
QScrollArea#lumenScroll {
    background: transparent;
    border: none;
}
QScrollArea#lumenScroll QWidget#qt_scrollarea_viewport {
    background: transparent;
}
QLabel {
    color: ${fg};
    background: transparent;
}
QLabel#notice {
    color: ${muted};
}
QLabel[role="value"] {
    color: ${muted};
}
QCheckBox {
    color: ${fg};
    background: transparent;
    spacing: ${gap}px;
}
QCheckBox::indicator {
    width: 16px;
    height: 16px;
    border: ${normalBorderWidth}px solid ${normalBorder};
    border-radius: ${smallRadius}px;
    background-color: ${normalFill};
}
QCheckBox::indicator:hover, QCheckBox::indicator:focus {
    border-color: ${hoverBorder};
    background-color: ${hoverFill};
}
QCheckBox::indicator:checked {
    background-color: ${accent};
    border-color: ${accent};
    ${checkImage}
}
QCheckBox::indicator:checked:hover, QCheckBox::indicator:checked:focus {
    background-color: ${accent};
    border-color: ${accent};
    ${checkImage}
}
QPushButton {
    color: ${fg};
    background-color: ${normalFill};
    border: ${normalBorderWidth}px solid ${normalBorder};
    border-radius: ${radius}px;
    padding: ${padY}px ${padX}px;
    min-height: ${contentMinHeight}px;
}
QPushButton:hover {
    background-color: ${hoverFill};
    border-color: ${hoverBorder};
}
QPushButton:focus {
    background-color: ${focusFill};
    border-color: ${focusBorder};
}
QPushButton:pressed {
    background-color: ${pressedFill};
    border-color: ${pressedBorder};
}
QPushButton:checked {
    color: ${selectedText};
    background-color: ${selectedFill};
    border: ${selectedBorderWidth}px solid ${selectedBorder};
}
QPushButton:checked:hover, QPushButton:checked:focus {
    color: ${selectedText};
    background-color: ${selectedFill};
    border-color: ${selectedBorder};
}
QPushButton:disabled {
    color: ${muted};
}
QSlider {
    background: transparent;
}
QSlider::groove:horizontal {
    height: 4px;
    background-color: ${track};
    border-radius: ${smallRadius}px;
}
QSlider::sub-page:horizontal {
    background-color: ${accent};
    border-radius: ${smallRadius}px;
}
QSlider::handle:horizontal {
    width: 12px;
    height: 12px;
    margin: -5px 0;
    border-radius: 7px;
    background-color: ${accent};
    border: 2px solid ${bgOpaque};
}
QSlider::handle:horizontal:hover, QSlider::handle:horizontal:focus {
    background-color: ${fg};
    border-color: ${accent};
}
QComboBox, QTimeEdit {
    color: ${fg};
    background-color: ${fieldBg};
    border: ${normalBorderWidth}px solid ${normalBorder};
    border-radius: ${radius}px;
    padding: ${padY}px ${padX}px;
    min-height: ${contentMinHeight}px;
    selection-background-color: ${accent};
    selection-color: ${accentFg};
}
QComboBox:hover, QTimeEdit:hover {
    background-color: ${fieldHoverBg};
    border-color: ${hoverBorder};
}
QComboBox:focus, QTimeEdit:focus, QComboBox:on {
    background-color: ${fieldFocusBg};
    border-color: ${focusBorder};
}
QComboBox::drop-down {
    border: none;
    width: 28px;
    subcontrol-origin: padding;
    subcontrol-position: top right;
}
QComboBox::down-arrow {
    ${chevronImage}
    width: 12px;
    height: 12px;
}
QComboBox QAbstractItemView {
    color: ${fg};
    background-color: ${bgOpaque};
    border: 1px solid ${menuBorder};
    outline: 0;
    selection-background-color: ${selectedBgOpaque};
    selection-color: ${selectedText};
}
QTimeEdit QLineEdit {
    color: ${fg};
    background: transparent;
    border: none;
    selection-background-color: ${accent};
    selection-color: ${accentFg};
}
QMenu {
    color: ${fg};
    background-color: ${bgOpaque};
    border: 1px solid ${menuBorder};
    padding: 4px;
}
QMenu::item {
    padding: ${padY}px ${padX}px;
    border-radius: ${smallRadius}px;
}
QMenu::item:selected {
    background-color: ${selectedBgOpaque};
    color: ${selectedText};
}
QMenu::separator {
    height: 1px;
    background-color: ${menuBorder};
    margin: 4px 8px;
}
QToolTip {
    color: ${fg};
    background-color: ${bgOpaque};
    border: 1px solid ${menuBorder};
    padding: 4px;
}
QScrollBar:vertical {
    background: transparent;
    width: 10px;
    margin: 4px 2px 4px 0;
}
QScrollBar::handle:vertical {
    background-color: ${scrollHandle};
    min-height: 28px;
    border-radius: ${smallRadius}px;
}
QScrollBar::handle:vertical:hover {
    background-color: ${accent};
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0;
    background: transparent;
    border: none;
}
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
    background: transparent;
}
)QSS");

    const QList<QPair<QString, QString>> values = {
        {QStringLiteral("${bgOpaque}"), cssColor(bgOpaque)},
        {QStringLiteral("${fg}"), cssColor(fg)},
        {QStringLiteral("${muted}"), cssColor(mutedColor)},
        {QStringLiteral("${accent}"), cssColor(accentColor)},
        {QStringLiteral("${accentFg}"), cssColor(accentFg)},
        {QStringLiteral("${selectedText}"), cssColor(selectedTextColor)},
        {QStringLiteral("${selectedFill}"), cssColor(selectedFill)},
        {QStringLiteral("${selectedBgOpaque}"), cssColor(selectedBgOpaque)},
        {QStringLiteral("${selectedBorder}"), cssColor(selectedBorderColor)},
        {QStringLiteral("${selectedBorderWidth}"), QString::number(controlBorderWidth(QStringLiteral("selected")))},
        {QStringLiteral("${menuBorder}"), cssColor(menuBorderColor)},
        {QStringLiteral("${normalFill}"), cssColor(normalFill)},
        {QStringLiteral("${hoverFill}"), cssColor(hoverFill)},
        {QStringLiteral("${focusFill}"), cssColor(focusFill)},
        {QStringLiteral("${pressedFill}"), cssColor(pressedFill)},
        {QStringLiteral("${normalBorder}"), cssColor(normalBorderColor)},
        {QStringLiteral("${hoverBorder}"), cssColor(hoverBorderColor)},
        {QStringLiteral("${focusBorder}"), cssColor(focusBorderColor)},
        {QStringLiteral("${pressedBorder}"), cssColor(pressedBorderColor)},
        {QStringLiteral("${normalBorderWidth}"), QString::number(controlBorderWidth(QStringLiteral("normal")))},
        {QStringLiteral("${fieldBg}"), cssColor(fieldBg)},
        {QStringLiteral("${fieldHoverBg}"), cssColor(fieldHoverBg)},
        {QStringLiteral("${fieldFocusBg}"), cssColor(fieldFocusBg)},
        {QStringLiteral("${track}"), cssColor(track)},
        {QStringLiteral("${scrollHandle}"), cssColor(scrollHandle)},
        {QStringLiteral("${radius}"), QString::number(radiusPx)},
        {QStringLiteral("${smallRadius}"), QString::number(smallRadius)},
        {QStringLiteral("${padX}"), QString::number(padX)},
        {QStringLiteral("${padY}"), QString::number(padY)},
        {QStringLiteral("${contentMinHeight}"), QString::number(contentMinHeight)},
        {QStringLiteral("${gap}"), QString::number(gap)},
        {QStringLiteral("${checkImage}"), checkImage},
        {QStringLiteral("${chevronImage}"), chevronImage},
    };
    for (const auto &entry : values) sheet.replace(entry.first, entry.second);
    return sheet;
}

} // namespace lumen
