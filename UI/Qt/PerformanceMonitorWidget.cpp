/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibWebView/TabPerformanceStats.h>
#include <QAbstractButton>
#include <QAction>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <UI/Qt/BrandColors.h>
#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/PerformanceMonitorWidget.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Theme.h>

namespace Ladybird {

static constexpr Array<char const*, 6> s_labels { "CPU ", "MEM ", "PEAK ", "↓ ", "↑ ", "FPS " };
static constexpr Array<char const*, 6> s_shared_labels { "CPU* ", "MEM* ", "PEAK* ", "↓ ", "↑ ", "FPS " };
static constexpr Array<char const*, 6> s_value_templates { "9999%", "999.9 MB", "999.9 MB", "999.9 MB/s", "999.9 MB/s", "999" };
static constexpr int metric_spacing = 12;
static constexpr int text_start = 48;
static constexpr int trailing_padding = 4;
static constexpr int legacy_height = 24;

// The Nerd Mode strip (NerdMode.md §5.2) is 26 px tall. Each segment's slot has room for its hover fill around the text,
// and a hairline separates two of the tab's segments.
static constexpr int nerd_height = 26;
static constexpr int segment_padding = 5;
static constexpr int segment_height = 20;
static constexpr int segment_radius = 5;
static constexpr int separator_width = 9;
static constexpr int zone_gap = 24;

static NerdStripSegmentSet s_enabled_segments = NerdStripSegmentSet::all();
static Vector<PerformanceMonitorWidget*> s_strips;

// One segment of the strip. Segments whose click does something are buttons that take the focus by the keyboard; the
// others are readouts that only show their tooltip.
class NerdStripSegmentButton final : public QAbstractButton {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit NerdStripSegmentButton(QWidget* parent)
        : QAbstractButton(parent)
    {
        setAttribute(Qt::WA_Hover);
        setFocusPolicy(Qt::NoFocus);
        hide();
    }

    NerdStripSegment const& segment() const { return m_segment; }

    void set_segment(NerdStripSegment segment, bool describes_another_tab)
    {
        auto acts = segment.action != NerdStripAction::None && segment.action_is_available;
        setFocusPolicy(acts ? Qt::TabFocus : Qt::NoFocus);
        setCursor(acts ? Qt::PointingHandCursor : Qt::ArrowCursor);
        auto tooltip = qstring_from_ak_string(segment.tooltip);
        if (toolTip() != tooltip)
            setToolTip(tooltip);
        m_segment = AK::move(segment);
        // NB: A screen reader reads a focused control's name again whenever it changes, and the figures change every
        //     sample. So the name is what the segment showed when it took the focus, and is inspected again on focus.
        if (!hasFocus() || describes_another_tab)
            update_accessible_text();
        update();
    }

    bool acts() const { return m_segment.action != NerdStripAction::None && m_segment.action_is_available; }

protected:
    virtual void focusInEvent(QFocusEvent* event) override
    {
        update_accessible_text();
        QAbstractButton::focusInEvent(event);
    }

    virtual bool event(QEvent* event) override
    {
        if (event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverLeave)
            update();
        return QAbstractButton::event(event);
    }

    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        auto const& chrome = Theme::chrome(Theme::chrome_palette(*this));
        auto const& background = chrome.toolbar;
        QRectF frame { 0, (height() - segment_height) / 2.0, static_cast<qreal>(width()), static_cast<qreal>(segment_height) };
        if (acts() && (underMouse() || isDown())) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(isDown() ? ChromeStyle::mix(chrome.hover, chrome.text, 0.08) : chrome.hover);
            painter.drawRoundedRect(frame, segment_radius, segment_radius);
        }

        painter.setFont(font());
        auto metrics = fontMetrics();
        struct Piece {
            QString text;
            QColor color;
        };
        Vector<Piece> pieces;
        auto muted = nerd_strip_ink_color(NerdStripInk::Muted, chrome.text, background);
        if (!m_segment.label.is_empty())
            pieces.append({ qstring_from_ak_string(MUST(String::formatted("{} ", m_segment.label))), muted });
        if (m_segment.runs.is_empty()) {
            pieces.append({ QStringLiteral("—"), muted });
        } else {
            for (auto const& run : m_segment.runs)
                pieces.append({ qstring_from_ak_string(run.text), nerd_strip_ink_color(run.ink, chrome.text, background) });
        }
        int text_width = 0;
        for (auto const& piece : pieces)
            text_width += metrics.horizontalAdvance(piece.text);

        // NB: The slot is reserved for the widest value, so a value only outgrows it in extreme cases, and then it is
        //     narrowed to fit rather than pushing its neighbors.
        auto available = width() - (2 * segment_padding);
        painter.save();
        painter.translate(segment_padding, 0);
        if (text_width > available && text_width > 0)
            painter.scale(static_cast<double>(available) / text_width, 1);
        int x = 0;
        for (auto const& piece : pieces) {
            auto piece_width = metrics.horizontalAdvance(piece.text);
            painter.setPen(piece.color);
            painter.drawText(QRect(x, 0, piece_width, height()), Qt::AlignVCenter | Qt::AlignLeft, piece.text);
            x += piece_width;
        }
        painter.restore();

        if (hasFocus())
            ChromeStyle::paint_focus_ring(painter, frame, segment_radius);
    }

private:
    void update_accessible_text()
    {
        auto name = qstring_from_ak_string(m_segment.accessible_name);
        if (accessibleName() != name)
            setAccessibleName(name);
        QString description;
        if (acts()) {
            switch (m_segment.action) {
            case NerdStripAction::None:
                break;
            case NerdStripAction::OpenTaskManager:
                description = QStringLiteral("Opens the Task Manager");
                break;
            case NerdStripAction::ToggleCompositorLayers:
                description = QStringLiteral("Shows or hides the compositor layers");
                break;
            case NerdStripAction::OpenInspector:
                description = QStringLiteral("Opens the Inspector");
                break;
            case NerdStripAction::OpenSiteTechnicalDetails:
                description = QStringLiteral("Shows the site's technical details");
                break;
            }
        }
        if (accessibleDescription() != description)
            setAccessibleDescription(description);
    }

    NerdStripSegment m_segment;
};

PerformanceMonitorWidget::PerformanceMonitorWidget(QWidget* parent)
    : QWidget(parent)
{
    auto text_font = font();
    text_font.setPointSizeF(10);
    text_font.setFeature("tnum", 1);
    setFont(text_font);
    setFixedSize(sizeHint());

    for (auto id : nerd_strip_segment_ids()) {
        auto* button = new NerdStripSegmentButton(this);
        button->setFont(text_font);
        QObject::connect(button, &QAbstractButton::clicked, this, [this, button, id] {
            if (button->acts() && on_segment_activated)
                on_segment_activated(id);
        });
        m_buttons[to_underlying(id)] = button;
    }
    s_strips.append(this);
}

PerformanceMonitorWidget::~PerformanceMonitorWidget()
{
    s_strips.remove_first_matching([this](auto* strip) { return strip == this; });
}

// NB: A label column fits its widest form, so marking shared values does not move anything.
int PerformanceMonitorWidget::label_width(size_t index) const
{
    return max(fontMetrics().horizontalAdvance(s_labels[index]), fontMetrics().horizontalAdvance(s_shared_labels[index]));
}

QSize PerformanceMonitorWidget::sizeHint() const
{
    if (m_uses_nerd_layout) {
        auto width = text_start + trailing_padding;
        for (auto id : nerd_strip_segment_ids())
            width += nerd_strip_segment_reserved_width(id, fontMetrics()) + (2 * segment_padding) + separator_width;
        return { width + zone_gap, nerd_height };
    }
    auto width = text_start + trailing_padding + metric_spacing * (s_labels.size() - 1);
    for (size_t i = 0; i < s_labels.size(); ++i)
        width += label_width(i) + fontMetrics().horizontalAdvance(s_value_templates[i]);
    return { static_cast<int>(width), legacy_height };
}

QSize PerformanceMonitorWidget::minimumSizeHint() const
{
    // NB: The strip hides segments to fit a narrow window, and never holds the window open.
    if (m_uses_nerd_layout)
        return { 0, nerd_height };
    return sizeHint();
}

void PerformanceMonitorWidget::set_uses_nerd_layout(bool uses_nerd_layout)
{
    if (m_uses_nerd_layout == uses_nerd_layout)
        return;
    m_uses_nerd_layout = uses_nerd_layout;
    if (uses_nerd_layout) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMinimumSize(0, nerd_height);
        setMaximumSize(QWIDGETSIZE_MAX, nerd_height);
        setAccessibleName("Telemetry");
        setToolTip({});
        update_nerd_segments();
    } else {
        for (auto* button : m_buttons)
            button->hide();
        m_nerd_segments.clear();
        m_placements.clear();
        // NB: Nothing of the tab that was shown in Nerd Mode stays behind.
        m_nerd_input = {};
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setFixedSize(sizeHint());
    }
    updateGeometry();
    update();
}

void PerformanceMonitorWidget::set_stats(WebView::TabPerformanceStats const& stats)
{
    m_stats = stats;
    if (m_uses_nerd_layout)
        return;
    if (m_stats.other_tabs_sharing_processes == 0)
        setToolTip({});
    else if (m_stats.other_tabs_sharing_processes == 1)
        setToolTip("* CPU and memory are for processes this tab shares with 1 other tab.");
    else
        setToolTip(QString("* CPU and memory are for processes this tab shares with %1 other tabs.").arg(m_stats.other_tabs_sharing_processes));
    update();
}

void PerformanceMonitorWidget::set_nerd_input(NerdStripInput input)
{
    m_nerd_input = AK::move(input);
    if (m_uses_nerd_layout)
        update_nerd_segments();
}

NerdStripSegmentSet PerformanceMonitorWidget::enabled_segments()
{
    return s_enabled_segments;
}

void PerformanceMonitorWidget::set_segment_enabled(NerdStripSegmentID id, bool enabled)
{
    if (s_enabled_segments.contains(id) == enabled)
        return;
    s_enabled_segments.set(id, enabled);
    // NB: A strip's callback may tear down another strip's window, so each is looked up again.
    auto strips = s_strips;
    for (auto* strip : strips) {
        if (!s_strips.contains_slow(strip))
            continue;
        if (strip->m_uses_nerd_layout)
            strip->update_nerd_segments();
        if (strip->on_enabled_segments_changed)
            strip->on_enabled_segments_changed();
    }
}

NerdStripSegmentButton& PerformanceMonitorWidget::button_for(NerdStripSegmentID id) const
{
    return *m_buttons[to_underlying(id)];
}

QAbstractButton* PerformanceMonitorWidget::segment_button(NerdStripSegmentID id) const
{
    auto& button = button_for(id);
    if (!m_uses_nerd_layout || button.isHidden())
        return nullptr;
    return &button;
}

Vector<NerdStripSegmentID> PerformanceMonitorWidget::shown_segments() const
{
    Vector<NerdStripSegmentID> ids;
    for (auto const& placement : m_placements)
        ids.append(placement.id);
    return ids;
}

void PerformanceMonitorWidget::update_nerd_segments()
{
    auto input = m_nerd_input;
    input.enabled = s_enabled_segments;
    m_nerd_segments = nerd_strip_segments(input);
    for (auto& segment : m_nerd_segments)
        button_for(segment.id).set_segment(segment, m_tab_changed);
    m_tab_changed = false;
    lay_out_nerd_segments();
    update();
}

void PerformanceMonitorWidget::lay_out_nerd_segments()
{
    Vector<NerdStripSlot> slot_widths;
    for (auto const& segment : m_nerd_segments)
        slot_widths.append({ .id = segment.id, .width = nerd_strip_segment_reserved_width(segment.id, fontMetrics()) + (2 * segment_padding) });
    m_placements = nerd_strip_layout(slot_widths, text_start, width() - trailing_padding, separator_width, zone_gap);

    auto is_placed = [&](NerdStripSegmentID id) {
        return any_of(m_placements, [&](auto const& placement) { return placement.id == id; });
    };

    for (auto const& placement : m_placements) {
        auto& button = button_for(placement.id);
        button.setGeometry(placement.x, 0, placement.width, height());
        button.show();
    }

    auto takes_focus = [&](size_t i) {
        return is_placed(static_cast<NerdStripSegmentID>(i)) && m_buttons[i]->acts();
    };

    // NB: The keyboard's focus stays on the strip when the segment holding it hides or stops acting, on the nearest
    //     segment before it that still shows and acts, or else the nearest after it. With none, it goes on to the next
    //     control of the window that takes the focus, as Tab would, never to the strip itself, which takes none.
    for (size_t index = 0; index < m_buttons.size(); ++index) {
        auto* button = m_buttons[index];
        if (button->isHidden())
            continue;
        auto placed = is_placed(static_cast<NerdStripSegmentID>(index));
        if (button->hasFocus() && !takes_focus(index)) {
            NerdStripSegmentButton* successor = nullptr;
            for (size_t i = index; i-- > 0 && !successor;) {
                if (takes_focus(i))
                    successor = m_buttons[i];
            }
            for (size_t i = index + 1; i < m_buttons.size() && !successor; ++i) {
                if (takes_focus(i))
                    successor = m_buttons[i];
            }
            if (successor)
                successor->setFocus(Qt::OtherFocusReason);
            else
                move_focus_out_of_strip(*button);
        }
        if (!placed)
            button->hide();
    }
}

void PerformanceMonitorWidget::move_focus_out_of_strip(QWidget& focused)
{
    auto is_own_button = [&](QWidget* widget) {
        return any_of(m_buttons, [&](auto* button) { return button == widget; });
    };
    for (auto* widget = focused.nextInFocusChain(); widget && widget != &focused; widget = widget->nextInFocusChain()) {
        if (is_own_button(widget) || widget == this || widget->window() != window())
            continue;
        if (widget->isVisible() && widget->isEnabled() && (widget->focusPolicy() & Qt::TabFocus) == Qt::TabFocus) {
            widget->setFocus(Qt::TabFocusReason);
            return;
        }
    }
    // NB: A window with nothing else to focus keeps no focus widget rather than an invisible one.
    focused.clearFocus();
}

void PerformanceMonitorWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_uses_nerd_layout)
        lay_out_nerd_segments();
}

void PerformanceMonitorWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange) {
        // NB: The constructor sets the font before the buttons exist.
        for (auto* button : m_buttons) {
            if (button)
                button->setFont(font());
        }
        if (m_uses_nerd_layout)
            lay_out_nerd_segments();
        else
            setFixedSize(sizeHint());
    }
}

void PerformanceMonitorWidget::contextMenuEvent(QContextMenuEvent* event)
{
    if (!m_uses_nerd_layout) {
        QWidget::contextMenuEvent(event);
        return;
    }
    QMenu menu(this);
    for (auto id : nerd_strip_segment_ids()) {
        auto* action = menu.addAction(qstring_from_ak_string(MUST(String::from_utf8(nerd_strip_segment_name(id)))));
        action->setCheckable(true);
        action->setChecked(s_enabled_segments.contains(id));
        QObject::connect(action, &QAction::toggled, [id](bool checked) { set_segment_enabled(id, checked); });
    }
    menu.addSeparator();
    QPointer<PerformanceMonitorWidget> guarded_this = this;
    auto* copy = menu.addAction("Copy Snapshot");
    QObject::connect(copy, &QAction::triggered, [guarded_this] {
        if (guarded_this)
            QGuiApplication::clipboard()->setText(qstring_from_ak_string(guarded_this->snapshot_text()));
    });
    menu.exec(event->globalPos());
    event->accept();
}

QStringList PerformanceMonitorWidget::text_segments() const
{
    return {
        m_stats.cpu_percent.has_value() ? QString("%1%").arg(*m_stats.cpu_percent, 0, 'f', 0) : QString("—"),
        m_stats.memory_bytes.has_value() ? qstring_from_ak_string(WebView::format_performance_bytes(*m_stats.memory_bytes)) : QString("—"),
        m_stats.peak_memory_bytes.has_value() ? qstring_from_ak_string(WebView::format_performance_bytes(*m_stats.peak_memory_bytes)) : QString("—"),
        QString("%1/s").arg(qstring_from_ak_string(WebView::format_performance_bytes(m_stats.download_bytes_per_second))),
        QString("%1/s").arg(qstring_from_ak_string(WebView::format_performance_bytes(m_stats.upload_bytes_per_second))),
        m_stats.frames_per_second.has_value() ? QString("%1").arg(*m_stats.frames_per_second, 0, 'f', 0) : QString("—"),
    };
}

void PerformanceMonitorWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(font());
    if (!m_uses_nerd_layout) {
        paint_legacy(painter);
        return;
    }

    // The hairlines between the tab's segments.
    auto const& chrome = Theme::chrome(Theme::chrome_palette(*this));
    painter.setPen(QPen(chrome.divider, 1));
    for (size_t i = 1; i < m_placements.size(); ++i) {
        if (m_placements[i].id == NerdStripSegmentID::All)
            continue;
        auto x = m_placements[i].x - (separator_width / 2.0);
        painter.drawLine(QPointF(x, 8), QPointF(x, height() - 8));
    }

    if (m_nerd_input.tab.has_value() && m_nerd_input.tab->is_live() && m_nerd_input.tab->performance.has_value())
        paint_sparkline(painter, m_nerd_input.tab->performance->cpu_history, (nerd_height - legacy_height) / 2);
}

void PerformanceMonitorWidget::paint_legacy(QPainter& painter)
{
    auto neutral = palette().color(QPalette::WindowText);
    auto label_color = neutral;
    label_color.setAlphaF(neutral.alphaF() * 0.65);
    auto x = text_start;
    QString accessible_text;
    auto segments = text_segments();
    auto dark = ChromeStyle::is_dark(palette());
    Array<QColor, 6> colors { neutral, neutral, neutral, QColor(dark ? BrandColors::SlateBlue100 : BrandColors::SlateBlue900), QColor(dark ? BrandColors::Violet50 : BrandColors::Violet900), neutral };
    for (size_t i = 0; i < s_labels.size(); ++i) {
        QString label = m_stats.other_tabs_sharing_processes > 0 ? s_shared_labels[i] : s_labels[i];
        auto label_width = this->label_width(i);
        auto value_width = fontMetrics().horizontalAdvance(s_value_templates[i]);
        painter.setPen(i == 3 || i == 4 ? colors[i] : label_color);
        painter.drawText(QRect(x, 0, label_width, height()), Qt::AlignVCenter | Qt::AlignLeft, label);
        painter.setPen(colors[i]);
        painter.save();
        painter.translate(x + label_width, 0);
        auto actual_width = fontMetrics().horizontalAdvance(segments[i]);
        // NB: Values sit against the end of their column, as numbers in a table do, so the gaps between metrics stay
        //     even and nothing moves as values change. Very large counters fit inside their column.
        if (actual_width > value_width) {
            painter.scale(static_cast<double>(value_width) / actual_width, 1);
            painter.drawText(QRect(0, 0, actual_width, height()), Qt::AlignVCenter | Qt::AlignRight, segments[i]);
        } else {
            painter.drawText(QRect(0, 0, value_width, height()), Qt::AlignVCenter | Qt::AlignRight, segments[i]);
        }
        painter.restore();
        x += label_width + value_width + metric_spacing;
        accessible_text += label + segments[i] + ' ';
    }
    if (!toolTip().isEmpty())
        accessible_text += toolTip();
    setAccessibleName(accessible_text);
    paint_sparkline(painter, m_stats.cpu_history, 0);
}

void PerformanceMonitorWidget::paint_sparkline(QPainter& painter, Vector<double> const& history, int top) const
{
    if (history.size() < 2)
        return;
    double ceiling = 100;
    for (auto value : history)
        ceiling = max(ceiling, value);
    QPainterPath path;
    for (size_t i = 0; i < history.size(); ++i) {
        QPointF point(2 + 40.0 * i / (history.size() - 1), top + 19 - 14 * history[i] / ceiling);
        if (i == 0)
            path.moveTo(point);
        else
            path.lineTo(point);
    }
    auto neutral = palette().color(QPalette::WindowText);
    auto sparkline_color = neutral;
    sparkline_color.setAlphaF(neutral.alphaF() * 0.45);
    painter.setPen(QPen(sparkline_color, 0.75));
    painter.drawPath(path);
}

}
