/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StringBuilder.h>
#include <AK/TypeCasts.h>
#include <UI/Qt/AllTabsPopover.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>

#include <QAction>
#include <QFontMetricsF>
#include <QFrame>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QtMath>

namespace Ladybird {

static constexpr int POPOVER_WIDTH = 384;
static constexpr int ROW_HEIGHT = 30;
// In Nerd Mode a row has a second line, for the tab's figures and its site.
static constexpr int NERD_ROW_HEIGHT = 40;
static constexpr int ROW_RADIUS = 6;
static constexpr int ROW_HORIZONTAL_PADDING = 10;
static constexpr int ROW_ICON_SIZE = 16;
static constexpr int ROW_GAP = 10;
static constexpr int LIST_MAX_HEIGHT = 420;
// A list that scrolls fades out over the bottom of its visible part.
static constexpr int LIST_FADE_HEIGHT = 50;
static constexpr int NERD_DETAIL_PIXEL_SIZE = 11;
static constexpr int NERD_REFRESH_INTERVAL_MS = 1000;
static constexpr float TEXT_CONTRAST = 4.5f;

static constexpr StringView separator = " · "sv;

static String join(Vector<String> const& parts)
{
    StringBuilder builder;
    builder.join(separator, parts);
    return MUST(builder.to_string());
}

// "ram:>100", "ram:<1.5gb", "cpu:>10" or "cpu:>10%": a comparison and a number, with an optional unit.
static Optional<AllTabsQuery::Threshold> parse_threshold(QStringView text, Optional<double> (*unit_scale)(QStringView))
{
    if (text.isEmpty())
        return {};
    AllTabsQuery::Threshold threshold;
    if (text.front() == '>')
        threshold.comparison = AllTabsQuery::Comparison::GreaterThan;
    else if (text.front() == '<')
        threshold.comparison = AllTabsQuery::Comparison::LessThan;
    else
        return {};
    text = text.mid(1);

    qsizetype number_length = 0;
    while (number_length < text.size() && (text[number_length].isDigit() || text[number_length] == '.'))
        ++number_length;
    if (number_length == 0)
        return {};
    bool ok = false;
    auto value = text.left(number_length).toDouble(&ok);
    if (!ok || value < 0)
        return {};
    auto scale = unit_scale(text.mid(number_length));
    if (!scale.has_value())
        return {};
    threshold.value = value * *scale;
    return threshold;
}

// NB: Memory is shown in decimal megabytes, so that is what a filter counts in.
static Optional<double> memory_unit_megabytes(QStringView unit)
{
    if (unit.isEmpty() || unit.compare(u"mb", Qt::CaseInsensitive) == 0 || unit.compare(u"m", Qt::CaseInsensitive) == 0)
        return 1;
    if (unit.compare(u"gb", Qt::CaseInsensitive) == 0 || unit.compare(u"g", Qt::CaseInsensitive) == 0)
        return 1000;
    return {};
}

static Optional<double> cpu_unit(QStringView unit)
{
    if (unit.isEmpty() || unit == u"%")
        return 1;
    return {};
}

AllTabsQuery parse_all_tabs_query(QString const& query, bool nerd_mode)
{
    AllTabsQuery result;
    auto trimmed = query.trimmed();
    // NB: Without Nerd Mode, the search is the text it always was.
    if (!nerd_mode) {
        result.text = trimmed;
        return result;
    }

    QStringList words;
    static QRegularExpression const whitespace(QStringLiteral("\\s+"));
    for (auto const& word : trimmed.split(whitespace, Qt::SkipEmptyParts)) {
        auto handled = [&] {
            if (word.compare(u"discarded", Qt::CaseInsensitive) == 0) {
                result.discarded = true;
                return true;
            }
            if (word.compare(u"loaded", Qt::CaseInsensitive) == 0) {
                result.loaded = true;
                return true;
            }
            if (word.compare(u"shared", Qt::CaseInsensitive) == 0) {
                result.shared = true;
                return true;
            }
            if (word.startsWith(u"pid:", Qt::CaseInsensitive)) {
                bool ok = false;
                auto pid = QStringView(word).mid(4).toLongLong(&ok);
                if (!ok || pid <= 0 || pid > NumericLimits<pid_t>::max())
                    return false;
                result.pid = static_cast<pid_t>(pid);
                return true;
            }
            if (word.startsWith(u"ram:", Qt::CaseInsensitive)) {
                auto threshold = parse_threshold(QStringView(word).mid(4), memory_unit_megabytes);
                if (!threshold.has_value())
                    return false;
                result.memory_megabytes = threshold;
                return true;
            }
            if (word.startsWith(u"cpu:", Qt::CaseInsensitive)) {
                auto threshold = parse_threshold(QStringView(word).mid(4), cpu_unit);
                if (!threshold.has_value())
                    return false;
                result.cpu_percent = threshold;
                return true;
            }
            return false;
        }();
        // NB: A filter that does not parse, such as "pid:" or "ram:>x", is searched for as text.
        if (!handled)
            words.append(word);
    }
    result.text = words.join(' ');
    return result;
}

static bool passes(AllTabsQuery::Threshold const& threshold, double value)
{
    switch (threshold.comparison) {
    case AllTabsQuery::Comparison::GreaterThan:
        return value > threshold.value;
    case AllTabsQuery::Comparison::LessThan:
        return value < threshold.value;
    }
    VERIFY_NOT_REACHED();
}

bool all_tabs_query_matches(AllTabsQuery const& query, QString const& title, QString const& detail, TabNerdSnapshot const* nerd)
{
    if (!query.text.isEmpty() && !title.contains(query.text, Qt::CaseInsensitive) && !detail.contains(query.text, Qt::CaseInsensitive))
        return false;
    if (!query.has_nerd_filter())
        return true;
    // NB: A row without figures, such as a recently closed tab's, matches no filter by them.
    if (!nerd)
        return false;

    if (query.pid.has_value() && (!nerd->is_live() || nerd->pid != query.pid))
        return false;
    auto const* performance = nerd->performance.has_value() ? &*nerd->performance : nullptr;
    if (query.memory_megabytes.has_value()) {
        if (!nerd->is_live() || !performance || !performance->memory_bytes.has_value())
            return false;
        if (!passes(*query.memory_megabytes, static_cast<double>(*performance->memory_bytes) / 1'000'000.0))
            return false;
    }
    if (query.cpu_percent.has_value()) {
        if (!nerd->is_live() || !performance || !performance->cpu_percent.has_value())
            return false;
        if (!passes(*query.cpu_percent, *performance->cpu_percent))
            return false;
    }
    if (query.discarded && nerd->lifecycle != NerdTabLifecycle::Discarded)
        return false;
    if (query.loaded && nerd->lifecycle != NerdTabLifecycle::Loaded)
        return false;
    if (query.shared && !(nerd->is_live() && nerd->shares_processes()))
        return false;
    return true;
}

Optional<String> all_tabs_nerd_stats_text(TabNerdSnapshot const& snapshot)
{
    switch (snapshot.lifecycle) {
    case NerdTabLifecycle::Discarded:
        return MUST(String::formatted("Discarded{}No live renderer", separator));
    case NerdTabLifecycle::Deferred:
        return MUST(String::formatted("Not loaded{}No live renderer", separator));
    case NerdTabLifecycle::Loaded:
        break;
    }
    if (snapshot.renderer_crashed)
        return MUST(String::formatted("Renderer crashed{}No live renderer", separator));

    Vector<String> parts;
    if (snapshot.performance.has_value()) {
        auto const& performance = *snapshot.performance;
        // NB: "≥" says a process had no reading, and "*" that a shared process counts in full for each of its tabs.
        if (performance.memory_bytes.has_value())
            parts.append(MUST(String::formatted("{}{}{}", performance.is_partial ? "≥"sv : ""sv, WebView::format_performance_bytes(*performance.memory_bytes), snapshot.shares_processes() ? "*"sv : ""sv)));
        if (performance.cpu_percent.has_value())
            parts.append(MUST(String::formatted("{:.1f}% CPU", *performance.cpu_percent)));
    }
    if (snapshot.pid.has_value())
        parts.append(MUST(String::formatted("PID {}", *snapshot.pid)));
    if (parts.is_empty())
        return {};
    return join(parts);
}

String all_tabs_nerd_detail_text(TabNerdSnapshot const& snapshot, StringView site)
{
    Vector<String> parts;
    if (auto stats = all_tabs_nerd_stats_text(snapshot); stats.has_value())
        parts.append(stats.release_value());
    if (!site.is_empty())
        parts.append(MUST(String::from_utf8(site)));
    return join(parts);
}

String all_tabs_nerd_tooltip_text(TabNerdSnapshot const& snapshot, StringView site)
{
    StringBuilder builder;
    builder.append(all_tabs_nerd_detail_text(snapshot, site));
    if (snapshot.is_live() && snapshot.pressure != WebView::PressureLevel::Normal)
        builder.appendff("\nPressure: {}", nerd_pressure_description(snapshot.pressure));
    if (snapshot.is_live() && snapshot.shares_processes())
        builder.append("\n* Includes processes shared with other tabs"sv);
    return MUST(builder.to_string());
}

// NB: CPU counts each core, so a busy tab can use more than 100%, and Linux PIDs run to seven digits.
static constexpr StringView nerd_stats_width_templates[] = {
    "≥999.9 MB* · 9999.9% CPU · PID 9999999"sv,
    "≥9.9 GB* · 9999.9% CPU · PID 9999999"sv,
    "Discarded · No live renderer"sv,
    "Not loaded · No live renderer"sv,
    "Renderer crashed · No live renderer"sv,
};

ReadonlySpan<StringView> all_tabs_nerd_stats_width_templates()
{
    return nerd_stats_width_templates;
}

AllTabsCounts all_tabs_counts(ReadonlySpan<TabNerdSnapshot> snapshots)
{
    AllTabsCounts counts;
    for (auto const& snapshot : snapshots) {
        ++counts.total;
        switch (snapshot.lifecycle) {
        case NerdTabLifecycle::Loaded:
            ++counts.loaded;
            break;
        case NerdTabLifecycle::Deferred:
            ++counts.deferred;
            break;
        case NerdTabLifecycle::Discarded:
            ++counts.discarded;
            break;
        }
    }
    return counts;
}

String all_tabs_summary_text(AllTabsCounts const& counts, Optional<WebView::BrowserTelemetrySnapshot> const& browser, NerdScopeKind scope)
{
    StringBuilder builder;
    builder.appendff("{} {} ({} loaded, {} discarded", WebView::format_grouped_count(counts.total), counts.total == 1 ? "tab"sv : "tabs"sv,
        WebView::format_grouped_count(counts.loaded), WebView::format_grouped_count(counts.discarded));
    // NB: A restored tab that was never selected is neither loaded nor discarded.
    if (counts.deferred > 0)
        builder.appendff(", {} not loaded", WebView::format_grouped_count(counts.deferred));
    builder.append(')');

    // NB: A tab's memory counts its shared processes in full, so a sum over the tabs would count them again for each
    //     of their tabs. The browser summary counts each WebContent process once.
    if (browser.has_value() && nerd_scope_policy(scope).process_type_breakdown) {
        for (auto const& type : browser->by_process_type) {
            if (type.type != WebView::ProcessType::WebContent)
                continue;
            builder.appendff("{}{}{} WebContent RAM (dedup)", separator, browser->is_partial ? "≥"sv : ""sv, nerd_compact_memory_text(type.memory_bytes));
        }
    }
    return MUST(builder.to_string());
}

static QFont nerd_detail_font(QFont font)
{
    font.setPixelSize(NERD_DETAIL_PIXEL_SIZE);
    font.setFeature(QFont::Tag("tnum"), 1);
    return font;
}

// Rows of tabs, each with its favicon, title and site. The current tab's row is filled and its title bold.
class AllTabsList final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    // The open tabs keep a row highlighted for the keyboard, while the recently closed ones only follow the pointer.
    enum class Highlight : u8 {
        Keyboard,
        Pointer,
    };

    AllTabsList(Highlight highlight, QWidget* parent)
        : QWidget(parent)
        , m_highlight(highlight)
    {
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    Function<void(size_t)> on_activate;

    void set_entries(Vector<AllTabsPopover::Entry> entries)
    {
        m_entries = AK::move(entries);
        m_nerd.clear();
        filter({});
    }

    Vector<AllTabsPopover::Entry> const& entries() const { return m_entries; }

    // The figures of each entry, in its order, or nothing to show the rows without them. The rows are filtered again
    // only by filter().
    void set_nerd(Vector<Optional<TabNerdSnapshot>> nerd)
    {
        VERIFY(nerd.is_empty() || nerd.size() == m_entries.size());
        auto had_nerd = !m_nerd.is_empty();
        m_nerd = AK::move(nerd);
        if (had_nerd != !m_nerd.is_empty())
            setFixedHeight(static_cast<int>(m_rows.size()) * row_height());
        update();
    }

    TabNerdSnapshot const* nerd_for(size_t index) const
    {
        if (index >= m_nerd.size() || !m_nerd[index].has_value())
            return nullptr;
        return &*m_nerd[index];
    }

    int row_height() const { return m_nerd.is_empty() ? ROW_HEIGHT : NERD_ROW_HEIGHT; }

    void filter(AllTabsQuery const& query)
    {
        m_rows.clear();
        for (size_t index = 0; index < m_entries.size(); ++index) {
            auto const& entry = m_entries[index];
            if (all_tabs_query_matches(query, entry.title, entry.detail, nerd_for(index)))
                m_rows.append(index);
        }

        // The current tab starts out highlighted, and otherwise the first match.
        auto is_empty_query = query.text.isEmpty() && !query.has_nerd_filter();
        m_keyboard_row = m_rows.is_empty() || m_highlight == Highlight::Pointer ? -1 : 0;
        if (is_empty_query && m_highlight == Highlight::Keyboard) {
            for (size_t row = 0; row < m_rows.size(); ++row) {
                if (m_entries[m_rows[row]].is_current)
                    m_keyboard_row = static_cast<int>(row);
            }
        }
        m_highlighted_row = m_keyboard_row;
        // NB: The list is as wide as the room it is given, so its rows' rounded ends both show.
        setFixedHeight(static_cast<int>(m_rows.size()) * row_height());
        update();
    }

    int highlighted_row() const { return m_highlighted_row; }

    QObject* keyboard_tab() const
    {
        if (m_keyboard_row < 0)
            return nullptr;
        return m_entries[m_rows[m_keyboard_row]].tab;
    }

    bool set_keyboard_tab(QObject* tab)
    {
        if (!tab)
            return false;
        for (size_t row = 0; row < m_rows.size(); ++row) {
            if (m_entries[m_rows[row]].tab == tab) {
                m_keyboard_row = static_cast<int>(row);
                m_highlighted_row = m_keyboard_row;
                update();
                return true;
            }
        }
        return false;
    }
    QRect row_rect(int row) const { return { 0, row * row_height(), width(), row_height() }; }
    size_t row_count() const { return m_rows.size(); }

    void move_highlight(int delta)
    {
        if (m_rows.is_empty())
            return;
        m_highlighted_row = clamp(m_highlighted_row + delta, 0, static_cast<int>(m_rows.size()) - 1);
        m_keyboard_row = m_highlighted_row;
        update();
    }

    void activate_highlighted_row()
    {
        if (m_highlighted_row >= 0 && on_activate)
            on_activate(m_rows[m_highlighted_row]);
    }

    // NB: The figures change each second, so they are read on hover rather than announced. A row without figures has
    //     empty content, so that no other tooltip shows for it.
    ToolTipContent tooltip_at(QPoint position) const
    {
        auto row = position.y() >= 0 ? position.y() / row_height() : -1;
        if (row < 0 || row >= static_cast<int>(m_rows.size()))
            return {};
        auto index = m_rows[row];
        auto const* nerd = nerd_for(index);
        if (!nerd)
            return {};
        auto text = qstring_from_ak_string(all_tabs_nerd_tooltip_text(*nerd, ak_string_from_qstring(m_entries[index].detail)));
        return ToolTipContent { .text = AK::move(text), .rect = row_rect(row), .rows = {}, .accessible_text = {} };
    }

private:
    virtual bool event(QEvent* event) override
    {
        // NB: PlainTextEventFilter takes these events before the list sees them, and shows tooltip_at() itself (by way
        //     of all_tabs_list_tooltip_at()). This is for an application without the filter.
        if (event->type() == QEvent::ToolTip) {
            auto* help = static_cast<QHelpEvent*>(event);
            if (auto content = tooltip_at(help->pos()); !content.text.isEmpty())
                show_tooltip(help->globalPos(), content, *this, toolTipDuration());
            else
                hide_tooltip();
            return true;
        }
        return QWidget::event(event);
    }

    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        auto const& panel = Theme::panel();

        auto title_font = font();
        auto detail_font = font();
        detail_font.setPixelSize(12);
        QFontMetricsF detail_metrics(detail_font);
        auto nerd_font = nerd_detail_font(font());
        QFontMetricsF nerd_metrics(nerd_font);
        auto is_nerd = !m_nerd.is_empty();
        qreal reserved_stats_width = 0;
        if (is_nerd) {
            for (auto text : all_tabs_nerd_stats_width_templates())
                reserved_stats_width = max(reserved_stats_width, nerd_metrics.horizontalAdvance(qstring_from_ak_string(text)));
        }

        for (size_t row = 0; row < m_rows.size(); ++row) {
            auto const& entry = m_entries[m_rows[row]];
            auto rect = row_rect(static_cast<int>(row));

            Optional<QColor> fill;
            if (entry.is_current || static_cast<int>(row) == m_highlighted_row) {
                fill = static_cast<int>(row) == m_highlighted_row && !entry.is_current ? panel.pressed : panel.control;
                QPainterPath path;
                path.addRoundedRect(QRectF(rect), ROW_RADIUS, ROW_RADIUS);
                painter.fillPath(path, *fill);
            }
            // The other side of a shown split view is on display too, so its row is outlined like the current one's.
            if (entry.is_visible && !entry.is_current) {
                painter.save();
                painter.setPen(QPen(panel.separator, 1));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), ROW_RADIUS, ROW_RADIUS);
                painter.restore();
            }

            auto x = rect.left() + ROW_HORIZONTAL_PADDING;
            auto right = rect.right() + 1 - ROW_HORIZONTAL_PADDING;

            if (is_nerd) {
                // NB: The title has the first line to itself; the figures keep a column of their own on the second, so
                //     that neither the title nor the site moves as they change.
                QRect icon_rect { x, rect.top() + 7, ROW_ICON_SIZE, ROW_ICON_SIZE };
                auto icon = entry.icon.isNull() ? create_chrome_icon(ChromeIcon::Globe, panel.muted) : entry.icon;
                icon.paint(&painter, icon_rect);
                x += ROW_ICON_SIZE + ROW_GAP;
                auto text_width = right - x;

                painter.setFont(title_font);
                painter.setPen(panel.text);
                QRect title_rect { x, rect.top() + 3, text_width, 20 };
                painter.drawText(title_rect, Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(title_font).elidedText(entry.title, Qt::ElideRight, text_width));

                auto background = fill.value_or(panel.surface);
                auto muted = Theme::with_minimum_contrast(panel.muted, background, TEXT_CONTRAST);
                auto stats_width = min(qCeil(reserved_stats_width), text_width);
                QRect stats_rect { x, rect.top() + 22, stats_width, 15 };
                auto const* nerd = nerd_for(m_rows[row]);
                if (nerd) {
                    if (auto stats = all_tabs_nerd_stats_text(*nerd); stats.has_value()) {
                        auto color = muted;
                        if (nerd->is_live())
                            color = nerd_pressure_color(nerd->pressure, background, NerdInk::Text).value_or(muted);
                        painter.setFont(nerd_font);
                        painter.setPen(color);
                        painter.drawText(stats_rect, Qt::AlignVCenter | Qt::AlignLeft, nerd_metrics.elidedText(qstring_from_ak_string(*stats), Qt::ElideRight, stats_width));
                    }
                }
                auto site_x = x + stats_width + ROW_GAP;
                auto site_width = right - site_x;
                if (site_width > 0 && !entry.detail.isEmpty()) {
                    painter.setFont(nerd_font);
                    painter.setPen(muted);
                    painter.drawText(QRect(site_x, stats_rect.top(), site_width, stats_rect.height()), Qt::AlignVCenter | Qt::AlignRight, nerd_metrics.elidedText(entry.detail, Qt::ElideMiddle, site_width));
                }
                continue;
            }

            QRect icon_rect { x, rect.center().y() - (ROW_ICON_SIZE / 2) + 1, ROW_ICON_SIZE, ROW_ICON_SIZE };
            auto icon = entry.icon.isNull() ? create_chrome_icon(ChromeIcon::Globe, panel.muted) : entry.icon;
            icon.paint(&painter, icon_rect);
            x += ROW_ICON_SIZE + ROW_GAP;

            auto detail_width = min(qCeil(detail_metrics.horizontalAdvance(entry.detail)), (right - x) / 2);
            painter.setFont(detail_font);
            painter.setPen(panel.muted);
            painter.drawText(QRect(right - detail_width, rect.top(), detail_width, rect.height()), Qt::AlignVCenter | Qt::AlignRight, detail_metrics.elidedText(entry.detail, Qt::ElideMiddle, detail_width));

            painter.setFont(title_font);
            painter.setPen(panel.text);
            auto title_width = right - detail_width - ROW_GAP - x;
            painter.drawText(QRect(x, rect.top(), title_width, rect.height()), Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(title_font).elidedText(entry.title, Qt::ElideRight, title_width));
        }

        // More rows below the visible part of the list fade in from under it.
        auto visible = visibleRegion().boundingRect();
        if (visible.bottom() < height() - 1) {
            auto fade_top = visible.bottom() + 1 - LIST_FADE_HEIGHT;
            QLinearGradient fade(0, fade_top, 0, visible.bottom() + 1);
            auto transparent_surface = panel.surface;
            transparent_surface.setAlpha(0);
            fade.setColorAt(0.0, transparent_surface);
            fade.setColorAt(1.0, panel.surface);
            painter.fillRect(QRect(0, fade_top, width(), LIST_FADE_HEIGHT), fade);
        }
    }

    virtual void mouseMoveEvent(QMouseEvent* event) override
    {
        auto row = event->position().toPoint().y() / row_height();
        if (row >= 0 && row < static_cast<int>(m_rows.size()) && row != m_highlighted_row) {
            m_highlighted_row = row;
            update();
        }
    }

    // Once the pointer leaves, the highlight goes back to the row the keyboard had.
    virtual void leaveEvent(QEvent*) override
    {
        if (m_highlighted_row != m_keyboard_row) {
            m_highlighted_row = m_keyboard_row;
            update();
        }
    }

    virtual void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton || !rect().contains(event->position().toPoint()))
            return;
        m_highlighted_row = event->position().toPoint().y() / row_height();
        activate_highlighted_row();
    }

    Highlight m_highlight { Highlight::Keyboard };
    Vector<AllTabsPopover::Entry> m_entries;
    // In Nerd Mode, the figures of each entry, in its order; otherwise empty.
    Vector<Optional<TabNerdSnapshot>> m_nerd;
    Vector<size_t> m_rows;
    int m_highlighted_row { -1 };
    // The row highlighted for the keyboard, which the pointer's highlight only stands in for while the pointer is over
    // the list.
    int m_keyboard_row { -1 };
};

Optional<ToolTipContent> all_tabs_list_tooltip_at(QWidget const& widget, QPoint position)
{
    // NB: The filter also offers the event to the list's parents, whose positions are not the list's.
    if (auto const* list = as_if<AllTabsList>(&widget))
        return list->tooltip_at(position);
    return {};
}

AllTabsPopover::AllTabsPopover(QWidget* parent)
    : Popover(parent)
{
    setAccessibleName("All tabs");
    card().setObjectName("LadybirdAllTabsPopover");
    card().setFixedWidth(POPOVER_WIDTH);

    auto* layout = new QVBoxLayout(&card());
    layout->setContentsMargins(6, 8, 6, 6);
    layout->setSpacing(0);

    m_search_field = new QLineEdit(&card());
    m_search_field->setObjectName("LadybirdAllTabsSearch");
    m_search_field->setAccessibleName("Search tabs");
    m_search_field->addAction(create_chrome_icon(ChromeIcon::Search, Theme::panel().muted), QLineEdit::LeadingPosition);
    m_search_field->installEventFilter(this);
    QObject::connect(m_search_field, &QLineEdit::textChanged, this, [this] { update_search(); });
    auto* search_row = new QHBoxLayout;
    search_row->setContentsMargins(4, 0, 4, 0);
    search_row->addWidget(m_search_field);
    layout->addLayout(search_row);
    layout->addSpacing(8);

    // In Nerd Mode, how many of the window's tabs are loaded, and what the browser's WebContent processes use.
    m_summary = new QLabel(&card());
    m_summary->setObjectName("LadybirdAllTabsNerdSummary");
    m_summary->setTextFormat(Qt::PlainText);
    m_summary->setContentsMargins(10, 0, 10, 6);
    m_summary->setFont(nerd_detail_font(m_summary->font()));
    m_summary->setToolTip("The tabs of this window. WebContent RAM counts each WebContent process of the browser once, however many tabs share it.");
    m_summary->hide();
    layout->addWidget(m_summary);

    m_tab_list = new AllTabsList(AllTabsList::Highlight::Keyboard, &card());
    m_tab_list->on_activate = [this](size_t index) {
        close();
        if (on_tab_activated)
            on_tab_activated(index);
    };

    m_scroll_area = new QScrollArea(&card());
    m_scroll_area->setObjectName("LadybirdAllTabsList");
    m_scroll_area->setFrameShape(QFrame::NoFrame);
    m_scroll_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll_area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll_area->setWidgetResizable(true);
    m_scroll_area->setWidget(m_tab_list);
    // NB: QScrollArea fills the background of the widget it scrolls, but the list sits on the card.
    m_tab_list->setAutoFillBackground(false);
    m_scroll_area->viewport()->setAutoFillBackground(false);
    // NB: The fade at the bottom of the list moves with the visible part, so scrolling repaints the whole list.
    QObject::connect(m_scroll_area->verticalScrollBar(), &QScrollBar::valueChanged, m_tab_list, qOverload<>(&QWidget::update));
    layout->addWidget(m_scroll_area);

    // The tabs closed most recently, below the open ones.
    m_recently_closed_section = new QWidget(&card());
    auto* section_layout = new QVBoxLayout(m_recently_closed_section);
    section_layout->setContentsMargins(0, 6, 0, 0);
    section_layout->setSpacing(0);
    auto* separator = new QFrame(m_recently_closed_section);
    separator->setObjectName("LadybirdPopoverSeparator");
    separator->setFixedHeight(1);
    auto* separator_row = new QHBoxLayout;
    separator_row->setContentsMargins(10, 0, 10, 0);
    separator_row->addWidget(separator);
    section_layout->addLayout(separator_row);
    section_layout->addSpacing(6);
    auto* heading = new QLabel("Recently closed", m_recently_closed_section);
    heading->setObjectName("LadybirdAllTabsHeading");
    heading->setContentsMargins(10, 4, 10, 4);
    section_layout->addWidget(heading);
    m_recently_closed_list = new AllTabsList(AllTabsList::Highlight::Pointer, m_recently_closed_section);
    m_recently_closed_list->on_activate = [this](size_t index) {
        close();
        if (on_recently_closed_activated)
            on_recently_closed_activated(index);
    };
    section_layout->addWidget(m_recently_closed_list);
    layout->addWidget(m_recently_closed_section);

    // NB: The figures are read again once a second, only while the list is open in Nerd Mode.
    m_nerd_refresh_timer = new QTimer(this);
    m_nerd_refresh_timer->setInterval(NERD_REFRESH_INTERVAL_MS);
    QObject::connect(m_nerd_refresh_timer, &QTimer::timeout, this, [this] { refresh_nerd_stats(); });
}

AllTabsPopover::~AllTabsPopover() = default;

void AllTabsPopover::set_recently_closed(Vector<Entry> entries)
{
    m_recently_closed_list->set_entries(AK::move(entries));
    // NB: Only this list is filtered again, so that the open tabs keep the row picked with the keyboard.
    filter_recently_closed(parse_all_tabs_query(m_search_field->text(), nerd_mode_is_on()));
    card().adjustSize();
    adjustSize();
}

void AllTabsPopover::set_tabs(Vector<Entry> entries)
{
    m_search_field->setPlaceholderText(QString("Search %1 tabs").arg(entries.size()));
    // NB: The search and the tab picked with the keyboard stay as they were while the list is filled again for tabs that
    //     open, close or change behind it. If that tab is gone, the highlight starts over.
    QPointer<QObject> keyboard_tab = isVisible() ? m_tab_list->keyboard_tab() : nullptr;
    m_tab_list->set_entries(AK::move(entries));
    if (!isVisible())
        m_search_field->clear();
    ensure_nerd_interest();
    refresh_nerd_stats();
    update_search();
    if (m_tab_list->set_keyboard_tab(keyboard_tab))
        m_scroll_area->ensureVisible(0, m_tab_list->row_rect(m_tab_list->highlighted_row()).center().y(), 0, m_tab_list->row_height());
}

void AllTabsPopover::update_search()
{
    auto query = parse_all_tabs_query(m_search_field->text(), nerd_mode_is_on());
    m_tab_list->filter(query);
    m_scroll_area->setFixedHeight(min(LIST_MAX_HEIGHT, m_tab_list->height()));
    filter_recently_closed(query);
    if (auto row = m_tab_list->highlighted_row(); row >= 0)
        m_scroll_area->ensureVisible(0, m_tab_list->row_rect(row).center().y(), 0, m_tab_list->row_height());
    card().adjustSize();
    adjustSize();
}

void AllTabsPopover::filter_recently_closed(AllTabsQuery const& query)
{
    m_recently_closed_list->filter(query);
    m_recently_closed_section->setVisible(m_recently_closed_list->row_count() > 0);
}

// NB: Nerd Mode is read from the settings only once the list has been shown, which the tab widget does with an
//     application around it.
bool AllTabsPopover::nerd_mode_is_on() const
{
    return m_nerd_interest.is_held() && NerdTelemetry::the().is_enabled();
}

void AllTabsPopover::ensure_nerd_interest()
{
    if (m_nerd_interest.is_held())
        return;
    // NB: The window's surfaces ask for the browser-wide figures only while the window shows pages, which it does
    //     while its list is open. The list's own window is a popup, so the window is its parent's.
    auto* window = parentWidget() ? as_if<BrowserWindow>(parentWidget()->window()) : nullptr;
    if (!window)
        return;
    m_nerd_interest = NerdTelemetry::the().register_window_interest(*window, WebView::NerdStatsDemand::TabStats | WebView::NerdStatsDemand::BrowserSummary);
    m_nerd_interest.set_active(isVisible() && NerdTelemetry::the().is_enabled());
    QObject::connect(&NerdTelemetry::the(), &NerdTelemetry::nerd_mode_toggled, this, [this](bool) {
        if (isVisible())
            update_nerd_state();
    });
}

void AllTabsPopover::refresh_nerd_stats()
{
    // NB: The rows and the summary take their Nerd Mode shape before the list is shown and placed, so that it opens at
    //     the size it keeps. Their figures come once the list asks for them.
    m_summary->setVisible(nerd_mode_is_on());
    if (!nerd_mode_is_on()) {
        m_tab_list->set_nerd({});
        return;
    }

    Vector<Optional<TabNerdSnapshot>> nerd;
    Vector<TabNerdSnapshot> snapshots;
    for (auto const& entry : m_tab_list->entries()) {
        auto* tab = qobject_cast<Tab*>(entry.tab.data());
        if (!tab) {
            nerd.append({});
            continue;
        }
        auto snapshot = NerdTelemetry::snapshot_for(*tab);
        snapshots.append(snapshot);
        nerd.append(AK::move(snapshot));
    }

    // NB: Rows only come and go with the figures while a filter asks about them; otherwise they are only repainted.
    auto query = parse_all_tabs_query(m_search_field->text(), true);
    QPointer<QObject> keyboard_tab = m_tab_list->keyboard_tab();
    m_tab_list->set_nerd(AK::move(nerd));
    if (query.has_nerd_filter()) {
        update_search();
        if (m_tab_list->set_keyboard_tab(keyboard_tab))
            m_scroll_area->ensureVisible(0, m_tab_list->row_rect(m_tab_list->highlighted_row()).center().y(), 0, m_tab_list->row_height());
    }

    auto* window = parentWidget() ? as_if<BrowserWindow>(parentWidget()->window()) : nullptr;
    // NB: While the window's scope is unknown, the browser-wide figures are left out, and the most restrictive policy
    //     decides the rest (NerdMode.md §4.1).
    auto scope = window ? NerdTelemetry::scope_of(*window) : Optional<NerdScope> {};
    auto kind = scope.has_value() ? scope->kind : NerdScopeKind::Private;
    auto browser = scope.has_value() ? NerdTelemetry::scoped_browser_telemetry_for(kind) : Optional<WebView::BrowserTelemetrySnapshot> {};
    auto summary = qstring_from_ak_string(all_tabs_summary_text(all_tabs_counts(snapshots), browser, kind));
    if (m_summary->accessibleName() != summary) {
        m_summary->setText(QFontMetrics(m_summary->font()).elidedText(summary, Qt::ElideRight, POPOVER_WIDTH - 2 * 6 - 2 * 10 - 2));
        m_summary->setAccessibleName(summary);
    }
}

void AllTabsPopover::update_summary()
{
    auto const& panel = Theme::panel();
    auto muted = Theme::with_minimum_contrast(panel.muted, panel.surface, TEXT_CONTRAST);
    m_summary->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(muted.name(QColor::HexRgb)));
}

void AllTabsPopover::update_nerd_state()
{
    auto active = isVisible() && nerd_mode_is_on();
    m_nerd_interest.set_active(active);
    if (active) {
        if (!m_nerd_refresh_timer->isActive())
            m_nerd_refresh_timer->start();
    } else {
        m_nerd_refresh_timer->stop();
    }
    refresh_nerd_stats();
    update_search();
}

void AllTabsPopover::showEvent(QShowEvent* event)
{
    Popover::showEvent(event);
    ensure_nerd_interest();
    update_summary();
    update_nerd_state();
    m_search_field->setFocus();
}

void AllTabsPopover::hideEvent(QHideEvent* event)
{
    Popover::hideEvent(event);
    m_nerd_interest.set_active(false);
    m_nerd_refresh_timer->stop();
}

bool AllTabsPopover::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_search_field && event->type() == QEvent::KeyPress) {
        auto key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down) {
            m_tab_list->move_highlight(key == Qt::Key_Up ? -1 : 1);
            m_scroll_area->ensureVisible(0, m_tab_list->row_rect(m_tab_list->highlighted_row()).center().y(), 0, m_tab_list->row_height());
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            m_tab_list->activate_highlighted_row();
            return true;
        }
    }
    return Popover::eventFilter(watched, event);
}

void AllTabsPopover::update_chrome_style(QPalette const& palette)
{
    setPalette(palette);
    setStyleSheet(ChromeStyle::all_tabs_popover_style_sheet(palette));
    update_summary();
    m_tab_list->update();
    m_recently_closed_list->update();
}

}
