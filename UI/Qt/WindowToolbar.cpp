/*
 * Copyright (c) 2022, Andreas Kling <andreas@ladybird.org>
 * Copyright (c) 2022, Matthew Costa <ucosty@gmail.com>
 * Copyright (c) 2024, Jamie Mansfield <jmansfield@cadixdev.org>
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/GenericShorthands.h>
#include <AK/kmalloc.h>
#include <LibWebView/Application.h>
#include <LibWebView/CrashReportOutbox.h>
#include <LibWebView/WebCompatReport.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/ApplicationActions.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/ChromeLayout.h>
#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/DownloadPresentation.h>
#include <UI/Qt/ElidedLabel.h>
#include <UI/Qt/ExtensionButtons.h>
#include <UI/Qt/FeedbackPopover.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/LadybirdButton.h>
#include <UI/Qt/LocationEdit.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/Menu.h>
#include <UI/Qt/Motion.h>
#include <UI/Qt/NerdTelemetry.h>
#include <UI/Qt/PerformanceMonitorWidget.h>
#include <UI/Qt/PerformanceStrip.h>
#include <UI/Qt/Popover.h>
#include <UI/Qt/RemoteDownloads.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/SystemAppearance.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WebContentView.h>
#include <UI/Qt/WindowControlButton.h>
#include <UI/Qt/WindowToolbar.h>

#include <QApplication>
#include <QDynamicPropertyChangeEvent>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QSplitter>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWindow>

namespace Ladybird {

static Web::HTML::ActivateTab activate_tab_for_modifiers(Qt::KeyboardModifiers modifiers)
{
    return modifiers.testFlag(Qt::ShiftModifier) ? Web::HTML::ActivateTab::Yes : Web::HTML::ActivateTab::No;
}

class ToolbarButton : public QToolButton {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit ToolbarButton(QWidget* parent)
        : QToolButton(parent)
    {
        QObject::connect(&m_icon_motion_animation, &QVariantAnimation::valueChanged, this, [this] { update(); });
        QObject::connect(&m_icon_motion_animation, &QVariantAnimation::finished, this, [this] { update(); });
    }

    Function<void(Web::HTML::ActivateTab)> on_open_in_new_tab;

    // NB: A style sheet that sets a button's minimum size resets it when the button is polished again, so the button
    //     keeps the size as its size hint as well.
    void set_size(QSize size)
    {
        m_size = size;
        setFixedSize(size);
    }

    virtual QSize sizeHint() const override { return m_size.isValid() ? m_size : QToolButton::sizeHint(); }

    bool click_opens_in_new_tab() const
    {
        return can_open_in_new_tab() && QApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
    }

    // A click or a change of state moves the icon a little: back and forward nudge their way, and the downloads arrow
    // drops into place as the button appears and bobs once as a download finishes.
    enum class IconMotion : u8 {
        NudgeLeft,
        NudgeRight,
        DropIn,
        Bob,
    };

    void play_icon_motion(IconMotion motion)
    {
        if (SystemAppearance::prefers_reduced_motion())
            return;
        m_icon_motion = motion;
        // NB: A click can disable its button, as going back to the first page does with the back button. The motion
        //     plays out as the button looked when it started.
        m_icon_motion_is_hovered = underMouse();
        m_icon_motion_animation.stop();
        m_icon_motion_animation.setStartValue(0.0);
        m_icon_motion_animation.setEndValue(1.0);
        switch (motion) {
        case IconMotion::NudgeLeft:
        case IconMotion::NudgeRight:
            m_icon_motion_animation.setDuration(NUDGE_DURATION_MS);
            break;
        case IconMotion::DropIn:
            m_icon_motion_animation.setDuration(DROP_IN_DURATION_MS);
            break;
        case IconMotion::Bob:
            m_icon_motion_animation.setDuration(BOB_DURATION_MS);
            break;
        }
        m_icon_motion_animation.start();
    }

protected:
    virtual bool can_open_in_new_tab() const { return static_cast<bool>(on_open_in_new_tab); }

    QRect icon_rect() const
    {
        return QRect(QPoint((width() - iconSize().width()) / 2, (height() - iconSize().height()) / 2), iconSize());
    }

    QIcon::Mode icon_mode() const
    {
        return isEnabled() ? (underMouse() ? QIcon::Active : QIcon::Normal) : QIcon::Disabled;
    }

    virtual void paintEvent(QPaintEvent*) override
    {
        if (m_icon_motion_animation.state() == QAbstractAnimation::Running) {
            QPainter painter(this);
            if (isEnabled()) {
                ChromeStyle::paint_control_frame(painter, *this);
            } else if (m_icon_motion_is_hovered && underMouse()) {
                painter.setRenderHint(QPainter::Antialiasing, true);
                painter.setPen(Qt::NoPen);
                painter.setBrush(Theme::chrome(palette()).hover);
                painter.drawRoundedRect(QRectF(rect()), ChromeStyle::CONTROL_FRAME_RADIUS, ChromeStyle::CONTROL_FRAME_RADIUS);
                painter.setRenderHint(QPainter::Antialiasing, false);
            }
            auto mode = isEnabled() ? icon_mode() : (m_icon_motion_is_hovered && underMouse() ? QIcon::Active : QIcon::Normal);
            auto progress = m_icon_motion_animation.currentValue().toReal();
            switch (m_icon_motion) {
            case IconMotion::NudgeLeft:
                painter.translate(-NUDGE_DISTANCE * Motion::there_and_back(progress, NUDGE_PEAK_AT), 0);
                break;
            case IconMotion::NudgeRight:
                painter.translate(NUDGE_DISTANCE * Motion::there_and_back(progress, NUDGE_PEAK_AT), 0);
                break;
            case IconMotion::DropIn: {
                auto eased = Motion::enter_easing().valueForProgress(progress);
                painter.translate(0, -DROP_IN_DISTANCE * (1 - eased));
                painter.setOpacity(eased);
                break;
            }
            case IconMotion::Bob:
                painter.translate(0, BOB_DISTANCE * Motion::there_and_back(progress, BOB_PEAK_AT));
                break;
            }
            icon().paint(&painter, icon_rect(), Qt::AlignCenter, mode);
            return;
        }

        QStyleOptionToolButton option;
        initStyleOption(&option);

        QStylePainter painter(this);
        ChromeStyle::paint_control_frame(painter, *this);

        painter.drawComplexControl(QStyle::CC_ToolButton, option);
    }

    virtual void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::MiddleButton && can_open_in_new_tab())
            event->accept();
        else
            QToolButton::mousePressEvent(event);
    }

    virtual void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::MiddleButton && can_open_in_new_tab()) {
            if (rect().contains(event->position().toPoint()))
                on_open_in_new_tab(activate_tab_for_modifiers(event->modifiers()));
            event->accept();
        } else {
            QToolButton::mouseReleaseEvent(event);
        }
    }

    // QToolButton triggers its default action from here, once a click has completed.
    virtual void nextCheckState() override
    {
        if (click_opens_in_new_tab()) {
            on_open_in_new_tab(activate_tab_for_modifiers(QApplication::keyboardModifiers()));
            return;
        }
        QToolButton::nextCheckState();
    }

private:
    QSize m_size;
    static constexpr int NUDGE_DURATION_MS = 180;
    static constexpr qreal NUDGE_DISTANCE = 2;
    static constexpr qreal NUDGE_PEAK_AT = 0.4;
    static constexpr int DROP_IN_DURATION_MS = 220;
    static constexpr qreal DROP_IN_DISTANCE = 4;
    static constexpr int BOB_DURATION_MS = 260;
    static constexpr qreal BOB_DISTANCE = 2;
    static constexpr qreal BOB_PEAK_AT = 0.45;

    IconMotion m_icon_motion { IconMotion::NudgeLeft };
    bool m_icon_motion_is_hovered { false };
    QVariantAnimation m_icon_motion_animation;
};

// The reload button becomes a stop button while the page loads. So that one click does not do what the user did not aim
// at, a stop button under the pointer stays until the pointer leaves or a short delay passes, and a click within the
// double-click interval of a click on the other action is ignored, so a double-click does not stop the reload it
// started or reload the page it stopped. The
// reload action stays attached to the button while it shows stop, so its shortcuts still work during a load. Like the
// back and forward buttons, it moves only when clicked: a load started or stopped otherwise changes its icon at once.
class ReloadButton final : public ToolbarButton {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit ReloadButton(QWidget* parent)
        : ToolbarButton(parent)
    {
        QObject::connect(&m_morph, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
            m_morph_progress = value.toReal();
            update();
        });

        // NB: A coarse timer can fire early, and show the stop icon for a load that ends just inside the delay.
        m_morph_delay_timer.setSingleShot(true);
        m_morph_delay_timer.setTimerType(Qt::PreciseTimer);
        m_morph_delay_timer.setInterval(MORPH_DELAY_MS);
        QObject::connect(&m_morph_delay_timer, &QTimer::timeout, this, [this] {
            show_stop_mode();
            if (m_load_was_started_by_click)
                morph_to(1);
            else
                show_morph_at(1);
        });

        m_last_click_timer.setSingleShot(true);
        m_last_click_timer.setInterval(QApplication::doubleClickInterval());

        m_stop_to_reload_timer.setSingleShot(true);
        m_stop_to_reload_timer.setInterval(STOP_TO_RELOAD_DELAY_MS);
        QObject::connect(&m_stop_to_reload_timer, &QTimer::timeout, this, [this] {
            change_mode(m_intended_mode, ForceChange::Yes);
        });

        // NB: A stop click that arrives after the load ended has nothing to stop, so show the reload button right away.
        QObject::connect(this, &QToolButton::clicked, this, [this] {
            if (m_visible_mode == Mode::Stop)
                change_mode(m_intended_mode, ForceChange::Yes);
        });
    }

    void set_actions(QAction& reload_action, QAction& reload_bypassing_cache_action, QAction& stop_action)
    {
        m_reload_action = &reload_action;
        m_reload_bypassing_cache_action = &reload_bypassing_cache_action;
        m_stop_action = &stop_action;
    }

    void set_loading(bool is_loading)
    {
        change_mode(is_loading ? Mode::Stop : Mode::Reload, ForceChange::No);
    }

    // Another tab's state is shown as it stands, without the motion of a change.
    void show_loading_at_once(bool is_loading)
    {
        m_morph_delay_timer.stop();
        show_morph_at(is_loading ? 1 : 0);
        m_last_click_timer.stop();
        m_reload_click_is_pending = false;
        m_stop_was_clicked = false;
        m_stop_to_reload_timer.stop();
        m_intended_mode = m_visible_mode = is_loading ? Mode::Stop : Mode::Reload;
        setDefaultAction(is_loading ? m_stop_action : m_reload_action);
        update();
    }

protected:
    virtual bool can_open_in_new_tab() const override
    {
        return m_visible_mode == Mode::Reload && ToolbarButton::can_open_in_new_tab();
    }

    virtual void leaveEvent(QEvent* event) override
    {
        ToolbarButton::leaveEvent(event);
        change_mode(m_intended_mode, ForceChange::Yes);
    }

    // A Shift-click on the reload button reloads bypassing the HTTP cache, and one on the stop button stops the load as
    // any other click there does.
    virtual void nextCheckState() override
    {
        // NB: Only a click that reaches an action counts, so a press released outside the button does not animate it.
        //     During the morph delay the button is still the reload button, but it is about to be the stop button, so
        //     the second click of a double-click on reload is ignored there too.
        //     A click that opens a new tab acts on no load here, so it neither counts nor is ignored.
        auto opens_in_new_tab = click_opens_in_new_tab();
        auto clicked_mode = m_visible_mode == Mode::Stop || m_morph_delay_timer.isActive() ? Mode::Stop : Mode::Reload;
        if (!opens_in_new_tab && m_last_click_timer.isActive() && clicked_mode != m_last_clicked_mode)
            return;
        if (m_visible_mode == Mode::Stop)
            m_stop_was_clicked = true;
        if (!opens_in_new_tab) {
            m_last_clicked_mode = m_visible_mode;
            m_last_click_timer.start();
            m_reload_click_is_pending = m_visible_mode == Mode::Reload;
        }
        if (m_visible_mode == Mode::Reload && !opens_in_new_tab && QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier)) {
            m_reload_bypassing_cache_action->trigger();
            return;
        }
        ToolbarButton::nextCheckState();
    }

private:
    static constexpr int STOP_TO_RELOAD_DELAY_MS = 1000;
    static constexpr int MORPH_DURATION_MS = 400;
    static constexpr int MORPH_DELAY_MS = 100;

    enum class Mode {
        Reload,
        Stop,
    };

    enum class ForceChange {
        No,
        Yes,
    };

    void change_mode(Mode mode, ForceChange force_change)
    {
        // NB: A stop click belongs to the load it stopped, not to one that starts while the stop button is held.
        if (mode == Mode::Stop && m_intended_mode == Mode::Reload)
            m_stop_was_clicked = false;
        m_intended_mode = mode;

        // NB: The stop button is held under the pointer only once it shows stop; a morph toward it still turns back.
        auto change_is_safe = mode == Mode::Stop || m_visible_mode != Mode::Stop || m_morph.state() == QAbstractAnimation::Running;
        if (force_change == ForceChange::Yes || !underMouse() || change_is_safe) {
            m_stop_to_reload_timer.stop();
            // A load that ends within a moment never turns the button into the stop button: it stays the reload button,
            // action and all, until the delay passes. One that starts while the arrow is still turning back turns it
            // around at once. A morph under way turns back rather than jumping, whatever changed the load.
            if (mode == Mode::Stop) {
                if (m_visible_mode == Mode::Stop || m_morph_delay_timer.isActive())
                    return;
                // NB: A reload click animates the one load it started, not another that starts within the same interval.
                m_load_was_started_by_click = m_reload_click_is_pending && m_last_click_timer.isActive();
                m_reload_click_is_pending = false;
                if (m_morph_progress > 0) {
                    show_stop_mode();
                    morph_to(1);
                } else {
                    m_morph_delay_timer.start();
                }
                return;
            }
            m_morph_delay_timer.stop();
            if (m_stop_was_clicked || m_morph.state() == QAbstractAnimation::Running)
                morph_to(0);
            else
                show_morph_at(0);
            m_stop_was_clicked = false;
            m_visible_mode = Mode::Reload;
            setDefaultAction(m_reload_action);
            return;
        }

        if (m_visible_mode == Mode::Stop && !m_stop_to_reload_timer.isActive())
            m_stop_to_reload_timer.start();
    }

    void show_stop_mode()
    {
        m_stop_was_clicked = false;
        m_visible_mode = Mode::Stop;
        setDefaultAction(m_stop_action);
    }

    // The arrow morphs into the stop icon as a load starts, and back as it ends. A change partway through turns back
    // from where the morph is, at the same pace.
    void morph_to(qreal target)
    {
        if (SystemAppearance::prefers_reduced_motion() || !isVisible()) {
            show_morph_at(target);
            return;
        }
        auto duration = qRound(MORPH_DURATION_MS * abs(target - m_morph_progress));
        if (duration <= 0) {
            show_morph_at(target);
            return;
        }
        m_morph.stop();
        m_morph.setStartValue(m_morph_progress);
        m_morph.setEndValue(target);
        m_morph.setDuration(duration);
        m_morph.start();
    }

    void show_morph_at(qreal progress)
    {
        m_morph.stop();
        m_morph_progress = progress;
        update();
    }

    virtual void paintEvent(QPaintEvent* event) override
    {
        auto shows_action_icon = m_morph.state() != QAbstractAnimation::Running
            && m_morph_progress == (m_visible_mode == Mode::Stop ? 1 : 0);
        if (shows_action_icon) {
            ToolbarButton::paintEvent(event);
            return;
        }

        QPainter painter(this);
        ChromeStyle::paint_control_frame(painter, *this);
        QIcon icon;
        if (m_morph_progress <= 0)
            icon = m_reload_action->icon();
        else if (m_morph_progress >= 1)
            icon = m_stop_action->icon();
        else
            icon = create_reload_to_stop_icon(Theme::chrome_palette(*this), ChromeStyle::window_activity(*this), m_morph_progress, iconSize().width());
        icon.paint(&painter, icon_rect(), Qt::AlignCenter, icon_mode());
    }

    QAction* m_reload_action { nullptr };
    QAction* m_reload_bypassing_cache_action { nullptr };
    QAction* m_stop_action { nullptr };
    QVariantAnimation m_morph;
    qreal m_morph_progress { 0 };
    QTimer m_morph_delay_timer;
    bool m_load_was_started_by_click { false };
    bool m_stop_was_clicked { false };
    Mode m_visible_mode { Mode::Reload };
    Mode m_intended_mode { Mode::Reload };
    QTimer m_last_click_timer;
    Mode m_last_clicked_mode { Mode::Reload };
    bool m_reload_click_is_pending { false };
    QTimer m_stop_to_reload_timer;
};

static constexpr QSize TOOLBAR_BUTTON_SIZE { 32, 28 };

// The downloads button appears at the end of the toolbar once there are downloads, and opens the list of them. While
// they are under way, a ring around it fills as they progress, or turns while their progress is not known. A failed
// download marks it with a dot until the list is looked at.
class DownloadsButton final : public ToolbarButton {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit DownloadsButton(QWidget* parent)
        : ToolbarButton(parent)
    {
        setObjectName("LadybirdDownloadsButton");
        setAccessibleName("Downloads");
        // NB: The button stays checked while the list of downloads is open.
        setCheckable(true);
        setAutoRaise(true);
        setFocusPolicy(Qt::NoFocus);
        setIconSize({ TOOLBAR_ICON_SIZE, TOOLBAR_ICON_SIZE });
        setFixedSize(TOOLBAR_BUTTON_SIZE);
        setAttribute(Qt::WA_LayoutUsesWidgetRect);
        hide();

        m_ring_animation.setDuration(ChromeStyle::LOADING_RING_PERIOD_MS);
        m_ring_animation.setStartValue(0.0);
        m_ring_animation.setEndValue(1.0);
        m_ring_animation.setLoopCount(-1);
        QObject::connect(&m_ring_animation, &QVariantAnimation::valueChanged, this, [this] { update(); });

        m_ring_fade.setDuration(RING_FADE_DURATION_MS);
        QObject::connect(&m_ring_fade, &QVariantAnimation::valueChanged, this, [this] { update(); });
        QObject::connect(&m_ring_fade, &QVariantAnimation::finished, this, [this] { update_icon_size(); });

        m_progress_animation.setDuration(PROGRESS_GLIDE_DURATION_MS);
        QObject::connect(&m_progress_animation, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
            m_shown_progress = value.toReal();
            update();
        });
    }

    void set_progress(bool downloading, Optional<double> progress)
    {
        if (m_downloading == downloading && m_progress == progress)
            return;
        // The ring fades in as downloads start, and out as they end, showing how far they had got.
        if (m_downloading != downloading) {
            m_ring_fade.stop();
            if (!SystemAppearance::prefers_reduced_motion() && isVisible()) {
                m_ring_fade.setStartValue(downloading ? 0.0 : 1.0);
                m_ring_fade.setEndValue(downloading ? 1.0 : 0.0);
                m_ring_fade.start();
            }
        }
        if (m_downloading && !downloading)
            m_progress_at_end = m_shown_progress;
        // The ring glides to each new amount rather than jumping to it.
        m_progress_animation.stop();
        if (progress.has_value() && downloading) {
            if (!m_downloading || !m_progress.has_value() || SystemAppearance::prefers_reduced_motion()) {
                m_shown_progress = *progress;
            } else {
                m_progress_animation.setStartValue(m_shown_progress);
                m_progress_animation.setEndValue(*progress);
                m_progress_animation.start();
            }
        }
        m_downloading = downloading;
        m_progress = progress;
        auto should_turn = downloading && !progress.has_value() && isVisible();
        if (should_turn && m_ring_animation.state() != QAbstractAnimation::Running)
            m_ring_animation.start();
        else if (!should_turn)
            m_ring_animation.stop();
        update_icon_size();
        update();
    }

    void set_needs_attention(bool needs_attention)
    {
        if (m_needs_attention == needs_attention)
            return;
        m_needs_attention = needs_attention;
        update();
    }

private:
    // The arrow shrinks while the ring is around it, so that it keeps clear of the ring.
    void update_icon_size()
    {
        auto ring_is_shown = m_downloading || m_ring_fade.state() == QAbstractAnimation::Running;
        auto size = ring_is_shown ? ICON_SIZE_WITHIN_RING : TOOLBAR_ICON_SIZE;
        if (iconSize().width() != size)
            setIconSize({ size, size });
    }

    virtual void paintEvent(QPaintEvent* event) override
    {
        ToolbarButton::paintEvent(event);

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        auto palette = Theme::chrome_palette(*this);
        // NB: The arrow is drawn around the middle of the icon grid at 7.5, half a unit above and left of the middle of
        //     the icon, so the ring is centered on it there.
        auto grid_offset = 0.5 * iconSize().width() / CHROME_ICON_CANVAS_SIZE;
        auto center = QRectF(icon_rect()).center() - QPointF(grid_offset, grid_offset);
        auto ring_is_fading = m_ring_fade.state() == QAbstractAnimation::Running;
        if (m_downloading || ring_is_fading) {
            painter.save();
            if (ring_is_fading)
                painter.setOpacity(m_ring_fade.currentValue().toReal());
            auto progress = m_downloading ? (m_progress.has_value() ? Optional<double> { m_shown_progress } : Optional<double> {}) : m_progress_at_end;
            if (progress.has_value())
                ChromeStyle::paint_progress_ring(painter, palette, center, *progress);
            else
                ChromeStyle::paint_loading_ring(painter, palette, center, ChromeStyle::LoadingRingSize::ToolbarButton);
            painter.restore();
        }
        if (m_needs_attention) {
            QPointF dot_center { width() - 7.0, 6.0 };
            painter.setPen(Qt::NoPen);
            painter.setBrush(Theme::chrome(palette).toolbar);
            painter.drawEllipse(dot_center, 5.5, 5.5);
            painter.setBrush(Theme::chrome(palette).warning);
            painter.drawEllipse(dot_center, 3.5, 3.5);
        }
    }

    static constexpr int RING_FADE_DURATION_MS = 200;
    static constexpr int PROGRESS_GLIDE_DURATION_MS = 300;
    static constexpr int ICON_SIZE_WITHIN_RING = 14;

    bool m_downloading { false };
    Optional<double> m_progress;
    Optional<double> m_progress_at_end;
    double m_shown_progress { 0 };
    QVariantAnimation m_progress_animation;
    bool m_needs_attention { false };
    QVariantAnimation m_ring_animation;
    QVariantAnimation m_ring_fade;
};

// The feedback button ends the toolbar of builds that are still being tested, and opens the ways to send feedback. A
// dot marks it while crash reports wait to be reviewed.
class FeedbackButton final : public ToolbarButton {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit FeedbackButton(QWidget* parent)
        : ToolbarButton(parent)
    {
        setObjectName("LadybirdFeedbackButton");
        setToolTip("Send feedback");
        setAccessibleName("Send feedback");
        // NB: The button stays checked while the popover is open.
        setCheckable(true);
        setAutoRaise(true);
        setFocusPolicy(Qt::NoFocus);
        setIconSize({ TOOLBAR_ICON_SIZE, TOOLBAR_ICON_SIZE });
        setFixedSize(TOOLBAR_BUTTON_SIZE);
        setAttribute(Qt::WA_LayoutUsesWidgetRect);

        m_dot_animation.setDuration(Motion::BASE);
        m_dot_animation.setEasingCurve(Motion::enter_easing());
        m_dot_animation.setStartValue(0.0);
        m_dot_animation.setEndValue(1.0);
        QObject::connect(&m_dot_animation, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
            m_dot_scale = value.toDouble();
            update();
        });
    }

    void set_crash_reports_waiting(bool crash_reports_waiting)
    {
        if (m_crash_reports_waiting == crash_reports_waiting)
            return;
        m_crash_reports_waiting = crash_reports_waiting;
        setAccessibleName(crash_reports_waiting ? "Send feedback, crash reports waiting" : "Send feedback");

        // A dot that is already there when a window opens was not just earned, so it does not animate.
        m_dot_animation.stop();
        m_dot_scale = 1;
        if (crash_reports_waiting && isVisible() && !SystemAppearance::prefers_reduced_motion()) {
            m_dot_scale = 0;
            m_dot_animation.start();
        }
        update();
    }

private:
    virtual void paintEvent(QPaintEvent* event) override
    {
        ToolbarButton::paintEvent(event);
        if (!m_crash_reports_waiting)
            return;

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        auto palette = Theme::chrome_palette(*this);
        QPointF dot_center { width() - 9.5, 7.5 };
        painter.setPen(Qt::NoPen);
        painter.setBrush(Theme::chrome(palette).toolbar);
        painter.drawEllipse(dot_center, 5.5 * m_dot_scale, 5.5 * m_dot_scale);
        // NB: In the icon's color, the dot would fuse with the glyph it sits on.
        painter.setBrush(ChromeStyle::crash_reports_dot_color(palette));
        painter.drawEllipse(dot_center, 3.5 * m_dot_scale, 3.5 * m_dot_scale);
    }

    bool m_crash_reports_waiting { false };
    QVariantAnimation m_dot_animation;
    qreal m_dot_scale { 1 };
};

template<typename ButtonType = ToolbarButton>
static ButtonType* create_toolbar_button(QWidget& parent, QAction& action)
{
    auto* button = new ButtonType(&parent);
    button->setDefaultAction(&action);
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setIconSize({ TOOLBAR_ICON_SIZE, TOOLBAR_ICON_SIZE });
    button->setFixedSize(TOOLBAR_BUTTON_SIZE);
    // NB: The platform style pads tool buttons for its own frame, which would space them further apart than the design.
    button->setAttribute(Qt::WA_LayoutUsesWidgetRect);

    // FIXME: In Menu.cpp, we set the initial visibility of the action before we've associated it with this QToolButton.
    //        It would be nicer if we didn't have to do this here.
    button->setVisible(action.isVisible());

    return button;
}

// The buttons in the toolbar sit close together, while the address field keeps a wider gap on either side.
static constexpr int TOOLBAR_SPACING = 2;
// The separator after the collapsed sidebar's buttons keeps a little more room on either side.
static constexpr int SIDEBAR_SLOT_SEPARATOR_MARGIN = 6;
// NB: With the toolbar's spacing, the address field starts 8 px after the reload button.
static constexpr int TOOLBAR_LOCATION_EDIT_MARGIN = 6;
// The address field's focus ring reaches 3 px past its edge. With the toolbar's spacing, this room also puts the
// downloads button 6 px after the field.
static constexpr int TOOLBAR_LOCATION_FOCUS_RING_ROOM = 4;
// In the open sidebar, the navigation buttons have a row of their own, above the address field, and the toolbar's other
// buttons sit in a footer at its bottom.
static constexpr QSize SIDEBAR_NAVIGATION_BUTTON_SIZE { 26, 28 };
static constexpr int NAVIGATION_BUTTON_COUNT = 3;
static constexpr int SIDEBAR_FIELD_TOP_MARGIN = 4;
static constexpr int SIDEBAR_FIELD_BOTTOM_MARGIN = 8;
static constexpr int SIDEBAR_FOOTER_HEIGHT = 40;
// NB: The container draws the line under the toolbar along its bottom edge, below the toolbar's full height.
static constexpr int TOOLBAR_BOTTOM_LINE_HEIGHT = 1;
static constexpr int PERFORMANCE_MONITOR_ROW_MARGIN = 2;
// The address field and its suggestions are one surface. While it lists suggestions, the field grows downward into it,
// as wide as the field in a toolbar row, but no narrower than the minimum, and this wide over the page in the sidebar. It
// stays this far from the window's edge.
static constexpr int FIELD_PANEL_WIDTH = 600;
static constexpr int FIELD_PANEL_MINIMUM_WIDTH = 100;
static constexpr int FIELD_PANEL_WINDOW_MARGIN = 8;
// A line inset this far from the surface's sides sets the suggestions apart from the field, and the list has this much
// room around it.
static constexpr int FIELD_PANEL_DIVIDER_INSET = 8;
static constexpr int FIELD_PANEL_LIST_VERTICAL_PADDING = 6;
static constexpr int FIELD_PANEL_LIST_HORIZONTAL_PADDING = 3;

// The address field floats over its place in the toolbar, in a panel that is a native child of the window wherever the
// page stays native under it. So the panel stacks above the native views of the sidebar and the page, and can grow over
// the page, while the field keeps the keyboard focus. Elsewhere, the page steps aside while the panel is grown, and Qt
// paints them both.
class FieldPanel final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit FieldPanel(QWidget& window)
        : QWidget(&window)
    {
        setObjectName("LadybirdFieldPanel");
#if defined(AK_OS_MACOS) || defined(LADYBIRD_QT_USE_RHI_WIDGET)
        setAttribute(Qt::WA_DontCreateNativeAncestors);
        setAttribute(Qt::WA_NativeWindow);
#endif
    }

    bool is_expanded() const { return m_expanded; }
    void set_expanded(bool expanded)
    {
        if (m_expanded == expanded)
            return;
        m_expanded = expanded;
        // The surface casts the shadow of a popover, and the field's focus ring goes around all of it.
        if (expanded)
            m_shadow = &cast_floating_shadow(*this, ChromeStyle::LOCATION_EDIT_CORNER_RADIUS, FloatingShadowTone::FollowTheme, FloatingShadowKind::FocusedField);
        else
            delete m_shadow.data();
        round_corners();
        update();
    }

    void set_in_sidebar(bool in_sidebar)
    {
        if (m_in_sidebar == in_sidebar)
            return;
        m_in_sidebar = in_sidebar;
        update();
    }

    void set_suggestions_area(QWidget& suggestions_area) { m_suggestions_area = &suggestions_area; }

    // With the field at the bottom of the window, the suggestions are listed above it, and the line is above the field.
    void set_suggestions_above(bool above)
    {
        if (m_suggestions_above == above)
            return;
        m_suggestions_above = above;
        update();
    }

    void round_corners()
    {
#if defined(AK_OS_MACOS)
        // Asking for the native view would create the window's native window, even while the window is still being built.
        if (!internalWinId())
            return;
        if (m_expanded)
            round_appkit_view_corners(*this, ChromeStyle::LOCATION_EDIT_CORNER_RADIUS, Qt::transparent);
        else
            round_appkit_view_corners(*this, 0, Qt::transparent);
#endif
    }

private:
    virtual bool event(QEvent* event) override
    {
        if (event->type() == QEvent::WinIdChange)
            round_corners();
        return QWidget::event(event);
    }

    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        // At rest, the panel is the toolbar or the sidebar under the field.
        auto const& chrome = Theme::chrome(*this);
        if (!m_expanded) {
            painter.fillRect(rect(), m_in_sidebar ? chrome.sidebar : chrome.toolbar);
            return;
        }
#if defined(AK_OS_MACOS)
        // NB: The view rounds its corners itself (see round_corners()). Every pixel is painted, as one that isn't shows
        //     whatever was last drawn behind the native view.
        painter.fillRect(rect(), chrome.field_focused);
#else
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(chrome.field_focused);
        auto radius = static_cast<qreal>(ChromeStyle::LOCATION_EDIT_CORNER_RADIUS);
        painter.drawRoundedRect(QRectF(rect()), radius, radius);
#endif
        if (m_suggestions_area) {
            auto divider_y = m_suggestions_above ? m_suggestions_area->geometry().bottom() : m_suggestions_area->y();
            painter.fillRect(QRect(FIELD_PANEL_DIVIDER_INSET, divider_y, width() - (2 * FIELD_PANEL_DIVIDER_INSET), 1), Theme::panel().separator_soft);
        }
    }

    bool m_expanded { false };
    bool m_in_sidebar { false };
    bool m_suggestions_above { false };
    QPointer<QWidget> m_shadow;
    QPointer<QWidget> m_suggestions_area;
};

// With the address field at the bottom, its slot sits in this row. At the bottom of the page column, the row is the
// toolbar's color, and a line along its top sets it apart from the page, as the line under the toolbar does at the top.
// In the open sidebar, the sidebar shows through it.
class BottomFieldRow final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BottomFieldRow(QWidget& parent)
        : QWidget(&parent)
    {
        setObjectName("LadybirdBottomFieldRow");
        setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        // NB: The field is wider than a narrow window, which it shouldn't hold open.
        setMinimumWidth(1);
        auto* row_layout = new QHBoxLayout(this);
        row_layout->setSpacing(0);
    }

    bool is_in_sidebar() const { return m_in_sidebar; }
    void set_in_sidebar(bool in_sidebar)
    {
        if (m_in_sidebar == in_sidebar)
            return;
        m_in_sidebar = in_sidebar;
        update();
    }

private:
    virtual void paintEvent(QPaintEvent*) override
    {
        if (m_in_sidebar)
            return;
        QPainter painter(this);
        auto const& chrome = Theme::chrome(*this);
        painter.fillRect(rect(), chrome.toolbar);
        painter.fillRect(QRect(0, 0, width(), TOOLBAR_BOTTOM_LINE_HEIGHT), chrome.divider);
    }

    bool m_in_sidebar { false };
};

// NB: Window controls run to the window's edge. Without them, the address field ends the toolbar, and the room for its
//     focus ring takes the place of some of the toolbar's margin.
static int toolbar_left_margin(bool has_custom_window_controls)
{
    return has_custom_window_controls ? 0 : TOOLBAR_HORIZONTAL_MARGIN;
}

static constexpr int toolbar_right_margin(bool has_custom_window_controls)
{
    return has_custom_window_controls ? 0 : TOOLBAR_HORIZONTAL_MARGIN - TOOLBAR_LOCATION_FOCUS_RING_ROOM;
}
static constexpr int DOWNLOADS_POPOVER_WIDTH = 380;
static constexpr int DOWNLOADS_POPOVER_MAX_HEIGHT = 360;

// A small page with the file's extension on it.
class DownloadFileIcon final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit DownloadFileIcon(QWidget* parent)
        : QWidget(parent)
    {
        setFixedSize(28, 34);
    }

    void set_extension(QString extension)
    {
        m_extension = extension.toUpper().left(4);
        update();
    }

private:
    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        auto const& panel = Theme::panel();
        painter.setBrush(panel.page);
        painter.setPen(QPen(panel.separator, 1));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);

        auto font = this->font();
        font.setPixelSize(8);
        font.setWeight(QFont::Bold);
        painter.setFont(font);
        painter.setPen(panel.muted);
        painter.drawText(rect().adjusted(0, 0, 0, -4), Qt::AlignHCenter | Qt::AlignBottom, m_extension);
    }

    QString m_extension;
};

class DownloadRow final : public QFrame {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit DownloadRow(WebView::FileDownloader::Download const& download, QWidget* parent)
        : QFrame(parent)
        , m_download_id(download.id)
    {
        setObjectName("LadybirdDownloadRow");
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

        auto* row_layout = new QHBoxLayout(this);
        row_layout->setContentsMargins(10, 8, 6, 8);
        row_layout->setSpacing(12);

        m_file_icon = new DownloadFileIcon(this);
        row_layout->addWidget(m_file_icon, 0, Qt::AlignVCenter);

        auto* details_layout = new QVBoxLayout;
        details_layout->setContentsMargins(0, 0, 0, 0);
        details_layout->setSpacing(5);

        m_file_name_label = new ElidedLabel({}, Qt::ElideMiddle, this);
        m_file_name_label->setObjectName("LadybirdDownloadFileName");
        details_layout->addWidget(m_file_name_label);

        m_progress_bar = new QProgressBar(this);
        m_progress_bar->setObjectName("LadybirdDownloadProgress");
        m_progress_bar->setRange(0, 1000);
        m_progress_bar->setTextVisible(false);
        details_layout->addWidget(m_progress_bar);

        m_status_label = new ElidedLabel({}, Qt::ElideRight, this);
        m_status_label->setObjectName("LadybirdDownloadStatus");
        details_layout->addWidget(m_status_label);

        row_layout->addLayout(details_layout, 1);

        auto make_action = [&](ChromeIcon icon, QString const& tooltip, auto callback) {
            auto* button = new ToolbarButton(this);
            button->setObjectName("LadybirdDownloadAction");
            button->setAutoRaise(true);
            button->setIcon(create_chrome_icon(icon, Theme::panel().body));
            button->setIconSize({ 16, 16 });
            button->setFixedSize(28, 28);
            button->setToolTip(tooltip);
            button->setAccessibleName(tooltip);
            button->setFocusPolicy(Qt::TabFocus);
            QObject::connect(button, &QToolButton::clicked, this, [this, callback] { callback(*this); });
            row_layout->addWidget(button, 0, Qt::AlignVCenter);
            return button;
        };

        m_pause_button = make_action(ChromeIcon::Pause, "Pause", [](DownloadRow& row) {
            if (row.m_is_paused) {
                if (row.on_resume_download)
                    row.on_resume_download(row.m_download_id);
            } else if (row.on_pause_download) {
                row.on_pause_download(row.m_download_id);
            }
        });
        m_cancel_button = make_action(ChromeIcon::Close, "Cancel", [](DownloadRow& row) {
            if (row.on_cancel_download)
                row.on_cancel_download(row.m_download_id);
        });
        m_retry_button = make_action(ChromeIcon::Reload, "Retry", [](DownloadRow& row) {
            if (row.on_resume_download)
                row.on_resume_download(row.m_download_id);
        });
#if defined(AK_OS_MACOS)
        auto show_in_folder_name = "Show in Finder";
#elif defined(AK_OS_WINDOWS)
        auto show_in_folder_name = "Show in Explorer";
#else
        auto show_in_folder_name = "Show in Files";
#endif
        m_show_in_folder_button = make_action(ChromeIcon::Folder, show_in_folder_name, [](DownloadRow& row) {
            if (row.on_show_in_folder)
                row.on_show_in_folder(row.m_download_id);
        });

        (void)update_download(download, {});
    }

    u64 id() const { return m_download_id; }

    // With Nerd Mode on, the scope of the window, whose downloads the row may describe in full (NerdMode.md §5.8).
    bool update_download(WebView::FileDownloader::Download const& download, Optional<NerdScope> const& nerd_scope)
    {
        VERIFY(download.id == m_download_id);

        auto basename = qstring_from_ak_string(download.destination.basename());
        m_file_name_label->setText(basename);
        m_file_icon->set_extension(qstring_from_ak_string(download.destination.extension()));

        auto detail = nerd_scope.has_value() ? DownloadStatusDetail::Nerd : DownloadStatusDetail::Standard;
        auto status_text = qstring_from_ak_string(download_status_text(download, detail));
        m_status_label->setText(status_text);
        // NB: The figures of a live transfer change every update, and tabular digits keep the line from shifting.
        auto status_font = m_status_label->font();
        if (detail == DownloadStatusDetail::Nerd)
            status_font.setFeature(QFont::Tag("tnum"), 1);
        else
            status_font.unsetFeature(QFont::Tag("tnum"));
        if (status_font != m_status_label->font())
            m_status_label->setFont(status_font);
        Optional<String> nerd_tooltip;
        if (nerd_scope.has_value()) {
            auto identity_name = NerdTelemetry::identity_name(nerd_scope->identity_id).value_or({});
            nerd_tooltip = download_nerd_tooltip_text(download, *nerd_scope, identity_name);
        }
        if (nerd_tooltip.has_value()) {
            // NB: PlainTextEventFilter shows tooltips as plain text, so a URL or path that looks like markup stays text.
            auto tooltip = qstring_from_ak_string(*nerd_tooltip);
            m_file_name_label->setToolTip(tooltip);
            m_status_label->setToolTip(status_text + QStringLiteral("\n") + tooltip);
        } else {
            m_file_name_label->setToolTip(qstring_from_ak_string(download.destination.string()));
            m_status_label->setToolTip(status_text);
        }
        auto failed = download.status == WebView::FileDownloader::DownloadStatus::Failed;
        if (m_status_label->property("failed").toBool() != failed) {
            m_status_label->setProperty("failed", failed);
            m_status_label->style()->unpolish(m_status_label);
            m_status_label->style()->polish(m_status_label);
        }

        bool geometry_changed = false;
        auto set_visible = [&](QWidget& widget, bool visible) {
            if (widget.isHidden() == visible) {
                widget.setVisible(visible);
                geometry_changed = true;
            }
        };

        auto is_active = WebView::FileDownloader::status_is_active(download.status);
        auto progress = download.progress();
        set_visible(*m_progress_bar, is_active && progress.has_value());
        if (progress.has_value())
            m_progress_bar->setValue(static_cast<int>(*progress * 1000.0));

        m_is_paused = download.status == WebView::FileDownloader::DownloadStatus::Paused;
        m_pause_button->setIcon(create_chrome_icon(m_is_paused ? ChromeIcon::Download : ChromeIcon::Pause, Theme::chrome_palette(*this)));
        m_pause_button->setToolTip(m_is_paused ? "Resume" : "Pause");
        m_pause_button->setAccessibleName(m_pause_button->toolTip());

        set_visible(*m_pause_button, download.can_resume && is_active);
        set_visible(*m_cancel_button, is_active);
        set_visible(*m_retry_button, failed && download.can_resume);
        set_visible(*m_show_in_folder_button, download.status == WebView::FileDownloader::DownloadStatus::Completed);

        return geometry_changed;
    }

    Function<void(u64)> on_cancel_download;
    Function<void(u64)> on_pause_download;
    Function<void(u64)> on_resume_download;
    Function<void(u64)> on_show_in_folder;

private:
    u64 m_download_id { 0 };
    bool m_is_paused { false };
    DownloadFileIcon* m_file_icon { nullptr };
    ElidedLabel* m_file_name_label { nullptr };
    ElidedLabel* m_status_label { nullptr };
    QProgressBar* m_progress_bar { nullptr };
    QToolButton* m_pause_button { nullptr };
    QToolButton* m_cancel_button { nullptr };
    QToolButton* m_retry_button { nullptr };
    QToolButton* m_show_in_folder_button { nullptr };
};

class DownloadsPopover final : public Popover {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit DownloadsPopover(QWidget* parent)
        : Popover(parent)
    {
        card().setObjectName("LadybirdDownloadsPopover");
        card().setFixedWidth(DOWNLOADS_POPOVER_WIDTH);

        auto* layout = new QVBoxLayout(&card());
        layout->setContentsMargins(6, 12, 6, 6);
        layout->setSpacing(0);

        auto* header = new QHBoxLayout;
        header->setContentsMargins(10, 0, 4, 6);
        auto* title = new QLabel("Downloads", this);
        title->setObjectName("LadybirdDownloadsPopoverTitle");
        header->addWidget(title, 1);
        auto* clear_button = new QPushButton("Clear finished", this);
        clear_button->setObjectName("LadybirdPopoverLink");
        clear_button->setCursor(Qt::PointingHandCursor);
        QObject::connect(clear_button, &QPushButton::clicked, this, [this] {
            if (on_clear_finished)
                on_clear_finished();
        });
        header->addWidget(clear_button);
        layout->addLayout(header);

        m_empty_label = new QLabel("No downloads", this);
        m_empty_label->setObjectName("LadybirdDownloadsEmpty");
        m_empty_label->setAlignment(Qt::AlignCenter);
        m_empty_label->setMinimumHeight(80);
        layout->addWidget(m_empty_label);

        m_scroll_area = new QScrollArea(this);
        m_scroll_area->setObjectName("LadybirdDownloadsPopoverScroll");
        m_scroll_area->setFrameShape(QFrame::NoFrame);
        m_scroll_area->setWidgetResizable(true);
        m_scroll_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_scroll_area->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

        m_rows_widget = new QWidget(m_scroll_area);
        m_rows_widget->setObjectName("LadybirdDownloadsPopoverRows");
        m_rows_widget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        m_rows_layout = new QVBoxLayout(m_rows_widget);
        m_rows_layout->setContentsMargins(0, 0, 0, 0);
        m_rows_layout->setSpacing(0);
        m_scroll_area->setWidget(m_rows_widget);
        layout->addWidget(m_scroll_area);

        auto* separator = new QFrame(this);
        separator->setObjectName("LadybirdPopoverSeparator");
        separator->setFixedHeight(1);
        auto* separator_row = new QHBoxLayout;
        separator_row->setContentsMargins(10, 4, 10, 4);
        separator_row->addWidget(separator);
        layout->addLayout(separator_row);

        auto* show_all_button = new QPushButton("Show all downloads", this);
        show_all_button->setObjectName("LadybirdPopoverRow");
        QObject::connect(show_all_button, &QPushButton::clicked, this, [this] {
            if (on_open_all_downloads)
                on_open_all_downloads();
        });
        layout->addWidget(show_all_button);
    }

    void update_chrome_style(QPalette const& palette)
    {
        setPalette(palette);
        setStyleSheet(ChromeStyle::downloads_popover_style_sheet(palette));
    }

    bool set_downloads(ReadonlySpan<WebView::FileDownloader::Download> downloads, Optional<NerdScope> const& nerd_scope)
    {
        bool geometry_changed = false;
        auto visible_downloads = recent_downloads_for_popover(downloads);

        if (!rows_match(visible_downloads)) {
            rebuild_rows(visible_downloads);
            geometry_changed = true;
        }
        for (size_t i = 0; i < visible_downloads.size(); ++i) {
            if (m_download_rows[i]->update_download(*visible_downloads[i], nerd_scope))
                geometry_changed = true;
        }

        auto is_empty = visible_downloads.is_empty();
        auto empty_label_is_visible = !m_empty_label->isHidden();
        if (empty_label_is_visible != is_empty) {
            m_empty_label->setVisible(is_empty);
            geometry_changed = true;
        }
        auto scroll_area_is_visible = !m_scroll_area->isHidden();
        if (scroll_area_is_visible == is_empty) {
            m_scroll_area->setVisible(!is_empty);
            geometry_changed = true;
        }

        return geometry_changed;
    }

    Function<void(u64)> on_cancel_download;
    Function<void(u64)> on_pause_download;
    Function<void(u64)> on_resume_download;
    Function<void(u64)> on_show_in_folder;
    Function<void()> on_clear_finished;
    Function<void()> on_open_all_downloads;

private:
    bool rows_match(Vector<WebView::FileDownloader::Download const*> const& downloads) const
    {
        if (m_download_rows.size() != downloads.size())
            return false;

        for (size_t i = 0; i < downloads.size(); ++i) {
            if (m_download_rows[i]->id() != downloads[i]->id)
                return false;
        }

        return true;
    }

    void rebuild_rows(Vector<WebView::FileDownloader::Download const*> const& downloads)
    {
        clear_rows();
        m_download_rows.ensure_capacity(downloads.size());

        for (auto* download : downloads) {
            auto* row = new DownloadRow(*download, m_rows_widget);
            row->on_cancel_download = [this](u64 id) {
                if (on_cancel_download)
                    on_cancel_download(id);
            };
            row->on_pause_download = [this](u64 id) {
                if (on_pause_download)
                    on_pause_download(id);
            };
            row->on_resume_download = [this](u64 id) {
                if (on_resume_download)
                    on_resume_download(id);
            };
            row->on_show_in_folder = [this](u64 id) {
                if (on_show_in_folder)
                    on_show_in_folder(id);
            };
            m_rows_layout->addWidget(row);
            m_download_rows.append(row);
        }
    }

    void clear_rows()
    {
        while (auto* item = m_rows_layout->takeAt(0)) {
            if (auto* widget = item->widget())
                delete widget;
            delete item;
        }
        m_download_rows.clear();
    }

    QLabel* m_empty_label { nullptr };
    QScrollArea* m_scroll_area { nullptr };
    QWidget* m_rows_widget { nullptr };
    QVBoxLayout* m_rows_layout { nullptr };
    Vector<DownloadRow*> m_download_rows;
};

WindowToolbar::WindowToolbar(WebView::IsPrivate is_private, QWidget* parent)
    : QWidget(parent)
    , WebView::SettingsObserver(Application::settings())
    , m_is_private(is_private)
    , m_window_controls_on_left(window_controls_on_left())
{
    auto& application = ApplicationActions::the();

    setObjectName("LadybirdToolbarContainer");
    // NB: The style sheet paints the toolbar's background, which a QWidget subclass only draws when asked to.
    setAttribute(Qt::WA_StyledBackground);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    m_toolbar = new QWidget(this);
    m_toolbar->setObjectName("LadybirdNavigationToolbar");
    m_toolbar->setFixedHeight(browser_chrome_layout_policy().toolbar_height);
    m_toolbar->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);

    auto* toolbar_container_layout = new QVBoxLayout(this);
    toolbar_container_layout->setSpacing(0);
    toolbar_container_layout->setContentsMargins(0, 0, 0, TOOLBAR_BOTTOM_LINE_HEIGHT);

    m_extension_buttons = new ExtensionButtons(m_toolbar);
    m_extension_buttons->set_nerd_mode(NerdTelemetry::the().is_enabled());
    QObject::connect(&NerdTelemetry::the(), &NerdTelemetry::nerd_mode_toggled, m_extension_buttons, [buttons = m_extension_buttons](bool enabled) {
        buttons->set_nerd_mode(enabled);
    });
    m_extension_buttons->on_invoke = [this](auto const& id) {
        if (m_tab)
            HubConnection::the().async_view_invoke_extension(m_tab->view().view_id(), id);
    };
    m_extension_buttons->on_pin = [this](auto const& id, bool pinned) {
        if (m_tab)
            HubConnection::the().async_view_pin_extension(m_tab->view().view_id(), id, pinned);
    };
    m_extension_buttons->on_sidebar = [this](auto const& id) {
        if (m_tab)
            HubConnection::the().async_view_toggle_extension_sidebar(m_tab->view().view_id(), id);
    };
    m_extension_buttons->on_options = [this](auto const& id) {
        if (m_tab)
            HubConnection::the().async_view_open_extension_options(m_tab->view().view_id(), id);
    };
    m_extension_buttons->on_manage = [this] {
        browser_window().new_tab_from_url(URL::URL::about("addons"sv), Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
    };
    m_extension_buttons->on_update = [this] {
        browser_window().new_tab_from_url(URL::URL::about("addons"sv), Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
    };

    m_downloads_button = new DownloadsButton(m_toolbar);
    QObject::connect(m_downloads_button, &QToolButton::clicked, this, [this] {
        // NB: The button only stays checked while the list is open, which showing it sees to.
        m_downloads_button->setChecked(m_downloads_popover && m_downloads_popover->isVisible());
        show_downloads_popover();
    });

    if constexpr (has_feedback_button) {
        m_feedback_button = new FeedbackButton(m_toolbar);
        QObject::connect(m_feedback_button, &QToolButton::clicked, this, [this] {
            // NB: The button only stays checked while the popover is open, which showing it sees to.
            m_feedback_button->setChecked(m_feedback_popover && m_feedback_popover->isVisible());
            show_feedback_popover();
        });
    }

    m_navigate_back_action.action().setEnabled(false);
    m_navigate_forward_action.action().setEnabled(false);
    // NB: The application's reload actions own the shortcuts, so the window and its View menu share one action for each.
    //     The window also stays shown while a page is full screen, which the toolbar doesn't.
    m_reload_action = create_application_action(*this, application.reload_action());
    m_reload_action->setShortcuts({});
    m_reload_bypassing_cache_action = create_application_action(*this, application.reload_bypassing_cache_action());
    m_reload_bypassing_cache_action->setShortcuts({});
    m_stop_action = new QAction("Stop", this);
    m_stop_action->setToolTip("Stop loading this page");
    QObject::connect(m_stop_action, &QAction::triggered, this, [this] {
        if (m_tab && m_tab->is_loaded())
            m_tab->view().stop_loading();
    });
    m_open_downloads_page_action = create_application_action(*this, application.open_downloads_page_action());

    m_window_controls_separator = new QWidget(m_toolbar);
    m_window_controls_separator->setObjectName("LadybirdToolbarWindowControlsSeparator");
    m_window_controls_separator->setFixedSize(1, 22);
    m_window_controls_separator->setAttribute(Qt::WA_TransparentForMouseEvents);

    if constexpr (use_native_macos_window_controls()) {
        auto const native_controls_width = NATIVE_MACOS_WINDOW_CONTROLS_WIDTH + NATIVE_MACOS_WINDOW_CONTROLS_GAP;
        m_window_controls = create_window_controls_spacer(*m_toolbar, "LadybirdToolbarWindowControls", { native_controls_width, 38 });
    } else {
        auto window_control_buttons = create_window_control_buttons(*m_toolbar, "LadybirdToolbarWindowControls", { 16, 16 }, { 38, 38 });
        m_window_controls = window_control_buttons.container;
        m_minimize_window_button = window_control_buttons.minimize;
        m_maximize_window_button = window_control_buttons.maximize;
        m_close_window_button = window_control_buttons.close;

        QObject::connect(m_minimize_window_button, &QToolButton::clicked, this, [this] {
            window()->showMinimized();
        });
        QObject::connect(m_maximize_window_button, &QToolButton::clicked, this, [this] {
            if (window()->isMaximized())
                window()->showNormal();
            else
                window()->showMaximized();
        });
        QObject::connect(m_close_window_button, &QToolButton::clicked, this, [this] {
            window()->close();
        });
    }

    auto* navigation_button_cluster = new QWidget(m_toolbar);
    navigation_button_cluster->setObjectName("LadybirdNavigationButtons");
    m_navigation_buttons = navigation_button_cluster;
    navigation_button_cluster->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    auto* navigation_button_layout = new QHBoxLayout(navigation_button_cluster);
    navigation_button_layout->setSpacing(TOOLBAR_SPACING);
    navigation_button_layout->setContentsMargins(0, 0, 0, 0);

    navigation_button_layout->addWidget(create_navigation_history_toolbar_button(*navigation_button_cluster, m_navigate_back_action.action(), -1));
    navigation_button_layout->addWidget(create_navigation_history_toolbar_button(*navigation_button_cluster, m_navigate_forward_action.action(), 1));
    m_reload_button = create_toolbar_button<ReloadButton>(*navigation_button_cluster, *m_reload_action);
    m_reload_button->set_actions(*m_reload_action, *m_reload_bypassing_cache_action, *m_stop_action);
    m_reload_button->on_open_in_new_tab = [this](auto activate_tab) {
        if (m_tab)
            browser_window().duplicate_tab(*m_tab, activate_tab);
    };
    navigation_button_layout->addWidget(m_reload_button);

    m_location_edit_container = new QWidget(m_toolbar);
    m_location_edit_container->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    m_location_edit_layout = new QHBoxLayout(m_location_edit_container);
    m_location_edit_layout->setSpacing(0);

    m_performance_monitor_row = new QWidget(this);
    m_performance_monitor_row->setAutoFillBackground(true);
    // NB: The monitor is wider than a narrow window, which it shouldn't hold open.
    m_performance_monitor_row->setMinimumWidth(1);
    auto* performance_monitor_row_layout = new QHBoxLayout(m_performance_monitor_row);
    performance_monitor_row_layout->setContentsMargins(TOOLBAR_HORIZONTAL_MARGIN, PERFORMANCE_MONITOR_ROW_MARGIN, TOOLBAR_HORIZONTAL_MARGIN, PERFORMANCE_MONITOR_ROW_MARGIN);
    m_performance_monitor = new PerformanceMonitorWidget(m_performance_monitor_row);
    performance_monitor_row_layout->addWidget(m_performance_monitor);
    performance_monitor_row_layout->addStretch(1);
    m_performance_strip = new PerformanceStrip(*this, *m_performance_monitor);
    update_performance_monitor_row();

    m_sidebar_slot = new QWidget(m_toolbar);
    m_sidebar_slot->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    auto* sidebar_slot_layout = new QHBoxLayout(m_sidebar_slot);
    // The Ladybird button keeps as clear of the traffic lights as on the tab strip.
    auto sidebar_slot_leading_margin = 0;
    if constexpr (use_native_macos_window_controls())
        sidebar_slot_leading_margin = NATIVE_MACOS_WINDOW_CONTROLS_INSET + NATIVE_MACOS_WINDOW_CONTROLS_WIDTH + LADYBIRD_BUTTON_TRAFFIC_LIGHTS_GAP - LADYBIRD_BUTTON_FOCUS_RING_ROOM - (TOOLBAR_HORIZONTAL_MARGIN + NATIVE_MACOS_WINDOW_CONTROLS_WIDTH + NATIVE_MACOS_WINDOW_CONTROLS_GAP + TOOLBAR_SPACING);
    sidebar_slot_layout->setContentsMargins(sidebar_slot_leading_margin, 0, 0, 0);
    sidebar_slot_layout->setSpacing(TOOLBAR_SPACING);
    // NB: The separator sits where the open sidebar's edge does, so the toolbar's contents keep their place as it toggles.
    sidebar_slot_layout->addSpacing(SIDEBAR_SLOT_SEPARATOR_MARGIN - 1);
    auto* sidebar_slot_separator = new QWidget(m_sidebar_slot);
    sidebar_slot_separator->setObjectName("LadybirdToolbarWindowControlsSeparator");
    sidebar_slot_separator->setFixedSize(1, 16);
    sidebar_slot_separator->setAttribute(Qt::WA_TransparentForMouseEvents);
    sidebar_slot_layout->addWidget(sidebar_slot_separator, 0, Qt::AlignVCenter);
    sidebar_slot_layout->addSpacing(SIDEBAR_SLOT_SEPARATOR_MARGIN);
    m_sidebar_slot->hide();

    m_trailing_sidebar_slot = new QWidget(m_toolbar);
    m_trailing_sidebar_slot->setObjectName("LadybirdTrailingSidebarSlot");
    m_trailing_sidebar_slot->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    auto* trailing_sidebar_slot_layout = new QHBoxLayout(m_trailing_sidebar_slot);
    trailing_sidebar_slot_layout->setContentsMargins(0, 0, 0, 0);
    trailing_sidebar_slot_layout->setSpacing(TOOLBAR_SPACING);
    m_trailing_sidebar_slot->hide();

    m_sidebar_footer = new QWidget(this);
    m_sidebar_footer->setObjectName("LadybirdSidebarFooter");
    m_sidebar_footer->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    auto* sidebar_footer_layout = new QHBoxLayout(m_sidebar_footer);
    sidebar_footer_layout->setContentsMargins(0, 0, 0, 0);
    sidebar_footer_layout->setSpacing(TOOLBAR_SPACING);
    sidebar_footer_layout->addStrut(SIDEBAR_FOOTER_HEIGHT);
    sidebar_footer_layout->addStretch(1);
    m_sidebar_footer->hide();

    m_address_bar_position = Application::settings().address_bar_position();
    m_bottom_field_row = new BottomFieldRow(*this);
    m_bottom_field_row->hide();

    lay_out_as_row();
    toolbar_container_layout->addWidget(m_toolbar);

    recreate_icons();
    update_chrome_style();
    set_window_controls_visible(false);
    update_feedback_button();
    config_variable_changed(WebView::ConfigVariableID::ShowFeedbackButton);
}

// NB: The tabs' address fields are in the field's container, which goes back to the toolbar, so it is torn down with it
//     as it is in a row. A window that was never shown deletes the panel first, and the container with it.
WindowToolbar::~WindowToolbar()
{
    qApp->removeEventFilter(this);
    if (!m_field_panel)
        return;
    m_location_edit_container->setParent(m_toolbar);
    delete m_field_panel.data();
}

int WindowToolbar::navigation_buttons_width_in_sidebar()
{
    return NAVIGATION_BUTTON_COUNT * SIDEBAR_NAVIGATION_BUTTON_SIZE.width();
}

int WindowToolbar::sidebar_footer_height()
{
    return SIDEBAR_FOOTER_HEIGHT;
}

void WindowToolbar::set_sidebar_footer_leading_room(int room)
{
    m_sidebar_footer_leading_room = room;
    auto margins = m_sidebar_footer->layout()->contentsMargins();
    margins.setLeft(room);
    m_sidebar_footer->layout()->setContentsMargins(margins);
}

void WindowToolbar::size_navigation_buttons(QSize size, int spacing)
{
    for (auto* button : m_navigation_buttons->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly))
        static_cast<ToolbarButton*>(button)->set_size(size);
    m_navigation_buttons->layout()->setSpacing(spacing);
}

void WindowToolbar::restore_trailing_sidebar_slot()
{
    if (m_arrangement != ToolbarArrangement::Row || m_trailing_sidebar_slot->parentWidget() == m_toolbar)
        return;
    auto* row_layout = static_cast<QBoxLayout*>(m_toolbar->layout());
    auto index = m_window_controls_on_left ? row_layout->count() : row_layout->indexOf(m_window_controls_separator);
    row_layout->insertWidget(index, m_trailing_sidebar_slot, 0, Qt::AlignVCenter);
}

int WindowToolbar::trailing_sidebar_slot_right_inset(bool window_controls_visible) const
{
    auto has_trailing_controls = !use_native_macos_window_controls() && !m_window_controls_on_left && window_controls_visible;
    auto inset = toolbar_right_margin(has_trailing_controls);
    if (has_trailing_controls)
        inset += m_window_controls->sizeHint().width() + m_window_controls_separator->width() + (2 * TOOLBAR_SPACING);
    return inset;
}

void WindowToolbar::lay_out_as_row()
{
    size_navigation_buttons(TOOLBAR_BUTTON_SIZE, TOOLBAR_SPACING);

    auto* toolbar_layout = new QHBoxLayout(m_toolbar);
    toolbar_layout->setSpacing(TOOLBAR_SPACING);
    toolbar_layout->setContentsMargins(TOOLBAR_HORIZONTAL_MARGIN, 0, toolbar_right_margin(false), 0);

    if (m_window_controls_on_left) {
        toolbar_layout->addWidget(m_window_controls, 0, Qt::AlignVCenter);
        if constexpr (!use_native_macos_window_controls())
            toolbar_layout->addWidget(m_window_controls_separator, 0, Qt::AlignVCenter);
    }
    toolbar_layout->addWidget(m_sidebar_slot, 0, Qt::AlignVCenter);
    toolbar_layout->addWidget(m_navigation_buttons, 0, Qt::AlignVCenter);
    m_navigation_buttons->show();
    // NB: With the field at the bottom, the buttons after it keep their place at the end of the row.
    if (field_is_at_bottom()) {
        place_field_slot_in_bottom_row();
        toolbar_layout->addStretch(1);
    } else {
        m_bottom_field_row->layout()->removeWidget(&field_slot());
        toolbar_layout->addWidget(&field_slot(), 1);
    }
    toolbar_layout->addWidget(m_extension_buttons, 0, Qt::AlignVCenter);
    toolbar_layout->addWidget(m_downloads_button, 0, Qt::AlignVCenter);
    if (m_feedback_button)
        toolbar_layout->addWidget(m_feedback_button, 0, Qt::AlignVCenter);
    toolbar_layout->addWidget(m_trailing_sidebar_slot, 0, Qt::AlignVCenter);
    if (!m_window_controls_on_left) {
        toolbar_layout->addWidget(m_window_controls_separator, 0, Qt::AlignVCenter);
        toolbar_layout->addWidget(m_window_controls, 0, Qt::AlignVCenter);
    }

    host_field_in_panel();
    layout()->setContentsMargins(0, 0, 0, TOOLBAR_BOTTOM_LINE_HEIGHT);
}

// In the open sidebar, the address field takes the sidebar's width below its top row, which holds the navigation buttons.
// The other buttons move to the footer at the sidebar's bottom.
void WindowToolbar::lay_out_in_sidebar()
{
    size_navigation_buttons(SIDEBAR_NAVIGATION_BUTTON_SIZE, 0);

    auto* toolbar_layout = new QVBoxLayout(m_toolbar);
    toolbar_layout->setSpacing(0);
    toolbar_layout->setContentsMargins(0, 0, 0, 0);

    // NB: With the field at the bottom, it sits above the sidebar's footer instead, and the toolbar has nothing left
    //     below the sidebar's top row.
    if (field_is_at_bottom()) {
        place_field_slot_in_bottom_row();
    } else {
        auto* field_row = new QHBoxLayout;
        // NB: The field's container leaves room for its focus ring all around, which the row's margins make up for.
        auto ring_room = TOOLBAR_LOCATION_FOCUS_RING_ROOM;
        field_row->setContentsMargins(m_sidebar_inset - ring_room, SIDEBAR_FIELD_TOP_MARGIN - ring_room, m_sidebar_inset - ring_room, SIDEBAR_FIELD_BOTTOM_MARGIN - ring_room);
        m_bottom_field_row->layout()->removeWidget(&field_slot());
        field_row->addWidget(&field_slot(), 1);
        toolbar_layout->addLayout(field_row);
    }
    host_field_in_panel();

    // NB: What the sidebar has no room for stays hidden, as widgets left out of a layout would show where they last were.
    m_sidebar_slot->hide();
    m_trailing_sidebar_slot->hide();
    m_window_controls->hide();
    m_window_controls_separator->hide();

    auto* footer_layout = static_cast<QBoxLayout*>(m_sidebar_footer->layout());
    footer_layout->addWidget(m_extension_buttons, 0, Qt::AlignVCenter);
    footer_layout->addWidget(m_downloads_button, 0, Qt::AlignVCenter);
    if (m_feedback_button)
        footer_layout->addWidget(m_feedback_button, 0, Qt::AlignVCenter);
    footer_layout->setContentsMargins(m_sidebar_footer_leading_room, 0, m_sidebar_inset, 0);

    layout()->setContentsMargins(0, 0, 0, 0);
}

QWidget& WindowToolbar::field_slot()
{
    if (!m_field_panel)
        create_field_panel();
    return *m_field_slot;
}

// The field leaves room for its focus ring around it in its panel, except where the toolbar's margin already does.
QMargins WindowToolbar::field_margins_at_rest() const
{
    auto ring_room = TOOLBAR_LOCATION_FOCUS_RING_ROOM;
    if (m_arrangement == ToolbarArrangement::Sidebar || field_is_at_bottom())
        return { ring_room, ring_room, ring_room, ring_room };
    return { TOOLBAR_LOCATION_EDIT_MARGIN, ring_room, ring_room, ring_room };
}

void WindowToolbar::host_field_in_panel()
{
    m_location_edit_layout->setContentsMargins(field_margins_at_rest());

    // The suggestions are listed toward the page: below the field at the top, and above it at the bottom, with the line
    // between them and the field on the field's side.
    auto* panel_layout = static_cast<QBoxLayout*>(m_field_panel->layout());
    auto at_bottom = field_is_at_bottom();
    panel_layout->removeWidget(m_location_edit_container);
    panel_layout->insertWidget(at_bottom ? -1 : 0, m_location_edit_container);
    auto vertical_padding = FIELD_PANEL_LIST_VERTICAL_PADDING;
    auto horizontal_padding = FIELD_PANEL_LIST_HORIZONTAL_PADDING;
    m_suggestions_area->layout()->setContentsMargins(horizontal_padding, at_bottom ? vertical_padding : 1 + vertical_padding, horizontal_padding, at_bottom ? 1 + vertical_padding : vertical_padding);
    m_field_panel->set_suggestions_above(at_bottom);
    m_location_edit_container->show();
    m_field_slot->show();

    // NB: The panel follows the slot as the slot or any of its ancestors moves.
    for (QWidget* widget = m_field_slot; widget; widget = widget->parentWidget())
        widget->installEventFilter(this);
}

void WindowToolbar::create_field_panel()
{
    m_field_panel = new FieldPanel(*window());
    m_field_panel->setStyleSheet(styleSheet());
    m_field_panel->installEventFilter(this);
    auto* panel_layout = new QVBoxLayout(m_field_panel);
    panel_layout->setContentsMargins(0, 0, 0, 0);
    panel_layout->setSpacing(0);

    // The suggestions are past the line beside the field, which host_field_in_panel() puts on the page's side.
    m_suggestions_area = new QWidget(m_field_panel);
    auto* suggestions_layout = new QVBoxLayout(m_suggestions_area);
    auto vertical_padding = FIELD_PANEL_LIST_VERTICAL_PADDING;
    auto horizontal_padding = FIELD_PANEL_LIST_HORIZONTAL_PADDING;
    suggestions_layout->setContentsMargins(horizontal_padding, 1 + vertical_padding, horizontal_padding, vertical_padding);
    suggestions_layout->setSpacing(0);
    panel_layout->addWidget(m_suggestions_area);
    m_suggestions_area->hide();
    m_field_panel->set_suggestions_area(*m_suggestions_area);

    m_field_slot = new QWidget(m_toolbar);
    m_field_slot->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    m_field_slot->hide();
}

// The field grows into the panel while it lists suggestions. Without any, it stays where it is.
bool WindowToolbar::field_panel_should_expand() const
{
    return m_location_edit && m_location_edit->is_editing_location() && m_location_edit->isVisible()
        && m_location_edit->property("autocompleteOpen").toBool();
}

// NB: The sidebar's native view is raised as the sidebar is laid out. Raising the panel as a widget does nothing while it
//     is already the window's topmost child, so its native view is raised too.
void WindowToolbar::raise_field_panel()
{
    m_field_panel->raise();
    if (auto* handle = m_field_panel->windowHandle()) {
        handle->raise();
        // NB: This lets the panel's shadow follow it.
        QEvent z_order_change(QEvent::ZOrderChange);
        QCoreApplication::sendEvent(m_field_panel, &z_order_change);
    }

#if defined(AK_OS_MACOS)
    ensure_appkit_window_is_exposed(*m_field_panel);
#endif
}

void WindowToolbar::update_field_panel()
{
    if (!m_field_panel || !m_field_slot || !m_bottom_field_row)
        return;

    auto expanded = field_panel_should_expand();
    if (expanded != m_field_panel->is_expanded()) {
        m_field_panel->set_expanded(expanded);
        m_suggestions_area->setVisible(expanded);
        // NB: The grown panel is the field's surface, so the field fills its top row, where it was.
        m_location_edit_layout->setContentsMargins(expanded ? QMargins() : field_margins_at_rest());
        // A click outside the grown panel shrinks it back.
        if (expanded)
            qApp->installEventFilter(this);
        else
            qApp->removeEventFilter(this);
    }

    // NB: At rest, the panel takes the color of what the slot is in.
    auto slot_is_in_sidebar = field_is_at_bottom() ? m_bottom_field_row->is_in_sidebar() : m_arrangement == ToolbarArrangement::Sidebar;
    m_field_panel->set_in_sidebar(slot_is_in_sidebar);

    // NB: The slot keeps the field's place in the toolbar.
    auto margins_at_rest = field_margins_at_rest();
    auto field_height = m_location_edit_container->sizeHint().height() - m_location_edit_layout->contentsMargins().top() - m_location_edit_layout->contentsMargins().bottom();
    m_field_slot->setFixedHeight(field_height + margins_at_rest.top() + margins_at_rest.bottom());
    if (!m_field_slot->isVisible()) {
        m_field_panel->hide();
        return;
    }

    auto& window = *m_field_panel->parentWidget();
    auto position = m_field_slot->mapTo(&window, QPoint());
    QSize size = m_field_slot->size();
    // NB: While the sidebar opens or closes, the slot reaches past its edge. The panel ends there, as the sidebar does
    //     not clip a native view that lies over it.
    QRect visible_rect(QPoint(), size);
    for (QWidget* widget = m_field_slot; widget->parentWidget() && widget->parentWidget() != &window; widget = widget->parentWidget())
        visible_rect = visible_rect.translated(widget->pos()) & QRect(QPoint(), widget->parentWidget()->size());
    size.setWidth(max(0, min(size.width(), visible_rect.width())));
    // NB: The clip is the toolbar's row, which only the field at the top is in.
    if (m_field_clip.has_value() && !expanded && !field_is_at_bottom()) {
        auto clipped = QRect(position, size) & *m_field_clip;
        size.setHeight(max(0, clipped.bottom() + 1 - position.y()));
    }
    if (expanded) {
        auto field_rect = QRect(position, m_field_slot->size()).marginsRemoved(margins_at_rest);
        position = field_rect.topLeft();
        auto wanted_width = slot_is_in_sidebar ? FIELD_PANEL_WIDTH : FIELD_PANEL_MINIMUM_WIDTH;
        auto width = max(field_rect.width(), min(wanted_width, window.width() - position.x() - FIELD_PANEL_WINDOW_MARGIN));
        if (field_is_at_bottom()) {
            // NB: At the bottom, the panel grows upward from the field, which stays where it is as the list changes,
            //     and the panel stays within the window's top edge, where the list scrolls instead.
            auto height = min(m_field_panel->sizeHint().height(), field_rect.bottom() + 1);
            position.setY(field_rect.bottom() + 1 - height);
            size = QSize(width, height);
        } else {
            size = QSize(width, min(m_field_panel->sizeHint().height(), window.height() - position.y()));
        }
    }
    m_field_panel->setGeometry(QRect(position, size));
    m_field_panel->show();
    raise_field_panel();
}

bool WindowToolbar::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Resize && watched == window() && m_extension_buttons)
        m_extension_buttons->set_pin_capacity(m_arrangement == ToolbarArrangement::Sidebar ? 0 : qBound(0, (window()->width() - 560) / 100, 6));
    if (!m_field_panel || !m_field_slot)
        return false;

    // NB: While the panel is grown, this filters the application's events, to see clicks outside of it.
    auto type = event->type();
    if (type == QEvent::MouseButtonPress && m_field_panel->is_expanded() && !QApplication::activePopupWidget()) {
        auto global_position = static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
        auto panel_rect = QRect(m_field_panel->mapToGlobal(QPoint()), m_field_panel->size());
        if (!panel_rect.contains(global_position) && m_location_edit && m_location_edit->hasFocus())
            m_location_edit->clearFocus();
        return false;
    }

    if (watched == m_location_edit && type == QEvent::DynamicPropertyChange) {
        if (static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == "autocompleteOpen")
            update_field_panel();
        return false;
    }

    auto* widget = qobject_cast<QWidget*>(watched);
    if (!widget || !(widget == m_field_panel || widget == m_field_slot || widget->isAncestorOf(m_field_slot)))
        return false;
    // NB: The slot's new ancestors are followed too, as the sidebar takes the toolbar in.
    if (type == QEvent::ParentChange && widget != m_field_panel) {
        for (QWidget* ancestor = m_field_slot; ancestor; ancestor = ancestor->parentWidget())
            ancestor->installEventFilter(this);
    }
    if (first_is_one_of(type, QEvent::Move, QEvent::Resize, QEvent::Show, QEvent::Hide, QEvent::LayoutRequest, QEvent::ParentChange))
        update_field_panel();
    // NB: The panel stays above the sidebar as the sidebar is raised. Its own change of order comes from raising it.
    else if (type == QEvent::ZOrderChange && widget != m_field_panel && m_field_panel->isVisible())
        raise_field_panel();
    return false;
}

void WindowToolbar::set_arrangement(ToolbarArrangement arrangement, bool window_controls_on_left, int sidebar_inset)
{
    if (m_arrangement == arrangement && m_sidebar_inset == sidebar_inset && m_window_controls_on_left == window_controls_on_left)
        return;
    m_arrangement = arrangement;
    m_extension_buttons->set_pin_capacity(arrangement == ToolbarArrangement::Sidebar ? 0 : qBound(0, (window()->width() - 560) / 100, 6));
    m_sidebar_inset = sidebar_inset;
    m_window_controls_on_left = window_controls_on_left;
    if constexpr (!use_native_macos_window_controls())
        set_window_control_button_order(*m_window_controls, window_controls_on_left);

    // NB: Deleting the layout leaves the widgets it held in place, ready for the next one.
    delete m_toolbar->layout();
    if (arrangement == ToolbarArrangement::Row) {
        lay_out_as_row();
        m_sidebar_footer->hide();
        set_window_controls_visible(m_window_controls_visible);
    } else {
        lay_out_in_sidebar();
        m_toolbar->setMinimumHeight(0);
        m_toolbar->setMaximumHeight(QWIDGETSIZE_MAX);
        m_sidebar_footer->show();
    }

    if (m_location_edit) {
        m_location_edit->set_shows_host_only(arrangement == ToolbarArrangement::Sidebar);
        m_location_edit->set_suggestions_host(m_suggestions_area);
    }
    update_field_panel();
    apply_contents_opacity();

    setProperty("inSidebar", arrangement == ToolbarArrangement::Sidebar);
    style()->unpolish(this);
    style()->polish(this);
    updateGeometry();
    update();
}

int WindowToolbar::height_in_row() const
{
    return toolbar_height(m_window_controls_visible) + TOOLBAR_BOTTOM_LINE_HEIGHT;
}

// NB: This is known before the toolbar is laid out in the sidebar, so the sidebar can make room for it as it opens.
int WindowToolbar::height_in_sidebar() const
{
    // NB: With the field at the bottom, the toolbar holds nothing below the sidebar's top row.
    if (field_is_at_bottom())
        return 0;
    auto field_margins = m_location_edit_layout->contentsMargins();
    auto field_height = m_location_edit_container->sizeHint().height() - field_margins.top() - field_margins.bottom();
    return SIDEBAR_FIELD_TOP_MARGIN + field_height + SIDEBAR_FIELD_BOTTOM_MARGIN;
}

void WindowToolbar::set_contents_opacity(qreal opacity)
{
    if (m_contents_opacity == opacity)
        return;
    m_contents_opacity = opacity;
    apply_contents_opacity();
}

void WindowToolbar::apply_contents_opacity()
{
    // NB: The effect draws the widget off screen, so it is only there while the contents fade.
    auto fade = [](QWidget& widget, qreal opacity) {
        auto* effect = qobject_cast<QGraphicsOpacityEffect*>(widget.graphicsEffect());
        if (opacity >= 1) {
            if (effect)
                widget.setGraphicsEffect(nullptr);
            return;
        }
        if (!effect) {
            effect = new QGraphicsOpacityEffect(&widget);
            widget.setGraphicsEffect(effect);
        }
        effect->setOpacity(opacity);
    };
    fade(*m_toolbar, m_contents_opacity);
    fade(*m_sidebar_footer, m_contents_opacity);
    // NB: In the sidebar, the navigation buttons are in its top row rather than in the toolbar.
    fade(*m_navigation_buttons, m_arrangement == ToolbarArrangement::Sidebar ? m_contents_opacity : 1);
    // NB: The field is in its panel rather than in the toolbar. The panel at rest looks like the toolbar under it, so only
    //     the field fades.
    fade(*m_location_edit_container, m_contents_opacity);
}

void WindowToolbar::set_field_clip(Optional<QRect> clip)
{
    if (m_field_clip == clip)
        return;
    m_field_clip = clip;
    update_field_panel();
}

int WindowToolbar::toolbar_height(bool)
{
    return browser_chrome_layout_policy().toolbar_height;
}

BrowserWindow& WindowToolbar::browser_window() const
{
    return as<BrowserWindow>(*window());
}

void WindowToolbar::bind(Tab* tab, KeepWindowPanels keep_window_panels)
{
    if (m_tab != tab) {
        // NB: An extension's popup belongs to the tab it opened for, so it closes as the other side is focused.
        if (m_extension_popup)
            m_extension_popup->close();
        m_extension_buttons->close_menu();
        m_extension_buttons->hide();
        if (m_extension_sidebar && keep_window_panels == KeepWindowPanels::No)
            m_extension_sidebar->hide();
    }
    if (m_tab)
        QObject::disconnect(m_tab, nullptr, this, nullptr);
    m_tab = tab;
    m_performance_strip->bind(tab);

    // A tab that hasn't loaded has no page yet, so it is shown once it has one.
    if (!tab || !tab->is_loaded()) {
        show_location_edit(nullptr);
        m_reload_button->show_loading_at_once(false);
        if (tab)
            QObject::connect(tab, &Tab::loaded, this, [this, tab] { show_tab(*tab); }, Qt::SingleShotConnection);
        return;
    }
    show_tab(*tab);
}

void WindowToolbar::show_tab(Tab& tab)
{
    auto& location_edit = tab.location_edit();
    if (m_location_edit_layout->indexOf(&location_edit) == -1)
        m_location_edit_layout->addWidget(&location_edit);
    show_location_edit(&location_edit);

    m_navigate_back_action.bind(tab.view().navigate_back_action());
    m_navigate_forward_action.bind(tab.view().navigate_forward_action());
    // NB: The History menu's Back and Forward actions own the shortcuts.
    m_navigate_back_action.action().setShortcuts({});
    m_navigate_forward_action.action().setShortcuts({});
    m_zoom_level_action.bind(tab.view().reset_zoom_action());
    m_reload_button->show_loading_at_once(tab.is_loading());

    QObject::connect(&tab, &Tab::loading_changed, this, [this] {
        m_reload_button->set_loading(m_tab->is_loading());
    });
}

void WindowToolbar::show_location_edit(LocationEdit* location_edit)
{
    if (m_location_edit && m_location_edit != location_edit) {
        m_location_edit->hide();
        m_location_edit->set_suggestions_host(nullptr);
        m_location_edit->removeEventFilter(this);
        QObject::disconnect(m_location_edit, &LocationEdit::editing_location_changed, this, nullptr);
    }
    m_location_edit = location_edit;
    if (location_edit) {
        location_edit->set_shows_host_only(m_arrangement == ToolbarArrangement::Sidebar);
        location_edit->set_suggestions_above(field_is_at_bottom());
        location_edit->set_suggestions_host(m_suggestions_area);
        QObject::connect(location_edit, &LocationEdit::editing_location_changed, this, &WindowToolbar::update_field_panel, Qt::UniqueConnection);
        location_edit->installEventFilter(this);
        location_edit->show();
    }
    update_field_panel();
}

// A tab that leaves the window takes its address field along.
void WindowToolbar::release_location_edit(Tab& tab)
{
    if (!tab.is_loaded())
        return;

    auto& location_edit = tab.location_edit();
    if (m_location_edit_layout->indexOf(&location_edit) == -1)
        return;
    if (m_location_edit == &location_edit) {
        QObject::disconnect(m_location_edit, &LocationEdit::editing_location_changed, this, nullptr);
        m_location_edit->removeEventFilter(this);
        m_location_edit = nullptr;
    }
    location_edit.set_suggestions_host(nullptr);
    m_location_edit_layout->removeWidget(&location_edit);
    location_edit.hide();
    location_edit.setParent(&tab);
}

QToolButton* WindowToolbar::create_navigation_history_toolbar_button(QWidget& parent, QAction& action, int direction)
{
    auto* button = create_toolbar_button(parent, action);
    button->on_open_in_new_tab = [this, direction](auto activate_tab) {
        if (m_tab)
            browser_window().open_history_entry_in_new_tab(*m_tab, direction, activate_tab);
    };
    auto* menu = new QMenu(button);
    auto populate_menu = [this, menu, direction] {
        m_history_menu_tab = m_tab;
        if (m_tab && m_tab->is_loaded())
            populate_session_history_traversal_menu(*menu, m_tab->view(), direction);
        else
            menu->clear();
    };
    QObject::connect(menu, &QMenu::aboutToShow, button, populate_menu);
    QObject::connect(menu, &QMenu::triggered, button, [this](QAction* action) {
        auto tab = m_history_menu_tab;
        if (!tab || !tab->is_loaded())
            return;
        auto step = action->data().toInt();
        if (auto modifiers = QApplication::keyboardModifiers(); modifiers.testFlag(Qt::ControlModifier))
            browser_window().duplicate_tab(*tab, activate_tab_for_modifiers(modifiers), step);
        else
            tab->view().traverse_the_history_to_step(step);
    });
    button->setMenu(menu);
    button->setPopupMode(QToolButton::DelayedPopup);
    QObject::connect(button, &QToolButton::clicked, button, [button, direction] {
        if (!button->click_opens_in_new_tab())
            button->play_icon_motion(direction < 0 ? ToolbarButton::IconMotion::NudgeLeft : ToolbarButton::IconMotion::NudgeRight);
    });
    button->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(button, &QToolButton::customContextMenuRequested, button, [button, menu, populate_menu](QPoint const&) {
        populate_menu();
        if (!menu->isEmpty())
            button->showMenu();
    });
    return button;
}

void WindowToolbar::set_window_controls_visible(bool visible)
{
    m_window_controls_visible = visible;
    // NB: The sidebar has no room for the window controls, and its toolbar is as tall as its two rows.
    if (m_arrangement == ToolbarArrangement::Sidebar)
        return;

    auto const has_native_window_controls = use_native_macos_window_controls() && visible;
    auto const has_custom_window_controls = !use_native_macos_window_controls() && visible;

    m_window_controls_separator->setVisible(has_custom_window_controls);
    m_window_controls->setVisible(has_native_window_controls || has_custom_window_controls);
    m_toolbar->setFixedHeight(toolbar_height(visible));
    m_toolbar->layout()->setContentsMargins(toolbar_left_margin(has_custom_window_controls && m_window_controls_on_left), 0, toolbar_right_margin(has_custom_window_controls && !m_window_controls_on_left), 0);
    m_toolbar->layout()->invalidate();
}

// How far the navigation buttons sit past the toolbar's leading margin beside the collapsed sidebar, where the Ladybird
// button and the sidebar's toggle come before them.
int WindowToolbar::lead_beside_collapsed_sidebar(QWidget const& ladybird_buttons, QSize sidebar_toggle_size) const
{
    auto toolbar_spacing = m_toolbar->layout()->spacing();
    auto lead = 0;
    if (m_window_controls_on_left && !m_window_controls->isHidden()) {
        lead += m_window_controls->width() + toolbar_spacing;
        if constexpr (!use_native_macos_window_controls())
            lead += m_window_controls_separator->width() + toolbar_spacing;
    }

    auto slot_width = m_sidebar_slot->layout()->sizeHint().width();
    auto slot_spacing = m_sidebar_slot->layout()->spacing();
    if (ladybird_buttons.parentWidget() != m_sidebar_slot)
        slot_width += ladybird_buttons.sizeHint().width() + slot_spacing;
    if (!sidebar_toggle_size.isEmpty() && ladybird_buttons.parentWidget() != m_sidebar_slot)
        slot_width += sidebar_toggle_size.width() + slot_spacing;
    return lead + slot_width + toolbar_spacing;
}

// While the sidebar opens or closes, the toolbar's contents keep clear of where the collapsed sidebar's buttons sit.
void WindowToolbar::set_leading_room(int room)
{
    if (m_arrangement == ToolbarArrangement::Sidebar)
        return;
    auto has_custom_window_controls = !use_native_macos_window_controls() && m_window_controls_visible;
    auto left_margin = toolbar_left_margin(has_custom_window_controls && m_window_controls_on_left) + room;
    auto margins = m_toolbar->layout()->contentsMargins();
    if (margins.left() == left_margin)
        return;
    margins.setLeft(left_margin);
    m_toolbar->layout()->setContentsMargins(margins);
    // NB: The toolbar moves along with the sidebar's edge at once, so its contents must too, or they lag a frame behind.
    m_toolbar->layout()->activate();
}

void WindowToolbar::update_window_control_icons()
{
    if (!m_minimize_window_button || !m_maximize_window_button || !m_close_window_button)
        return;

    auto is_maximized = window()->isMaximized();
    m_minimize_window_button->setIcon(create_chrome_icon(ChromeIcon::WindowMinimize, Theme::chrome_palette(*this)));
    m_maximize_window_button->setIcon(create_chrome_icon(is_maximized ? ChromeIcon::WindowRestore : ChromeIcon::WindowMaximize, Theme::chrome_palette(*this)));
    m_maximize_window_button->setToolTip(is_maximized ? "Restore" : "Maximize");
    m_close_window_button->setIcon(create_chrome_icon(ChromeIcon::WindowClose, Theme::chrome_palette(*this)));
}

void WindowToolbar::set_vertical_tabs_enabled(bool enabled)
{
    // The page's separator supplies the bottom border, leaving the toolbar open above the sidebar.
    setProperty("verticalTabs", enabled);
    style()->unpolish(this);
    style()->polish(this);
    update();

    m_toolbar->setProperty(WINDOW_DRAG_REGION_PROPERTY, true);
    m_toolbar->layout()->invalidate();
}

// NB: The bar below the toolbar draws the line under both.
void WindowToolbar::set_bookmarks_bar_below(bool below)
{
    if (property("bookmarksBarBelow").toBool() == below)
        return;
    setProperty("bookmarksBarBelow", below);
    style()->unpolish(this);
    style()->polish(this);
    update();
}

bool WindowToolbar::event(QEvent* event)
{
    // An inactive window's toolbar icons drop to the muted color.
    if (event->type() == QEvent::WindowActivate || event->type() == QEvent::WindowDeactivate)
        recreate_icons();

    if (event->type() == QEvent::PaletteChange) {
        update_chrome_style();
        recreate_icons();
    }

    // NB: The monitor's row and the field's row at the bottom lie outside the toolbar, and leave with it, as in full
    //     screen.
    if (event->type() == QEvent::Show || event->type() == QEvent::Hide) {
        update_performance_monitor_row();
        update_bottom_field_row();
    }

    return QWidget::event(event);
}

void WindowToolbar::tab_settings_changed()
{
    recreate_icons();
}

void WindowToolbar::config_variable_changed(WebView::ConfigVariableID variable)
{
    if (variable == WebView::ConfigVariableID::ShowFeedbackButton && m_feedback_button) {
        auto show_button = Application::settings().config_variable_as_bool(variable);
        if (!show_button && m_feedback_popover)
            m_feedback_popover->close();
        m_feedback_button->setVisible(show_button);
    }
    if (variable == WebView::ConfigVariableID::ShowTabPerformanceMonitor || variable == WebView::ConfigVariableID::NerdModeShowToolbarStrip)
        update_performance_monitor_row();
}

void WindowToolbar::nerd_mode_changed()
{
    update_performance_monitor_row();
}

// NB: The row shows the Nerd Mode strip while Nerd Mode and its strip setting are on, and otherwise the legacy debug
//     monitor's columns while that is on (NerdMode.md §3.3). Neither setting changes the other.
void WindowToolbar::update_performance_monitor_row()
{
    auto& settings = Application::settings();
    auto visibility = nerd_strip_visibility(settings.nerd_mode(), settings.config_variable_as_bool(WebView::ConfigVariableID::NerdModeShowToolbarStrip),
        settings.config_variable_as_bool(WebView::ConfigVariableID::ShowTabPerformanceMonitor), isVisible());
    // The strip spans the row, with the browser summary against its end, and is the row's full 26 px.
    if (auto* row_layout = qobject_cast<QHBoxLayout*>(m_performance_monitor_row->layout())) {
        row_layout->setStretch(0, visibility.uses_nerd_layout ? 1 : 0);
        row_layout->setStretch(1, visibility.uses_nerd_layout ? 0 : 1);
        auto vertical_margin = visibility.uses_nerd_layout ? 0 : PERFORMANCE_MONITOR_ROW_MARGIN;
        row_layout->setContentsMargins(TOOLBAR_HORIZONTAL_MARGIN, vertical_margin, TOOLBAR_HORIZONTAL_MARGIN, vertical_margin);
    }
    m_performance_monitor->set_uses_nerd_layout(visibility.uses_nerd_layout);
    m_performance_monitor_row->setVisible(visibility.row_is_visible);
    if (m_performance_strip)
        m_performance_strip->set_visibility(visibility);
}

QWidget& WindowToolbar::bottom_field_row()
{
    return *m_bottom_field_row;
}

void WindowToolbar::address_bar_position_changed()
{
    set_address_bar_position(Application::settings().address_bar_position());
}

// Only the field's slot moves. The field itself stays in its panel, which follows the slot, so the field keeps its
// embedded buttons, and the tab's own field stays the one that is shown.
void WindowToolbar::set_address_bar_position(WebView::AddressBarPosition position)
{
    if (m_address_bar_position == position)
        return;

    auto parked = park_field_editing();
    m_address_bar_position = position;

    // NB: Deleting the layout leaves the widgets it held in place, ready for the next one.
    delete m_toolbar->layout();
    if (m_arrangement == ToolbarArrangement::Row) {
        lay_out_as_row();
        set_window_controls_visible(m_window_controls_visible);
    } else {
        lay_out_in_sidebar();
    }
    if (m_location_edit)
        m_location_edit->set_suggestions_above(field_is_at_bottom());
    update_bottom_field_row();
    update_field_panel();
    apply_contents_opacity();
    updateGeometry();
    update();

    emit field_position_changed();
    if (parked)
        resume_field_editing();
}

// NB: The row's own margins keep the field where the toolbar would: across the page column, as tall as the toolbar, or
//     inset in the open sidebar as the field is below the sidebar's top row.
void WindowToolbar::place_field_slot_in_bottom_row()
{
    auto& slot = field_slot();
    auto* row_layout = static_cast<QBoxLayout*>(m_bottom_field_row->layout());
    if (row_layout->indexOf(&slot) == -1)
        row_layout->addWidget(&slot, 1, Qt::AlignVCenter);
    set_bottom_field_row_in_sidebar(m_bottom_field_row->is_in_sidebar());
}

void WindowToolbar::set_bottom_field_row_in_sidebar(bool in_sidebar)
{
    if (!m_bottom_field_row)
        return;
    m_bottom_field_row->set_in_sidebar(in_sidebar);
    auto ring_room = TOOLBAR_LOCATION_FOCUS_RING_ROOM;
    if (in_sidebar) {
        m_bottom_field_row->setMinimumHeight(0);
        m_bottom_field_row->setMaximumHeight(QWIDGETSIZE_MAX);
        // NB: The field keeps as clear of the footer below it as it does of the top row above it at the top.
        m_bottom_field_row->layout()->setContentsMargins(m_sidebar_inset - ring_room, SIDEBAR_FIELD_BOTTOM_MARGIN - ring_room, m_sidebar_inset - ring_room, SIDEBAR_FIELD_TOP_MARGIN - ring_room);
    } else {
        m_bottom_field_row->setFixedHeight(TOOLBAR_BOTTOM_LINE_HEIGHT + toolbar_height(false));
        m_bottom_field_row->layout()->setContentsMargins(TOOLBAR_HORIZONTAL_MARGIN - ring_room, TOOLBAR_BOTTOM_LINE_HEIGHT, TOOLBAR_HORIZONTAL_MARGIN - ring_room, 0);
    }
    if (m_field_panel)
        update_field_panel();
}

void WindowToolbar::update_bottom_field_row()
{
    if (!m_bottom_field_row)
        return;
    m_bottom_field_row->setVisible(field_is_at_bottom() && isVisible());
}

bool WindowToolbar::park_field_editing()
{
    if (!m_location_edit || !m_location_edit->is_editing_location() || !m_location_edit->hasFocus() || m_location_edit->has_parked_editing_session())
        return false;
    m_location_edit->park_editing_session();
    return m_location_edit->has_parked_editing_session();
}

void WindowToolbar::resume_field_editing()
{
    QPointer<LocationEdit> location_edit = m_location_edit;
    if (!location_edit || !location_edit->has_parked_editing_session())
        return;

    auto resume = [location_edit] {
        if (!location_edit || !location_edit->has_parked_editing_session() || !location_edit->isVisible())
            return;
        // NB: A field that kept the focus all along hears of no focus change, so it picks its session up itself.
        if (location_edit->hasFocus()) {
            location_edit->resume_parked_editing_session();
            return;
        }
#if defined(AK_OS_MACOS)
        make_appkit_window_first_responder(*location_edit);
#endif
        location_edit->setFocus(Qt::OtherFocusReason);
    };
    // NB: A slot that moved under an already visible parent is only shown again on the next turn of the event loop,
    //     and the field's panel with it.
    if (location_edit->isVisible())
        resume();
    else
        QTimer::singleShot(0, location_edit.data(), resume);
}

void WindowToolbar::update_chrome_style()
{
    if (m_is_updating_chrome_style)
        return;
    m_is_updating_chrome_style = true;
    auto style_sheet = ChromeStyle::toolbar_container_style_sheet(Theme::chrome_palette(*this));
    setStyleSheet(style_sheet);
    // NB: The sidebar's footer and top row lie outside the toolbar while the sidebar holds it, so what it shows there
    //     takes the style sheet itself.
    m_sidebar_footer->setStyleSheet(style_sheet);
    m_navigation_buttons->setStyleSheet(style_sheet);
    auto const& colors = Theme::chrome(Theme::chrome_palette(*this));
    auto row_palette = m_performance_monitor_row->palette();
    row_palette.setColor(QPalette::Window, colors.toolbar);
    row_palette.setColor(QPalette::WindowText, colors.text);
    m_performance_monitor_row->setPalette(row_palette);
    if (m_bottom_field_row)
        m_bottom_field_row->update();
    if (m_field_panel) {
        m_field_panel->setStyleSheet(style_sheet);
        m_field_panel->round_corners();
        m_field_panel->update();
    }
    if (m_downloads_popover)
        m_downloads_popover->update_chrome_style(palette());
    if (m_feedback_popover)
        m_feedback_popover->update_chrome_style(palette());
    m_is_updating_chrome_style = false;
}

void WindowToolbar::recreate_icons()
{
    auto activity = ChromeStyle::window_activity(*this);
    m_navigate_back_action.action().setIcon(create_chrome_icon(ChromeIcon::Back, Theme::chrome_palette(*this), activity, TOOLBAR_ICON_SIZE));
    m_navigate_forward_action.action().setIcon(create_chrome_icon(ChromeIcon::Forward, Theme::chrome_palette(*this), activity, TOOLBAR_ICON_SIZE));
    m_reload_action->setIcon(create_chrome_icon(ChromeIcon::Reload, Theme::chrome_palette(*this), activity, TOOLBAR_ICON_SIZE));
    m_stop_action->setIcon(create_chrome_icon(ChromeIcon::Stop, Theme::chrome_palette(*this), activity, TOOLBAR_ICON_SIZE));
    m_extension_buttons->update_icons();
    update_extension_sidebar_icon();
    m_downloads_button->setIcon(create_chrome_icon(ChromeIcon::Download, Theme::chrome_palette(*this), activity, TOOLBAR_ICON_SIZE));
    if (m_feedback_button)
        m_feedback_button->setIcon(create_chrome_icon(ChromeIcon::Feedback, Theme::chrome_palette(*this), activity, TOOLBAR_ICON_SIZE));
    update_window_control_icons();
}

// The identity whose downloads the window's button and popover show. A window whose current tab's identity is not yet
// known, as a restored tab that has not loaded, shows the default identity's, which have no identity ID.
static String downloads_identity_of(BrowserWindow const& window)
{
    auto scope = NerdTelemetry::scope_of(window);
    return scope.has_value() ? scope->identity_id : String {};
}

void WindowToolbar::update_downloads_button()
{
    auto downloads = RemoteDownloads::the().downloads_of_identity(m_is_private, downloads_identity_of(browser_window()));
    auto button_state = downloads_button_state(downloads);

    if (!button_state.has_downloads && m_downloads_popover)
        m_downloads_popover->close();

    // The arrow drops into place as the button appears, and bobs once as a download finishes.
    auto was_visible = m_downloads_button->isVisible();
    m_downloads_button->setVisible(button_state.has_downloads);
    if (!was_visible && button_state.has_downloads)
        m_downloads_button->play_icon_motion(ToolbarButton::IconMotion::DropIn);
    else if (button_state.completed_download_count > m_completed_download_count)
        m_downloads_button->play_icon_motion(ToolbarButton::IconMotion::Bob);
    m_completed_download_count = button_state.completed_download_count;
    m_downloads_button->set_progress(button_state.active_download_count > 0, button_state.active_download_progress);
    browser_window().set_failed_download_count(button_state.failed_download_count);
    m_downloads_button->set_needs_attention(browser_window().has_unseen_failed_downloads());

    auto tooltip = qstring_from_ak_string(button_state.tooltip);
    if (m_downloads_button->toolTip() != tooltip) {
        m_downloads_button->setToolTip(tooltip);
        m_downloads_button->setAccessibleName(tooltip);
    }
}

// The scope whose downloads the popover describes in full while Nerd Mode is on, or nothing while it is off.
static Optional<NerdScope> downloads_nerd_scope(BrowserWindow const& window)
{
    if (!NerdTelemetry::the().is_enabled())
        return {};
    return NerdTelemetry::scope_of(window);
}

// The downloads of the window's own identity, which the popover lists and its "Clear finished" clears. A named
// identity's downloads are never another's (NerdMode.md rule 5). A private window's identity is the private one, whose
// downloads have no identity ID, as the default one's have none.
static Vector<WebView::FileDownloader::Download> downloads_of_window_identity(BrowserWindow const& window, WebView::IsPrivate is_private)
{
    return RemoteDownloads::the().downloads_of_identity(is_private, downloads_identity_of(window));
}

void WindowToolbar::update_downloads_popover()
{
    if (!m_downloads_popover || !m_downloads_popover->isVisible())
        return;

    if (m_downloads_popover->set_downloads(downloads_of_window_identity(browser_window(), m_is_private), downloads_nerd_scope(browser_window())))
        position_downloads_popover();
}

void WindowToolbar::update_feedback_button()
{
    if (!m_feedback_button)
        return;

    auto crash_report_count = WebView::CrashReportOutbox::the().waiting_report_count();
    m_feedback_button->set_crash_reports_waiting(crash_report_count > 0);

    if (m_feedback_popover && m_feedback_popover->isVisible()) {
        m_feedback_popover->set_crash_report_count(crash_report_count);
        fit_feedback_popover();
    }
}

void WindowToolbar::fit_feedback_popover()
{
    m_feedback_popover->card().layout()->activate();
    m_feedback_popover->adjustSize();
    move_popover_to_button(*m_feedback_popover, *m_feedback_button);
}

static WebContentView& create_extension_view(QWidget& parent, BrowserWindow& window, Tab& tab, URL::URL const& url)
{
    auto* view = new WebContentView(&parent, {}, {
                                                     .is_private = WebView::IsPrivate::No,
                                                     .maximum_frames_per_second = window.refresh_rate(),
                                                     .display_id = window.display_id(),
                                                     .screen_shows_high_dynamic_range = window.screen_shows_high_dynamic_range(),
                                                     .owner_view_id = tab.view().view_id(),
                                                     .is_tab = false,
                                                 });
    view->load(url);
    return *view;
}

void WindowToolbar::close_extension_popup(Tab& tab)
{
    if (m_tab == &tab && m_extension_popup)
        m_extension_popup->close();
}

void WindowToolbar::show_extension_popup(Tab& tab, String const& id, URL::URL const& url)
{
    if (m_tab != &tab || m_is_private == WebView::IsPrivate::Yes || !m_extension_buttons->isVisible())
        return;
    if (m_extension_popup)
        m_extension_popup->close();
    auto& anchor = m_extension_buttons->anchor_for(id);
    auto* screen = QGuiApplication::screenAt(anchor.mapToGlobal(anchor.rect().center()));
    auto* popup = new ExtensionPopup(this, (screen ? screen : anchor.screen())->availableGeometry().size());
    m_extension_popup = popup;
    m_popup_extension_id = id;
    popup->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(&popup->card());
    layout->setContentsMargins(2, 2, 2, 2);
    auto& view = create_extension_view(popup->card(), browser_window(), tab, url);
    view.setAccessibleName(tr("Extension popup"));
    layout->addWidget(&view);
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), popup);
    QObject::connect(escape, &QShortcut::activated, popup, &QWidget::close);
    popup->on_visibility_change = [popup](bool visible) {
        if (!visible)
            popup->deleteLater();
    };

    // Like Firefox, size the popup to its document, and keep following it as the document grows or shrinks. The
    // popup opens once it knows its size, or after a moment for a document that is slow to lay out. It opens only
    // once: a size that arrives after Escape mustn't bring it back. It anchors to the extension's button as the
    // toolbar has it then, or to the Extensions button once that extension is no longer pinned.
    auto reveal = [this, popup, id, view = &view] {
        if (popup->has_been_revealed())
            return;
        popup->mark_revealed();
        if (!m_extension_buttons->isVisible()) {
            popup->close();
            return;
        }
        move_popover_to_button(*popup, m_extension_buttons->anchor_for(id));
        popup->show();
        view->setFocus();
    };
    view.on_preferred_size_change = [this, popup, id, reveal](Gfx::IntSize size) {
        popup->set_content_size({ size.width(), size.height() });
        if (popup->isVisible())
            move_popover_to_button(*popup, m_extension_buttons->anchor_for(id));
        reveal();
    };
    HubConnection::the().async_view_set_sizes_to_content(view.view_id(), true);
    QTimer::singleShot(250, popup, reveal);
}

void WindowToolbar::update_extension_sidebar_icon()
{
    if (!m_extension_sidebar)
        return;
    auto const& chrome = Theme::chrome(Theme::chrome_palette(*m_extension_sidebar));
    if (auto* splitter = qobject_cast<QSplitter*>(m_extension_sidebar->parentWidget())) {
        if (auto* handle = splitter->handle(splitter->indexOf(m_extension_sidebar))) {
            auto palette = handle->palette();
            palette.setColor(QPalette::Window, chrome.divider);
            handle->setPalette(palette);
            handle->setAutoFillBackground(true);
        }
    }
    // NB: The pane paints its own background, or the heading smears while the splitter settles its width.
    auto pane_palette = m_extension_sidebar->palette();
    pane_palette.setColor(QPalette::Window, chrome.toolbar);
    m_extension_sidebar->setPalette(pane_palette);
    m_extension_sidebar->setAutoFillBackground(true);
    if (auto* close = m_extension_sidebar->findChild<QToolButton*>("ExtensionSidebarClose")) {
        close->setIcon(create_chrome_icon(ChromeIcon::Close, Theme::chrome_palette(*close)));
        // Like the toolbar's buttons, fill only on hover and press rather than with the platform's bevel.
        close->setStyleSheet(qformatted(R"(
QToolButton#ExtensionSidebarClose {{ border: none; border-radius: 6px; background: transparent; }}
QToolButton#ExtensionSidebarClose:hover {{ background: {0}; }}
QToolButton#ExtensionSidebarClose:pressed {{ background: {0}; }}
)",
            ChromeStyle::style_sheet_color(chrome.hover)));
    }
    auto* label = m_extension_sidebar->findChild<QLabel*>("ExtensionSidebarIcon");
    auto icon = label->property("packageIcon").value<QIcon>();
    if (icon.isNull())
        icon = create_chrome_icon(ChromeIcon::Extensions, Theme::chrome_palette(*label), ChromeStyle::window_activity(*label), 16);
    label->setPixmap(icon.pixmap({ 16, 16 }, label->devicePixelRatioF()));
}

void WindowToolbar::set_extension_state(Tab& tab, bool available, Vector<Hub::ExtensionItem> items, u32 width)
{
    if (m_tab != &tab)
        return;
    available &= m_is_private == WebView::IsPrivate::No;
    m_extension_buttons->setVisible(available);
    m_extension_buttons->set_pin_capacity(m_arrangement == ToolbarArrangement::Sidebar ? 0 : qBound(0, (window()->width() - 560) / 100, 6));

    Hub::ExtensionItem const* sidebar = nullptr;
    bool popup_enabled = false;
    for (auto const& item : items) {
        if (available && item.sidebar_url.has_value())
            sidebar = &item;
        if (available && item.enabled && item.id == m_popup_extension_id)
            popup_enabled = true;
    }
    if (!popup_enabled && m_extension_popup)
        m_extension_popup->close();

    if (!sidebar || m_sidebar_url != sidebar->sidebar_url || (m_sidebar_owner.has_value() && !RemoteView::find(*m_sidebar_owner))) {
        delete m_extension_sidebar.data();
        m_sidebar_url.clear();
        m_sidebar_owner.clear();
    }
    if (sidebar) {
        auto& splitter = browser_window().tab_widget().page_splitter();
        if (!m_extension_sidebar) {
            auto* pane = new QWidget(&splitter);
            m_extension_sidebar = pane;
            m_sidebar_url = sidebar->sidebar_url;
            m_sidebar_owner = tab.view().view_id();
            pane->setMinimumWidth(200);
            pane->setMaximumWidth(640);
            auto* layout = new QVBoxLayout(pane);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(0);
            auto* heading = new QHBoxLayout;
            heading->setContentsMargins(10, 4, 4, 4);
            heading->setSpacing(8);
            auto* icon = new QLabel(pane);
            icon->setObjectName("ExtensionSidebarIcon");
            heading->addWidget(icon);
            auto* title = new QLabel(pane);
            title->setObjectName("ExtensionSidebarTitle");
            title->setTextFormat(Qt::PlainText);
            title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            heading->addWidget(title, 1);
            // NB: A plain tool button gets the platform's filled bevel; the toolbar's buttons only fill on hover.
            auto* close = new ToolbarButton(pane);
            close->setObjectName("ExtensionSidebarClose");
            close->setAccessibleName(tr("Close sidebar"));
            close->setToolTip(tr("Close sidebar"));
            close->setAutoRaise(true);
            close->setFocusPolicy(Qt::TabFocus);
            close->setIconSize({ 14, 14 });
            close->set_size({ 24, 24 });
            close->setIcon(create_chrome_icon(ChromeIcon::Close, Theme::chrome_palette(*pane)));
            QObject::connect(close, &QToolButton::clicked, pane, [this, id = sidebar->id] {
                if (m_tab)
                    HubConnection::the().async_view_toggle_extension_sidebar(m_tab->view().view_id(), id);
            });
            heading->addWidget(close);
            layout->addLayout(heading);
            layout->addWidget(&create_extension_view(*pane, browser_window(), tab, *sidebar->sidebar_url), 1);
            splitter.addWidget(pane);
            splitter.setStretchFactor(1, 0);
            // NB: The platform's splitter handle draws a grip dot halfway down; the chrome's divider line is enough.
            splitter.setHandleWidth(1);
            QObject::connect(&splitter, &QSplitter::splitterMoved, pane, [this, pane] {
                if (m_tab)
                    HubConnection::the().async_view_set_extension_sidebar_width(m_tab->view().view_id(), pane->width());
            });
        }
        auto* icon = m_extension_sidebar->findChild<QLabel*>("ExtensionSidebarIcon");
        icon->setProperty("packageIcon", ExtensionButtons::package_icon(sidebar->sidebar_icon));
        update_extension_sidebar_icon();
        m_extension_sidebar->findChild<QLabel*>("ExtensionSidebarTitle")->setText(qstring_from_ak_string(sidebar->sidebar_title));
        m_extension_sidebar->setAccessibleName(qstring_from_ak_string(sidebar->sidebar_title));
        m_extension_sidebar->show();
        auto desired_width = static_cast<int>(width);
        if (m_extension_sidebar->width() != desired_width)
            splitter.setSizes({ qMax(1, splitter.width() - desired_width - splitter.handleWidth()), desired_width });
    }
    m_extension_buttons->set_items(AK::move(items));
}

void WindowToolbar::show_feedback_popover()
{
    if (!m_feedback_popover) {
        m_feedback_popover = new FeedbackPopover(this);
        m_feedback_popover->on_visibility_change = [this](bool visible) {
            m_feedback_button->setChecked(visible);
        };
        m_feedback_popover->on_report_site = [this] {
            if (m_tab)
                m_tab->view().report_website_issue();
        };
        m_feedback_popover->on_report_bug = [this] {
            browser_window().new_tab_from_url(Application::the().new_bug_report_url(), Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
        };
        m_feedback_popover->on_review_crash_reports = [this] {
            browser_window().new_tab_from_url(URL::URL::about("crashes"sv), Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
        };
    }

    QString reportable_host;
    if (m_tab && m_tab->view().can_report_website_issue()) {
        if (m_tab->url().host().has_value())
            reportable_host = qstring_from_ak_string(m_tab->url().serialized_host());
    }
    auto crash_report_count = WebView::CrashReportOutbox::the().waiting_report_count();
    m_feedback_button->set_crash_reports_waiting(crash_report_count > 0);

    m_feedback_popover->update_chrome_style(palette());
    m_feedback_popover->set_reportable_host(reportable_host);
    m_feedback_popover->set_crash_report_count(crash_report_count);
    fit_feedback_popover();
    m_feedback_popover->show();
    move_popover_to_button(*m_feedback_popover, *m_feedback_button);
    m_feedback_popover->raise();
}

// The downloads hang from the downloads button. Without any, the downloads page opens instead.
void WindowToolbar::show_downloads_popover()
{
    auto downloads = downloads_of_window_identity(browser_window(), m_is_private);
    if (!downloads_button_state(downloads).has_downloads) {
        m_open_downloads_page_action->trigger();
        return;
    }
    browser_window().acknowledge_failed_downloads();

    if (!m_downloads_popover) {
        m_downloads_popover = new DownloadsPopover(this);
        QObject::connect(&NerdTelemetry::the(), &NerdTelemetry::nerd_mode_toggled, m_downloads_popover, [this] { update_downloads_popover(); });
        m_downloads_popover->on_visibility_change = [this](bool visible) {
            m_downloads_button->setChecked(visible);
        };
        m_downloads_popover->on_cancel_download = [this](u64 id) {
            auto& file_downloader = RemoteDownloads::the();
            if (auto download = file_downloader.download(id); download.has_value() && WebView::FileDownloader::status_is_active(download->status))
                file_downloader.cancel_download(id);
            update_downloads_popover();
        };
        m_downloads_popover->on_pause_download = [this](u64 id) {
            RemoteDownloads::the().pause_download(id);
            update_downloads_popover();
        };
        m_downloads_popover->on_resume_download = [this](u64 id) {
            RemoteDownloads::the().resume_download(id);
            update_downloads_popover();
        };
        m_downloads_popover->on_show_in_folder = [](u64 id) {
            if (auto download = RemoteDownloads::the().download(id); download.has_value())
                RemoteDownloads::the().show_in_folder(id);
        };
        m_downloads_popover->on_clear_finished = [this] {
            RemoteDownloads::the().prune_inactive_downloads_of_identity(m_is_private, downloads_identity_of(browser_window()));
            update_downloads_popover();
        };
        m_downloads_popover->on_open_all_downloads = [this] {
            if (m_downloads_popover)
                m_downloads_popover->close();
            m_open_downloads_page_action->trigger();
        };
    }

    m_downloads_popover->update_chrome_style(palette());
    (void)m_downloads_popover->set_downloads(downloads, downloads_nerd_scope(browser_window()));
    position_downloads_popover();
    m_downloads_popover->show();
    position_downloads_popover();
    m_downloads_popover->raise();
}

void WindowToolbar::position_downloads_popover()
{
    if (!m_downloads_popover)
        return;

    m_downloads_popover->adjustSize();
    auto& card = m_downloads_popover->card();
    auto size = card.sizeHint();
    size.setWidth(DOWNLOADS_POPOVER_WIDTH);
    if (size.height() > DOWNLOADS_POPOVER_MAX_HEIGHT)
        size.setHeight(DOWNLOADS_POPOVER_MAX_HEIGHT);
    card.setFixedSize(size);
    m_downloads_popover->adjustSize();

    move_popover_to_button(*m_downloads_popover, *m_downloads_button);
}

// A button on the toolbar row hangs its popover below it. In the sidebar's footer, at the bottom of the window, the
// popover stands on the button instead, reaching over the page.
void WindowToolbar::move_popover_to_button(Popover& popover, QWidget& button)
{
    if (m_arrangement == ToolbarArrangement::Sidebar)
        move_popover_above(popover, button, PopoverAlignment::Leading);
    else
        move_popover_below(popover, button, PopoverAlignment::Trailing);
}

void WindowToolbar::download_added(WebView::FileDownloader::Download const& download)
{
    // NB: A window lists the downloads of its own browsing session only.
    if (download.is_private != m_is_private)
        return;
    update_downloads_button();
    // NB: The popover lists the downloads of the window's identity only, so another identity's download, as from a
    //     tab of it in this window, does not open it, nor the downloads page in its place.
    if (browser_window().isActiveWindow() && download.identity_id == downloads_identity_of(browser_window())) {
        show_downloads_popover();
        return;
    }
    update_downloads_popover();
}

void WindowToolbar::download_updated(WebView::FileDownloader::Download const& download)
{
    if (download.is_private != m_is_private)
        return;
    update_downloads_button();
    update_downloads_popover();
}

void WindowToolbar::download_removed(u64, WebView::IsPrivate is_private)
{
    if (is_private != m_is_private)
        return;
    update_downloads_button();
    update_downloads_popover();
}

}
