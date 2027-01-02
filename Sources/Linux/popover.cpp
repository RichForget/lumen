#include "popover.h"

#include "app_controller.h"
#include "lumen_paths.h"
#include "theme.h"
#include "wayland_probe.h"
 
#ifdef LUMEN_HAVE_LAYERSHELLQT
#include <LayerShellQt/Window>
#endif
 
#include <QAbstractSpinBox>
#include <QAccessible>
#include <QAccessibleWidget>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QColor>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFont>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMargins>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QTime>
#include <QTimeEdit>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace lumen {

namespace {

class AccessibleLumenSlider final : public QAccessibleWidget, public QAccessibleValueInterface {
public:
    explicit AccessibleLumenSlider(LumenSlider *slider)
        : QAccessibleWidget(slider, QAccessible::Slider)
        , m_slider(slider)
    {
    }

    ~AccessibleLumenSlider() override = default;

    QString text(QAccessible::Text type) const override
    {
        if (type == QAccessible::Value) return m_slider->formattedValue();
        return QAccessibleWidget::text(type);
    }

    QVariant currentValue() const override { return m_slider->value(); }
    void setCurrentValue(const QVariant &value) override { m_slider->setValue(value.toInt()); }
    QVariant maximumValue() const override { return m_slider->maximum(); }
    QVariant minimumValue() const override { return m_slider->minimum(); }
    QVariant minimumStepSize() const override { return 1; }

    void *interface_cast(QAccessible::InterfaceType type) override
    {
        if (type == QAccessible::ValueInterface) return static_cast<QAccessibleValueInterface *>(this);
        return QAccessibleWidget::interface_cast(type);
    }

private:
    LumenSlider *m_slider;
};

QAccessibleInterface *lumenAccessibleFactory(const QString &, QObject *object)
{
    if (auto *slider = dynamic_cast<LumenSlider *>(object)) return new AccessibleLumenSlider(slider);
    return nullptr;
}

} // namespace

void installLumenAccessibility()
{
    static const bool installed = [] {
        QAccessible::installFactory(lumenAccessibleFactory);
        return true;
    }();
    Q_UNUSED(installed)
}

LumenSlider::LumenSlider(QWidget *parent)
    : QSlider(Qt::Horizontal, parent)
{
    // QSlider refuses Tab focus on some platforms; Lumen's keyboard loop needs it.
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleDescription(QStringLiteral("Use arrow keys to adjust"));
}

void LumenSlider::setFormattedValue(const QString &text)
{
    if (m_formattedValue == text) return;
    m_formattedValue = text;
    if (QAccessible::isActive()) {
        QAccessible::updateAccessibility(new QAccessibleValueChangeEvent(this, text));
    }
}

Popover::Popover(AppController *controller, bool trayMode, Theme *theme, QWidget *parent)
    : QWidget(parent)
    , m_controller(controller)
    , m_theme(theme)
    , m_trayMode(trayMode)
{
    if (!m_theme) {
        m_ownedTheme = std::make_unique<Theme>();
        m_theme = m_ownedTheme.get();
    }
    installLumenAccessibility();
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAutoFillBackground(false);
    setObjectName(QStringLiteral("LumenPopover"));
    setWindowTitle(QStringLiteral("Lumen"));
    setAccessibleName(QStringLiteral("Lumen display filter"));
    if (m_trayMode) {
#ifdef LUMEN_HAVE_LAYERSHELLQT
        const bool waylandPlatform = QGuiApplication::platformName().startsWith(QStringLiteral("wayland"), Qt::CaseInsensitive);
        m_useLayerShell = waylandPlatform && qEnvironmentVariableIntValue("LUMEN_NO_LAYER_SHELL") == 0
            && waylandSupportsLayerShell();
#endif
        // Never use a parentless Qt::Popup on Wayland: an xdg_popup needs a
        // parent surface and is silently never mapped. LayerShellQt anchors
        // the same frameless widget to the panel edge; without it the
        // compositor still maps a normal fixed-size window.
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setAttribute(Qt::WA_QuitOnClose, false);
    } else {
        setWindowFlags(Qt::Window);
        setAttribute(Qt::WA_QuitOnClose, true);
    }
    setFixedSize(420, 600);
    buildUi();

    connect(m_controller, &AppController::effectiveChanged, this, [this](bool) { refresh(); });
    connect(m_controller, &AppController::noticeChanged, this, &Popover::updateNotice);
    connect(m_theme, &Theme::changed, this, &Popover::applyTheme);
    applyTheme();
    refresh();
}

Popover::~Popover() = default;

QString Popover::writeCheckIcon(const QColor &background, const QColor &foreground) const
{
    const QString directory = QDir(lumen::dataDir()).filePath(QStringLiteral("theme-icons"));
    if (!lumen::ensureDirectory(directory)) return {};
    const QString name = QStringLiteral("check-%1-%2.png")
                             .arg(background.name(QColor::HexRgb).mid(1))
                             .arg(foreground.name(QColor::HexRgb).mid(1));
    const QString path = QDir(directory).filePath(name);
    if (QFileInfo(path).isFile() && QFileInfo(path).size() > 0) return path;

    QPixmap pixmap(32, 32);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(foreground, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath check;
    check.moveTo(7.0, 16.5);
    check.lineTo(13.5, 22.5);
    check.lineTo(25.0, 9.5);
    painter.drawPath(check);
    painter.end();
    if (!pixmap.save(path, "PNG")) return {};
    return path;
}

QString Popover::writeChevronIcon(const QColor &foreground) const
{
    const QString directory = QDir(lumen::dataDir()).filePath(QStringLiteral("theme-icons"));
    if (!lumen::ensureDirectory(directory)) return {};
    const QString path = QDir(directory).filePath(
        QStringLiteral("chevron-%1.png").arg(foreground.name(QColor::HexRgb).mid(1)));
    if (QFileInfo(path).isFile() && QFileInfo(path).size() > 0) return path;

    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(foreground, 2.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath chevron;
    chevron.moveTo(5.5, 9.0);
    chevron.lineTo(12.0, 15.5);
    chevron.lineTo(18.5, 9.0);
    painter.drawPath(chevron);
    painter.end();
    if (!pixmap.save(path, "PNG")) return {};
    return path;
}

void Popover::applyTheme()
{
    if (!m_theme) return;
    if (qApp) {
        qApp->setPalette(m_theme->palette());
        QFont font = qApp->font();
        font.setPixelSize(m_theme->baseFontSize());
        qApp->setFont(font);
        const QString checkIcon = writeCheckIcon(m_theme->accent(), m_theme->accentForeground());
        const QString chevronIcon = writeChevronIcon(m_theme->menuText());
        qApp->setStyleSheet(m_theme->styleSheet(checkIcon, chevronIcon));
    }
    m_paintBackground = m_theme->menuBackground();
    m_paintBorder = m_theme->menuBorder();
    m_paintBorderWidth = m_theme->borderWidth();
    m_paintRadius = m_theme->radius();
    const double scale = m_theme->spacingScale();
    if (auto *root = findChild<QVBoxLayout *>(QStringLiteral("lumenRootLayout"))) {
        const int margin = std::max(6, qRound(12.0 * scale));
        root->setContentsMargins(margin, margin, margin, margin);
        root->setSpacing(std::max(6, qRound(10.0 * scale)));
    }
    if (auto *grid = findChild<QGridLayout *>(QStringLiteral("lumenPresetGrid"))) {
        const int gap = std::max(4, qRound(6.0 * scale));
        grid->setHorizontalSpacing(gap);
        grid->setVerticalSpacing(gap);
    }
    update();
}

void Popover::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const qreal border = static_cast<qreal>(m_paintBorderWidth);
    QRectF bounds(rect());
    if (border > 0.0) bounds.adjust(border / 2.0, border / 2.0, -border / 2.0, -border / 2.0);
    const qreal radius = std::clamp(static_cast<qreal>(m_paintRadius), 0.0,
                                    std::min(bounds.width(), bounds.height()) / 2.0);
    QPainterPath shape;
    if (radius > 0.0) shape.addRoundedRect(bounds, radius, radius);
    else shape.addRect(bounds);
    painter.fillPath(shape, m_paintBackground);
    if (border > 0.0 && m_paintBorder.alpha() > 0) {
        painter.setPen(QPen(m_paintBorder, border));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(shape);
    }
}

void Popover::buildUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("lumenScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->viewport()->setAutoFillBackground(false);
    outer->addWidget(scroll);

    auto *content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("lumenContent"));
    content->setAutoFillBackground(false);
    content->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *root = new QVBoxLayout(content);
    root->setObjectName(QStringLiteral("lumenRootLayout"));
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);
    scroll->setWidget(content);

    // Filter toggle
    m_toggle = new QCheckBox(QStringLiteral("Filter off"), content);
    m_toggle->setObjectName(QStringLiteral("toggle"));
    m_toggle->setAccessibleName(QStringLiteral("Filter"));
    connect(m_toggle, &QCheckBox::clicked, this, [this](bool) {
        m_controller->toggleFilter();
        refresh();
    });
    root->addWidget(m_toggle);
    m_focusChain.append(m_toggle);

    // Backend / archive notice; hidden when everything works.
    m_noticeLabel = new QLabel(content);
    m_noticeLabel->setObjectName(QStringLiteral("notice"));
    m_noticeLabel->setWordWrap(true);
    m_noticeLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_noticeLabel->hide();
    root->addWidget(m_noticeLabel);

    // Preset buttons, three per row so names stay readable at 420 px.
    auto *presetGrid = new QGridLayout();
    presetGrid->setObjectName(QStringLiteral("lumenPresetGrid"));
    presetGrid->setContentsMargins(0, 0, 0, 0);
    presetGrid->setHorizontalSpacing(6);
    presetGrid->setVerticalSpacing(6);
    const QVector<FilterPreset> &presets = builtInPresets();
    for (int i = 0; i < presets.size(); ++i) {
        const FilterPreset &preset = presets.at(i);
        auto *button = new QPushButton(preset.name, content);
        button->setObjectName(preset.name);
        button->setAccessibleName(preset.name);
        button->setToolTip(preset.name);
        button->setCheckable(true);
        button->setAutoDefault(false);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(button, &QPushButton::clicked, this, [this, name = preset.name] {
            m_controller->applyPreset(name);
            refresh();
        });
        presetGrid->addWidget(button, i / 3, i % 3);
        m_presetButtons.insert(preset.name, button);
        m_focusChain.append(button);
    }
    root->addLayout(presetGrid);

    m_sliderSpecs = {
        {QStringLiteral("Intensity"), QStringLiteral("intensity"), 0.0, 1.0, 0.01, 100},
        {QStringLiteral("Dimming"), QStringLiteral("dimming"), 0.0, 0.85, 0.01, 85},
        {QStringLiteral("Black Point"), QStringLiteral("blackPoint"), 0.0, 0.1, 0.001, 100},
        {QStringLiteral("Contrast"), QStringLiteral("contrast"), -0.1, 0.1, 0.01, 20},
        {QStringLiteral("Gamma"), QStringLiteral("gamma"), 0.5, 2.0, 0.01, 150},
        {QStringLiteral("Temperature"), QStringLiteral("temperature"), 2700.0, 6500.0, 10.0, 380},
        {QStringLiteral("Red Int."), QStringLiteral("red"), 0.0, 1.0, 0.01, 100},
        {QStringLiteral("Green Int."), QStringLiteral("green"), 0.0, 1.0, 0.01, 100},
        {QStringLiteral("Blue Int."), QStringLiteral("blue"), 0.0, 1.0, 0.01, 100},
    };
    for (const SliderSpec &spec : m_sliderSpecs) {
        auto *header = new QWidget(content);
        auto *headerLayout = new QHBoxLayout(header);
        headerLayout->setContentsMargins(0, 0, 0, 0);
        headerLayout->setSpacing(6);
        auto *nameLabel = new QLabel(spec.label, header);
        nameLabel->setBuddy(nullptr);
        auto *valueLabel = new QLabel(QString(), header);
        valueLabel->setObjectName(spec.id + QStringLiteral("Value"));
        valueLabel->setProperty("role", QStringLiteral("value"));
        valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        valueLabel->setMinimumWidth(52);
        valueLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        headerLayout->addWidget(nameLabel);
        headerLayout->addStretch(1);
        headerLayout->addWidget(valueLabel);

        auto *slider = new LumenSlider(content);
        slider->setObjectName(spec.id);
        slider->setAccessibleName(spec.label);
        slider->setRange(0, spec.steps);
        slider->setSingleStep(1);
        slider->setPageStep(std::max(1, spec.steps / 10));

        auto *wrap = new QVBoxLayout();
        wrap->setContentsMargins(0, 0, 0, 0);
        wrap->setSpacing(2);
        wrap->addWidget(header);
        wrap->addWidget(slider);
        root->addLayout(wrap);

        connect(slider, &QSlider::valueChanged, this, [this, id = spec.id](int index) {
            onSliderEdited(id, index);
        });
        m_sliders.insert(spec.id, slider);
        m_valueLabels.insert(spec.id, valueLabel);
        m_focusChain.append(slider);
    }

    // Pause
    auto *pauseRow = new QHBoxLayout();
    pauseRow->setContentsMargins(0, 0, 0, 0);
    pauseRow->setSpacing(6);
    for (const auto &[label, minutes] : {std::pair<QString, double>{QStringLiteral("Pause 15 min"), 15.0},
                                         std::pair<QString, double>{QStringLiteral("Pause 1 hour"), 60.0}}) {
        auto *button = new QPushButton(label, content);
        button->setObjectName(QString::number(static_cast<int>(minutes)));
        button->setAccessibleName(label);
        button->setAutoDefault(false);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(button, &QPushButton::clicked, this, [this, minutes] { m_controller->pause(minutes); });
        pauseRow->addWidget(button);
        m_focusChain.append(button);
    }
    root->addLayout(pauseRow);

    // Automatic schedule
    m_scheduleCheck = new QCheckBox(QStringLiteral("Automatic schedule"), content);
    m_scheduleCheck->setObjectName(QStringLiteral("schedule"));
    m_scheduleCheck->setAccessibleName(QStringLiteral("Automatic schedule"));
    connect(m_scheduleCheck, &QCheckBox::clicked, this, [this](bool checked) {
        m_controller->setScheduleEnabled(checked);
        refresh();
    });
    root->addWidget(m_scheduleCheck);
    m_focusChain.append(m_scheduleCheck);

    m_scheduleMode = new QComboBox(content);
    m_scheduleMode->setObjectName(QStringLiteral("mode"));
    m_scheduleMode->setAccessibleName(QStringLiteral("Schedule mode"));
    m_scheduleMode->addItems({QStringLiteral("Custom times"), QStringLiteral("Sunset to sunrise")});
    connect(m_scheduleMode, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (m_refreshing) return;
        m_controller->setScheduleMode(index == 1 ? QStringLiteral("sunset") : QStringLiteral("custom"));
    });
    root->addWidget(m_scheduleMode);
    m_focusChain.append(m_scheduleMode);

    auto *timesRow = new QHBoxLayout();
    timesRow->setContentsMargins(0, 0, 0, 0);
    timesRow->setSpacing(6);
    auto *fromLabel = new QLabel(QStringLiteral("From"), content);
    m_scheduleStart = new QTimeEdit(content);
    m_scheduleStart->setObjectName(QStringLiteral("scheduleStart"));
    m_scheduleStart->setAccessibleName(QStringLiteral("Schedule start time"));
    m_scheduleStart->setDisplayFormat(QStringLiteral("HH:mm"));
    connect(m_scheduleStart, &QTimeEdit::timeChanged, this, [this](const QTime &time) {
        if (m_refreshing || !time.isValid()) return;
        m_controller->setScheduleStartMinutes(time.hour() * 60 + time.minute());
    });
    auto *toLabel = new QLabel(QStringLiteral("to"), content);
    m_scheduleEnd = new QTimeEdit(content);
    m_scheduleEnd->setObjectName(QStringLiteral("scheduleEnd"));
    m_scheduleEnd->setAccessibleName(QStringLiteral("Schedule end time"));
    m_scheduleEnd->setDisplayFormat(QStringLiteral("HH:mm"));
    connect(m_scheduleEnd, &QTimeEdit::timeChanged, this, [this](const QTime &time) {
        if (m_refreshing || !time.isValid()) return;
        m_controller->setScheduleEndMinutes(time.hour() * 60 + time.minute());
    });
    timesRow->addWidget(fromLabel);
    timesRow->addWidget(m_scheduleStart);
    timesRow->addWidget(toLabel);
    timesRow->addWidget(m_scheduleEnd);
    root->addLayout(timesRow);
    m_focusChain.append(m_scheduleStart);
    m_focusChain.append(m_scheduleEnd);

    m_breaks = new QComboBox(content);
    m_breaks->setObjectName(QStringLiteral("breaks"));
    m_breaks->setAccessibleName(QStringLiteral("Break reminders"));
    m_breaks->addItems({QStringLiteral("Break reminders: Off"), QStringLiteral("Every 20 min"),
                        QStringLiteral("Every 30 min"), QStringLiteral("Every 60 min")});
    connect(m_breaks, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (m_refreshing) return;
        static const int intervals[] = {0, 20, 30, 60};
        if (index >= 0 && index < 4) m_controller->setBreakIntervalMinutes(intervals[index]);
    });
    root->addWidget(m_breaks);
    m_focusChain.append(m_breaks);

    auto *quit = new QPushButton(QStringLiteral("Quit Lumen"), content);
    quit->setObjectName(QStringLiteral("quit"));
    quit->setAccessibleName(QStringLiteral("Quit Lumen"));
    quit->setAutoDefault(false);
    connect(quit, &QPushButton::clicked, this, [] { QCoreApplication::quit(); });
    root->addWidget(quit);
    m_focusChain.append(quit);

    root->addStretch(1);

    // Explicit tab order in visual order, with a wrap-around handled below.
    for (int i = 0; i + 1 < m_focusChain.size(); ++i) {
        QWidget::setTabOrder(m_focusChain.at(i), m_focusChain.at(i + 1));
    }
    for (QWidget *widget : m_focusChain) widget->setFocusPolicy(Qt::StrongFocus);

    installEventFilter(this);
    for (QObject *object : findChildren<QObject *>()) object->installEventFilter(this);
}

void Popover::onSliderEdited(const QString &id, int index)
{
    if (m_refreshing) return;
    const auto it = std::find_if(m_sliderSpecs.constBegin(), m_sliderSpecs.constEnd(),
                                 [&id](const SliderSpec &spec) { return spec.id == id; });
    if (it == m_sliderSpecs.constEnd()) return;
    const double raw = it->minimum + static_cast<double>(index) * it->step;
    const double value = std::min(it->maximum, std::max(it->minimum, raw));
    const QString text = FilterState::format(id, value);
    if (QLabel *label = m_valueLabels.value(id)) label->setText(text);
    if (LumenSlider *slider = m_sliders.value(id)) slider->setFormattedValue(text);

    FilterState next = m_controller->state();
    next.setValue(value, id);
    m_controller->setState(next);
}

void Popover::updateNotice(const QString &notice)
{
    m_noticeLabel->setText(notice);
    m_noticeLabel->setVisible(!notice.isEmpty());
}

void Popover::refresh()
{
    if (m_refreshing) return;
    m_refreshing = true;
    const FilterState &state = m_controller->state();
    const bool on = m_controller->effectiveOn();

    {
        const QSignalBlocker blocker(m_toggle);
        m_toggle->setChecked(on);
        m_toggle->setText(on ? QStringLiteral("Filter on") : QStringLiteral("Filter off"));
    }

    updateNotice(m_controller->notice());

    for (const SliderSpec &spec : m_sliderSpecs) {
        const double value = state.value(spec.id);
        LumenSlider *slider = m_sliders.value(spec.id);
        QLabel *label = m_valueLabels.value(spec.id);
        if (!slider || !label) continue;
        const int index = std::clamp(static_cast<int>(std::lround((value - spec.minimum) / spec.step)), 0, spec.steps);
        const QSignalBlocker blocker(slider);
        slider->setValue(index);
        const QString text = FilterState::format(spec.id, value);
        slider->setFormattedValue(text);
        label->setText(text);
    }

    for (auto it = m_presetButtons.constBegin(); it != m_presetButtons.constEnd(); ++it) {
        const bool selected = on && state.presetName == it.key();
        const QSignalBlocker blocker(it.value());
        it.value()->setChecked(selected);
        it.value()->setAccessibleDescription(selected ? QStringLiteral("Active preset") : QString());
    }

    {
        const QSignalBlocker blocker(m_scheduleCheck);
        m_scheduleCheck->setChecked(m_controller->scheduleEnabled());
    }
    {
        const QSignalBlocker blocker(m_scheduleMode);
        m_scheduleMode->setCurrentIndex(m_controller->scheduleMode() == QLatin1String("sunset") ? 1 : 0);
    }
    {
        const QSignalBlocker blocker(m_scheduleStart);
        m_scheduleStart->setTime(QTime(m_controller->scheduleStartMinutes() / 60,
                                       m_controller->scheduleStartMinutes() % 60));
    }
    {
        const QSignalBlocker blocker(m_scheduleEnd);
        m_scheduleEnd->setTime(QTime(m_controller->scheduleEndMinutes() / 60,
                                     m_controller->scheduleEndMinutes() % 60));
    }
    {
        const int interval = m_controller->breakIntervalMinutes();
        const int index = interval == 20 ? 1 : (interval == 30 ? 2 : (interval == 60 ? 3 : 0));
        const QSignalBlocker blocker(m_breaks);
        m_breaks->setCurrentIndex(index);
    }
    m_refreshing = false;
}

void Popover::focusFirst()
{
    if (!m_focusChain.isEmpty()) m_focusChain.constFirst()->setFocus(Qt::TabFocusReason);
}

void Popover::configureLayerShell(const QRect &trayGeometry, QScreen *screen, const QRect &available)
{
#ifdef LUMEN_HAVE_LAYERSHELLQT
    // Create the QWindow before asking LayerShellQt for its wrapper; the
    // layer-shell integration must be selected before the surface is shown.
    winId();
    QWindow *window = windowHandle();
    if (!window) return;
    LayerShellQt::Window *layer = LayerShellQt::Window::get(window);
    if (!layer) return;

    const QRect screenGeometry = screen ? screen->geometry() : available;
    bool anchorLeft = false;
    bool anchorRight = false;
    bool anchorTop = false;
    bool anchorBottom = false;
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    if (trayGeometry.isValid() && !trayGeometry.isEmpty() && screen) {
        if (trayGeometry.center().x() < available.center().x()) {
            anchorLeft = true;
            left = std::max(8, trayGeometry.center().x() - width() / 2 - available.left());
        } else {
            anchorRight = true;
            right = std::max(8, available.right() - trayGeometry.center().x() - width() / 2);
        }
        if (trayGeometry.center().y() > available.center().y()) {
            anchorBottom = true;
            bottom = std::max(8, available.bottom() - trayGeometry.top() + 8);
        } else {
            anchorTop = true;
            top = std::max(8, trayGeometry.bottom() - available.top() + 8);
        }
    } else {
        // Infer which panel edge holds the tray from the difference between
        // the full screen and the available (panel-excluded) area.
        const int topInset = std::max(0, available.top() - screenGeometry.top());
        const int bottomInset = std::max(0, screenGeometry.bottom() - available.bottom());
        const int leftInset = std::max(0, available.left() - screenGeometry.left());
        const int rightInset = std::max(0, screenGeometry.right() - available.right());
        if (topInset > bottomInset && topInset > 0) {
            anchorTop = true;
            top = topInset + 8;
        } else if (bottomInset > 0) {
            anchorBottom = true;
            bottom = bottomInset + 8;
        } else {
            anchorBottom = true;
            bottom = 8;
        }
        if (leftInset > rightInset && leftInset > 0) {
            anchorLeft = true;
            left = leftInset + 8;
        } else {
            anchorRight = true;
            right = std::max(8, rightInset + 8);
        }
    }

    LayerShellQt::Window::Anchors anchors;
    if (anchorLeft) anchors |= LayerShellQt::Window::AnchorLeft;
    if (anchorRight) anchors |= LayerShellQt::Window::AnchorRight;
    if (anchorTop) anchors |= LayerShellQt::Window::AnchorTop;
    if (anchorBottom) anchors |= LayerShellQt::Window::AnchorBottom;
    layer->setAnchors(anchors);
    layer->setMargins(QMargins(left, top, right, bottom));
    layer->setDesiredSize(QSize(width(), height()));
    layer->setExclusiveZone(0);
    layer->setLayer(LayerShellQt::Window::LayerOverlay);
    layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityOnDemand);
    layer->setScope(QStringLiteral("lumen-popover"));
    layer->setCloseOnDismissed(false);
    layer->setActivateOnShow(true);
    if (screen) layer->setScreen(screen);
#else
    Q_UNUSED(trayGeometry)
    Q_UNUSED(screen)
    Q_UNUSED(available)
#endif
}

void Popover::showNearTray(const QRect &trayGeometry)
{
    if (m_trayMode) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - m_hiddenByDeactivationAt < 350) {
            m_hiddenByDeactivationAt = 0;
            return;
        }
    }
    refresh();
    QScreen *screen = nullptr;
    if (trayGeometry.isValid() && !trayGeometry.isEmpty()) {
        screen = QGuiApplication::screenAt(trayGeometry.center());
    }
    if (!screen) screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect available = screen ? screen->availableGeometry() : QRect(0, 0, 1280, 800);
    const int w = width();
    const int h = height();
    if (m_useLayerShell) {
        configureLayerShell(trayGeometry, screen, available);
    } else {
        QPoint position;
        if (trayGeometry.isValid() && !trayGeometry.isEmpty()) {
            const bool trayAtBottom = trayGeometry.center().y() > available.center().y();
            const int y = trayAtBottom ? trayGeometry.top() - h - 8 : trayGeometry.bottom() + 8;
            position = QPoint(trayGeometry.center().x() - w / 2, y);
        } else {
            const QPoint cursor = QCursor::pos();
            position = QPoint(cursor.x() - w / 2, cursor.y() - h / 2);
        }
        position.setX(std::clamp(position.x(), available.left(), std::max(available.left(), available.right() - w + 1)));
        position.setY(std::clamp(position.y(), available.top(), std::max(available.top(), available.bottom() - h + 1)));
        move(position);
    }
    show();
    raise();
    activateWindow();
    QTimer::singleShot(0, this, [this] { focusFirst(); });
}

void Popover::toggleNearTray(const QRect &trayGeometry)
{
    if (isVisible()) {
        hide();
    } else {
        showNearTray(trayGeometry);
    }
}

bool Popover::event(QEvent *event)
{
    if (m_trayMode && event->type() == QEvent::WindowDeactivate) {
        QTimer::singleShot(0, this, [this] {
            QWidget *activePopup = QApplication::activePopupWidget();
            if (!isVisible() || isActiveWindow() || (activePopup && activePopup != this)) return;
            m_hiddenByDeactivationAt = QDateTime::currentMSecsSinceEpoch();
            hide();
        });
    }
    return QWidget::event(event);
}

bool Popover::eventFilter(QObject *watched, QEvent *event)
{
    Q_UNUSED(watched)
    if (event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Escape) {
            if (m_trayMode) hide();
            else close();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Tab || keyEvent->key() == Qt::Key_Backtab) {
            QWidget *focus = QApplication::focusWidget();
            QWidget *owner = focus;
            while (owner && !m_focusChain.contains(owner)) owner = owner->parentWidget();
            const bool backwards = keyEvent->key() == Qt::Key_Backtab
                || keyEvent->modifiers().testFlag(Qt::ShiftModifier);
            const int count = m_focusChain.size();
            if (count == 0) return true;
            const int current = owner ? m_focusChain.indexOf(owner) : -1;
            int next;
            if (current < 0) next = backwards ? count - 1 : 0;
            else next = (current + (backwards ? -1 : 1) + count) % count;
            m_focusChain.at(next)->setFocus(backwards ? Qt::BacktabFocusReason : Qt::TabFocusReason);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace lumen
