#pragma once

#include "filter_core.h"
 
#include <QColor>
#include <QHash>
#include <QPoint>
#include <QSlider>
#include <QString>
#include <QVector>
#include <QWidget>

#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QScreen;
class QTimeEdit;
class QVBoxLayout;

namespace lumen {
 
class AppController;
class Theme;

// QSlider subclass that carries the formatted value ("75%", "5500K", "+0.02")
// for the accessibility tree, while still behaving like a normal numeric slider.
class LumenSlider final : public QSlider {
    Q_OBJECT

public:
    explicit LumenSlider(QWidget *parent = nullptr);

    QString formattedValue() const { return m_formattedValue; }
    void setFormattedValue(const QString &text);

private:
    QString m_formattedValue;
};

// Must be installed before the first popover is constructed. Gives LumenSlider
// a QAccessibleValueInterface whose Value text is the formatted value.
void installLumenAccessibility();

class Popover final : public QWidget {
    Q_OBJECT

public:
    explicit Popover(AppController *controller, bool trayMode, Theme *theme = nullptr, QWidget *parent = nullptr);
    ~Popover() override;

    // Show next to the tray icon when its geometry is known, otherwise near the
    // cursor. On Wayland the compositor may choose the final position.
    void showNearTray(const QRect &trayGeometry = QRect());
    void toggleNearTray(const QRect &trayGeometry = QRect());
    bool isTrayMode() const { return m_trayMode; }

    // Refresh all controls from controller state without emitting edit signals.
    void refresh();

    // Exposed for self-tests.
    QVector<QWidget *> focusChain() const { return m_focusChain; }
    LumenSlider *slider(const QString &id) const { return m_sliders.value(id); }

 protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    struct SliderSpec {
        QString label;
        QString id;
        double minimum;
        double maximum;
        double step;
        int steps;
    };

    void buildUi();
    void updateNotice(const QString &notice);
    void applyTheme();
    QString writeCheckIcon(const QColor &background, const QColor &foreground) const;
    QString writeChevronIcon(const QColor &foreground) const;
    void configureLayerShell(const QRect &trayGeometry, QScreen *screen, const QRect &available);
    void focusFirst();
    void onSliderEdited(const QString &id, int index);
 
    AppController *m_controller = nullptr;
    Theme *m_theme = nullptr;
    std::unique_ptr<Theme> m_ownedTheme;
    bool m_trayMode = false;
    bool m_useLayerShell = false;
    bool m_refreshing = false;
    qint64 m_hiddenByDeactivationAt = 0;
    QColor m_paintBackground;
    QColor m_paintBorder;
    int m_paintBorderWidth = 1;
    int m_paintRadius = 0;

    QCheckBox *m_toggle = nullptr;
    QLabel *m_noticeLabel = nullptr;
    QHash<QString, QPushButton *> m_presetButtons;
    QHash<QString, LumenSlider *> m_sliders;
    QHash<QString, QLabel *> m_valueLabels;
    QVector<SliderSpec> m_sliderSpecs;
    QVector<QWidget *> m_focusChain;

    QCheckBox *m_scheduleCheck = nullptr;
    QComboBox *m_scheduleMode = nullptr;
    QTimeEdit *m_scheduleStart = nullptr;
    QTimeEdit *m_scheduleEnd = nullptr;
    QComboBox *m_breaks = nullptr;
};

} // namespace lumen
