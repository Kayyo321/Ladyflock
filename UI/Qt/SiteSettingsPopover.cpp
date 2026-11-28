/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/HashMap.h>
#include <AK/QuickSort.h>
#include <AK/StringBuilder.h>
#include <LibHTTP/Status.h>
#include <LibURL/URL.h>
#include <UI/Qt/AddressBarNerdStats.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/SiteSettingsPopover.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>

#include <QClipboard>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

namespace Ladybird {

static constexpr int POPOVER_WIDTH = 344;
static constexpr int ROW_HEIGHT = 36;
static constexpr int BLOCKED_RESOURCE_ROW_HEIGHT = 26;
// NB: The heading of a page without a site leaves its text the card's width less the card's border, the page's and the
//     heading's side margins, and the favicon and the space after it.
static constexpr int NO_SITE_TITLE_WIDTH = POPOVER_WIDTH - 2 * 1 - 2 * 6 - 2 * 10 - 28 - 10;

// Nerd Mode's Technical details section (NerdMode.md §5.5).
static constexpr int TECHNICAL_ROW_SPACING = 3;
static constexpr int TECHNICAL_COLUMN_SPACING = 10;
static constexpr int TECHNICAL_FONT_PIXEL_SIZE = 11;
static constexpr int WATERFALL_HEIGHT = 10;
// NB: The section's text has the card's width less the card's border and the page's and the section's side margins.
static constexpr int TECHNICAL_TEXT_WIDTH = POPOVER_WIDTH - 2 * 1 - 2 * 6 - 2 * 10;
static constexpr float TEXT_CONTRAST = 4.5f;
static constexpr float MARK_CONTRAST = 3.0f;
static constexpr auto TECHNICAL_DEMAND = WebView::NerdStatsDemand::TabStats | WebView::NerdStatsDemand::Navigation | WebView::NerdStatsDemand::Renderer | WebView::NerdStatsDemand::Compositor;

static constexpr StringView separator = " · "sv;

static String join(Vector<String> const& parts, StringView between = separator)
{
    StringBuilder builder;
    builder.join(between, parts);
    return MUST(builder.to_string());
}

static String plural(u64 count, StringView singular, StringView plural)
{
    return MUST(String::formatted("{} {}", WebView::format_grouped_count(count), count == 1 ? singular : plural));
}

// NB: A phase that took under half a millisecond still took time, which "0 ms" would deny.
static String milliseconds_text(i64 microseconds)
{
    if (microseconds > 0 && microseconds < 500)
        return "<1 ms"_string;
    return MUST(String::formatted("{} ms", (microseconds + 500) / 1000));
}

StringView site_technical_process_policy_label(WebView::TabProcesses policy)
{
    switch (policy) {
    case WebView::TabProcesses::PerTab:
        return "PerTab policy"sv;
    case WebView::TabProcesses::PerOrigin:
        return "PerOrigin policy"sv;
    case WebView::TabProcesses::PerSite:
        return "PerSite policy"sv;
    case WebView::TabProcesses::PerTabWithoutSiteIsolation:
        return "PerTab policy without site isolation"sv;
    }
    VERIFY_NOT_REACHED();
}

static String status_text(u32 code)
{
    // NB: reason_phrase_for_code() only knows the status classes.
    if (code >= 100 && code <= 599)
        return MUST(String::formatted("{} {}", code, HTTP::reason_phrase_for_code(code)));
    return String::number(code);
}

// The kinds of what was blocked, by how many distinct hosts of each there were. The blocked list keeps each host and
// kind once, so it cannot say how many requests of a kind were blocked.
static Optional<String> blocked_kinds_text(ReadonlySpan<WebView::BlockedResource> resources)
{
    HashMap<String, u32> counts;
    for (auto const& resource : resources)
        counts.set(resource.kind, counts.get(resource.kind).value_or(0) + 1);
    if (counts.is_empty())
        return {};
    Vector<String> kinds;
    for (auto const& it : counts)
        kinds.append(it.key);
    quick_sort(kinds, [&](auto const& a, auto const& b) {
        auto count_a = counts.get(a).value();
        auto count_b = counts.get(b).value();
        return count_a != count_b ? count_a > count_b : a < b;
    });
    Vector<String> parts;
    for (auto const& kind : kinds)
        parts.append(MUST(String::formatted("{} {}", counts.get(kind).value(), kind)));
    return join(parts, ", "sv);
}

Vector<NerdTooltipRow> site_technical_detail_rows(SiteTechnicalDetails const& details)
{
    auto const& tab = details.tab;
    Vector<NerdTooltipRow> rows;
    auto add = [&](StringView label, Vector<String> const& parts) {
        if (!parts.is_empty())
            rows.append({ MUST(String::from_utf8(label)), join(parts) });
    };

    Vector<String> protocol;
    Vector<String> tls;
    if (tab.navigation.has_value()) {
        auto const& navigation = *tab.navigation;
        if (auto description = nerd_protocol_description(navigation.http_protocol); description.has_value())
            protocol.append(description.release_value());
        else if (!navigation.http_protocol.is_empty())
            protocol.append(navigation.http_protocol);
        if (navigation.http_status_code.has_value())
            protocol.append(status_text(*navigation.http_status_code));
        if (navigation.cache_state.has_value())
            protocol.append(MUST(String::formatted("Cache: {}", nerd_cache_state_label(*navigation.cache_state))));
        if (navigation.tls_version.has_value()) {
            tls.append(nerd_tls_version_display(*navigation.tls_version));
            if (navigation.tls_cipher_suite.has_value())
                tls.append(*navigation.tls_cipher_suite);
        }
    }
    add("Protocol"sv, protocol);
    add("TLS"sv, tls);

    Vector<String> origin;
    if (details.origin.has_value())
        origin.append(*details.origin);
    if (tab.scope.has_value())
        origin.append(MUST(String::formatted("Identity: {}", nerd_scope_label(*tab.scope))));
    if (tab.navigation.has_value() && !tab.navigation->dns_mode.is_empty())
        origin.append(MUST(String::formatted("DNS: {}", tab.navigation->dns_mode)));
    add("Origin / ID"sv, origin);

    Vector<String> process;
    if (tab.renderer_crashed) {
        process.append("Renderer crashed"_string);
    } else if (tab.lifecycle != NerdTabLifecycle::Loaded) {
        process.append("No live renderer"_string);
    } else if (tab.pid.has_value()) {
        process.append(MUST(String::formatted("PID {}", *tab.pid)));
        process.append(MUST(String::from_utf8(site_technical_process_policy_label(details.process_policy))));
        if (tab.performance.has_value() && tab.performance->subframe_count > 0)
            process.append(plural(tab.performance->subframe_count, "OOP frame"sv, "OOP frames"sv));
    }
    add("Process"sv, process);

    Vector<String> resources;
    if (tab.performance.has_value()) {
        auto const& performance = *tab.performance;
        // NB: A shared process counts in full for each of its tabs, which "*" says, and a process without a reading is
        //     left out, which "≥" says.
        auto shared = tab.shares_processes() ? "*"sv : ""sv;
        auto at_least = performance.is_partial ? "≥"sv : ""sv;
        if (performance.memory_bytes.has_value()) {
            StringBuilder memory;
            memory.appendff("{}{}{} RAM", at_least, WebView::format_performance_bytes(*performance.memory_bytes), shared);
            if (performance.peak_memory_bytes.has_value())
                memory.appendff(" (Peak {})", WebView::format_performance_bytes(*performance.peak_memory_bytes));
            resources.append(MUST(memory.to_string()));
        }
        if (performance.cpu_percent.has_value())
            resources.append(MUST(String::formatted("{}{:.1f}%{} CPU", at_least, *performance.cpu_percent, shared)));
        if (performance.frames_per_second.has_value())
            resources.append(MUST(String::formatted("{:.0f} FPS", *performance.frames_per_second)));
    }
    add("Resources"sv, resources);

    Vector<String> engine;
    if (tab.renderer.has_value()) {
        auto const& renderer = *tab.renderer;
        engine.append(MUST(String::formatted("{}{} DOM", renderer.is_partial ? "≥"sv : ""sv, WebView::format_grouped_count(renderer.dom_node_count))));
        // NB: Every page of the renderer thread shares its heap, so the figure is never the tab's alone.
        engine.append(MUST(String::formatted("{} GC (shared heap)", WebView::format_performance_bytes(renderer.gc_live_cell_bytes + renderer.gc_external_bytes))));
    }
    if (tab.compositor.has_value())
        engine.append(MUST(String::formatted("{} ({})", plural(tab.compositor->layer_count, "Layer"sv, "Layers"sv), tab.compositor->uses_gpu_rasterization ? "GPU"sv : "CPU"sv)));
    if (tab.renderer.has_value()) {
        if (!tab.renderer->quirks_mode.is_empty())
            engine.append(tab.renderer->quirks_mode);
        if (!tab.renderer->character_encoding.is_empty())
            engine.append(tab.renderer->character_encoding);
    }
    add("Engine"sv, engine);

    Vector<String> viewport;
    if (tab.renderer.has_value() && !tab.renderer->viewport_css_size.is_empty()) {
        auto size = tab.renderer->viewport_css_size;
        // NB: A CSS pixel is the device pixel ratio times the zoom level in device pixels.
        auto scale = tab.device_pixel_ratio * tab.zoom_level;
        viewport.append(MUST(String::formatted("{}×{} CSS px ({}×{} dev · {:.1f}x DPR · {:.0f}% zoom)", size.width(), size.height(),
            static_cast<i64>((size.width() * scale) + 0.5), static_cast<i64>((size.height() * scale) + 0.5), tab.device_pixel_ratio, tab.zoom_level * 100)));
    }
    add("Viewport"sv, viewport);

    Vector<String> blocking;
    if (tab.blocked_request_count.has_value()) {
        auto count = *tab.blocked_request_count;
        // NB: The count is of requests, as in the address bar's tooltip. The kinds count the blocked list's distinct
        //     entries, which says so.
        if (count == 0) {
            blocking.append("Nothing blocked"_string);
        } else if (auto kinds = blocked_kinds_text(details.blocked_resources); kinds.has_value()) {
            blocking.append(MUST(String::formatted("{} (distinct sources: {})", nerd_blocked_requests_text(count), *kinds)));
        } else {
            blocking.append(nerd_blocked_requests_text(count));
        }
    }
    add("Blocking"sv, blocking);
    return rows;
}

// NB: This is the limit of ViewImplementation's blocked list, which stops growing once it holds this many entries.
static constexpr size_t maximum_blocked_resources_listed = 100;

String site_blocked_row_count_text(WebView::ContentBlockingSnapshot const& blocking, bool nerd_mode)
{
    if (!nerd_mode)
        return String::number(blocking.blocked_resources.size());
    auto requests = blocking.blocked_request_count;
    return MUST(String::formatted("{} {}", WebView::format_grouped_count(requests), requests == 1 ? "request"sv : "requests"sv));
}

String site_blocked_list_count_text(WebView::ContentBlockingSnapshot const& blocking, bool nerd_mode)
{
    auto distinct = blocking.blocked_resources.size();
    if (!nerd_mode)
        return String::number(distinct);
    // NB: Once the list is full, more distinct entries may have been blocked than it holds, which "≥" says.
    auto at_least = distinct >= maximum_blocked_resources_listed ? "≥"sv : ""sv;
    return MUST(String::formatted("{}{} distinct", at_least, WebView::format_grouped_count(distinct)));
}

Optional<String> site_technical_transfer_summary(WebView::TabNavigationStats const& navigation)
{
    Vector<String> parts;
    if (navigation.document_timing.has_value()) {
        auto segments = nerd_waterfall_segments(*navigation.document_timing);
        i64 end = 0;
        for (auto const& segment : segments)
            end = max(end, segment.start_microseconds + segment.duration_microseconds);
        if (!segments.is_empty())
            parts.append(MUST(String::formatted("{} total", milliseconds_text(end))));
        if (navigation.document_timing->encoded_body_size > 0)
            parts.append(MUST(String::formatted("{} document", WebView::format_performance_bytes(static_cast<u64>(navigation.document_timing->encoded_body_size)))));
    }
    // NB: Requests made before the collection started are not counted, which "≥" says.
    if (navigation.encoded_body_bytes > 0)
        parts.append(MUST(String::formatted("{}{} all responses", navigation.is_partial ? "≥"sv : ""sv, WebView::format_performance_bytes(navigation.encoded_body_bytes))));
    if (navigation.decoded_bytes.has_value())
        parts.append(MUST(String::formatted("{} decoded", WebView::format_performance_bytes(*navigation.decoded_bytes))));
    if (parts.is_empty())
        return {};
    return join(parts);
}

String site_technical_diagnostics_text(SiteTechnicalDetails const& details)
{
    StringBuilder builder;
    builder.append("Technical details\n"sv);
    for (auto const& row : site_technical_detail_rows(details))
        builder.appendff("{}: {}\n", row.label, row.value);
    if (details.tab.navigation.has_value()) {
        if (auto summary = site_technical_transfer_summary(*details.tab.navigation); summary.has_value())
            builder.appendff("Transfer: {}\n", *summary);
        if (details.tab.navigation->document_timing.has_value())
            builder.appendff("Timing: {}\n", nerd_waterfall_text_equivalent(nerd_waterfall_segments(*details.tab.navigation->document_timing)));
    }
    builder.append('\n');
    builder.append(nerd_tab_diagnostics_text(details.tab));
    return MUST(builder.to_string());
}

// Whether the Process row's PID may lead to the Task Manager, which lists every session's processes. The link goes by
// the child ID, which stays with the process for its life.
static Optional<u64> task_manager_child_id(TabNerdSnapshot const& tab)
{
    if (!tab.scope.has_value() || !nerd_scope_policy(tab.scope->kind).task_manager_links)
        return {};
    if (!tab.is_live() || !tab.pid.has_value())
        return {};
    return tab.child_id;
}

static QColor waterfall_phase_color(NerdWaterfallPhase phase, QColor const& background)
{
    auto theme = WebView::ColorTheme::Harbor;
    switch (phase) {
    case NerdWaterfallPhase::DNS:
        theme = WebView::ColorTheme::Lagoon;
        break;
    case NerdWaterfallPhase::TCP:
        theme = WebView::ColorTheme::Moss;
        break;
    case NerdWaterfallPhase::TLS:
        theme = WebView::ColorTheme::Lavender;
        break;
    case NerdWaterfallPhase::Waiting:
        theme = WebView::ColorTheme::Saffron;
        break;
    case NerdWaterfallPhase::Download:
        theme = WebView::ColorTheme::Harbor;
        break;
    }
    auto base = Theme::color_theme_base_color(theme).value_or(Theme::panel().muted);
    // NB: A segment is a mark, which WCAG AA holds to 3:1 against the panel.
    return Theme::with_minimum_contrast(base, background, MARK_CONTRAST);
}

static QFont technical_font(QFont font)
{
    font.setPixelSize(TECHNICAL_FONT_PIXEL_SIZE);
    font.setFeature(QFont::Tag("tnum"), 1);
    return font;
}

static QString color_style_sheet(QColor const& color)
{
    return QStringLiteral("color: %1; background: transparent;").arg(color.name(QColor::HexRgb));
}

// The document's response, as proportional segments of a 10 px bar. Its text equivalent is its accessible description
// and tooltip, and the legend under it.
class NerdWaterfallBar final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit NerdWaterfallBar(QWidget* parent)
        : QWidget(parent)
    {
        setFixedHeight(WATERFALL_HEIGHT);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAccessibleName("Timing waterfall");
    }

    void set_segments(Vector<NerdWaterfallSegment> segments)
    {
        if (segments == m_segments)
            return;
        m_segments = AK::move(segments);
        auto text = qstring_from_ak_string(nerd_waterfall_text_equivalent(m_segments));
        setAccessibleDescription(text);
        setToolTip(text);
        update();
    }

private:
    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        auto const& panel = Theme::panel();
        auto bounds = QRectF(rect());

        QPainterPath track;
        track.addRoundedRect(bounds, 2, 2);
        painter.setClipPath(track);
        painter.fillPath(track, panel.control);

        i64 end = 0;
        for (auto const& segment : m_segments)
            end = max(end, segment.start_microseconds + segment.duration_microseconds);
        if (end <= 0)
            return;
        auto scale = bounds.width() / static_cast<qreal>(end);
        for (auto const& segment : m_segments) {
            auto x = bounds.left() + (static_cast<qreal>(segment.start_microseconds) * scale);
            // NB: A phase too short to see still gets a sliver, so that no phase the legend names is missing.
            auto width = max<qreal>(1, static_cast<qreal>(segment.duration_microseconds) * scale);
            painter.fillRect(QRectF(x, bounds.top(), width, bounds.height()), waterfall_phase_color(segment.phase, panel.surface));
        }
    }

    Vector<NerdWaterfallSegment> m_segments;
};

// The Technical details section: a separator, the heading, the waterfall with its legend and the transfer line, and the
// key-value grid. Its rows only show and hide as what was measured changes. Each value has a fixed width and wraps, and
// a row never gets shorter while it describes the same document, so new samples move nothing but a row that needs
// another line.
class SiteTechnicalSection final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    SiteTechnicalSection(QWidget* parent, int top_margin)
        : QWidget(parent)
    {
        setAccessibleName("Technical details");
        // NB: The toolbar strip's chip moves the focus here.
        setFocusPolicy(Qt::TabFocus);

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addSpacing(top_margin);
        auto* separator = new QFrame(this);
        separator->setObjectName("LadybirdPopoverSeparator");
        separator->setFixedHeight(1);
        auto* separator_row = new QHBoxLayout;
        separator_row->setContentsMargins(10, 0, 10, 0);
        separator_row->addWidget(separator);
        layout->addLayout(separator_row);
        layout->addSpacing(8);

        auto* content = new QVBoxLayout;
        content->setContentsMargins(10, 0, 10, 0);
        content->setSpacing(0);
        auto* heading = new QLabel("Technical details", this);
        heading->setObjectName("LadybirdSiteSettingsHost");
        content->addWidget(heading);
        content->addSpacing(6);

        m_waterfall = new QWidget(this);
        auto* waterfall_layout = new QVBoxLayout(m_waterfall);
        waterfall_layout->setContentsMargins(0, 0, 0, 0);
        waterfall_layout->setSpacing(3);
        m_waterfall_bar = new NerdWaterfallBar(m_waterfall);
        waterfall_layout->addWidget(m_waterfall_bar);
        m_legend = new QLabel(m_waterfall);
        m_legend->setTextFormat(Qt::RichText);
        // NB: A document's timing stays as it is until the next navigation, so the legend may wrap.
        m_legend->setWordWrap(true);
        m_legend->setFixedWidth(TECHNICAL_TEXT_WIDTH);
        waterfall_layout->addWidget(m_legend);
        m_transfer = new QLabel(m_waterfall);
        m_transfer->setTextFormat(Qt::PlainText);
        waterfall_layout->addWidget(m_transfer);
        content->addWidget(m_waterfall);
        m_waterfall_spacing = new QWidget(this);
        m_waterfall_spacing->setFixedHeight(6);
        content->addWidget(m_waterfall_spacing);

        auto* grid = new QGridLayout;
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(TECHNICAL_COLUMN_SPACING);
        grid->setVerticalSpacing(TECHNICAL_ROW_SPACING);
        for (auto label : { "Protocol"sv, "TLS"sv, "Origin / ID"sv, "Process"sv, "Resources"sv, "Engine"sv, "Viewport"sv, "Blocking"sv }) {
            auto row_index = static_cast<int>(m_rows.size());
            auto* key = new QLabel(qstring_from_ak_string(label), this);
            key->setTextFormat(Qt::PlainText);
            key->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            auto* value = new QLabel(this);
            value->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            value->setWordWrap(true);
            if (label == "Process"sv) {
                value->setTextFormat(Qt::RichText);
                value->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
                QObject::connect(value, &QLabel::linkActivated, this, [this](QString const&) {
                    if (m_task_manager_child_id.has_value() && on_open_task_manager)
                        on_open_task_manager(*m_task_manager_child_id);
                });
            } else {
                value->setTextFormat(Qt::PlainText);
            }
            grid->addWidget(key, row_index, 0);
            grid->addWidget(value, row_index, 1);
            m_rows.append({ MUST(String::from_utf8(label)), key, value, {}, 0 });
        }
        grid->setColumnStretch(1, 1);
        content->addLayout(grid);
        layout->addLayout(content);

        update_style();
        hide();
    }

    Function<void(u64 child_id)> on_open_task_manager;

    void update_style()
    {
        auto const& panel = Theme::panel();
        auto font = technical_font(this->font());
        auto muted = Theme::with_minimum_contrast(panel.muted, panel.surface, TEXT_CONTRAST);
        int key_width = 0;
        for (auto const& row : m_rows)
            key_width = max(key_width, QFontMetrics(font).horizontalAdvance(row.key->text()));
        m_value_width = TECHNICAL_TEXT_WIDTH - key_width - TECHNICAL_COLUMN_SPACING;
        for (auto& row : m_rows) {
            row.key->setFont(font);
            row.key->setStyleSheet(color_style_sheet(muted));
            row.key->setFixedWidth(key_width);
            row.value->setFont(font);
            row.value->setFixedWidth(m_value_width);
            row.text.clear();
            row.height = 0;
        }
        for (auto* label : { m_legend, m_transfer }) {
            label->setFont(font);
            label->setStyleSheet(color_style_sheet(muted));
        }
        m_legend_text.clear();
        m_waterfall_bar->update();
        if (m_details.has_value())
            apply(*m_details);
    }

    // Returns whether the section's rows came or went, which changes its height.
    bool set_details(Optional<SiteTechnicalDetails> details)
    {
        auto was_visible = !isHidden();
        auto layout_before = layout_key();
        m_details = AK::move(details);
        if (!m_details.has_value()) {
            setVisible(false);
            m_task_manager_child_id.clear();
            // NB: The next figures are of another document, whose rows start at their own heights.
            for (auto& row : m_rows)
                row.height = 0;
            return was_visible;
        }
        apply(*m_details);
        setVisible(true);
        return !was_visible || layout_before != layout_key();
    }

private:
    struct Row {
        String label;
        QLabel* key { nullptr };
        QLabel* value { nullptr };
        // What the value shows, so that a sample that changes nothing changes nothing.
        QString text;
        // The most the value has needed, which it keeps so that it never shrinks back between samples.
        int height { 0 };
    };

    // What decides the section's height: which rows show, and what the waterfall shows under it.
    struct LayoutKey {
        u32 visible_rows { 0 };
        Vector<int> row_heights;
        bool waterfall { false };
        bool transfer { false };
        QString legend;

        bool operator==(LayoutKey const&) const = default;
    };
    LayoutKey layout_key() const
    {
        LayoutKey key;
        for (size_t i = 0; i < m_rows.size(); ++i) {
            if (!m_rows[i].value->isHidden())
                key.visible_rows |= 1u << i;
            key.row_heights.append(m_rows[i].height);
        }
        key.waterfall = !m_waterfall->isHidden();
        key.transfer = !m_transfer->isHidden();
        key.legend = m_legend_text;
        return key;
    }

    void apply(SiteTechnicalDetails const& details)
    {
        auto const& panel = Theme::panel();
        auto rows = site_technical_detail_rows(details);
        m_task_manager_child_id = task_manager_child_id(details.tab);

        for (auto& row : m_rows) {
            auto computed = rows.find_if([&](auto const& candidate) { return candidate.label == row.label; });
            if (computed == rows.end()) {
                row.key->setVisible(false);
                row.value->setVisible(false);
                row.text.clear();
                row.height = 0;
                continue;
            }
            auto full = qstring_from_ak_string(computed->value);
            auto spoken = QStringLiteral("%1: %2").arg(qstring_from_ak_string(row.label), full);
            auto color = panel.text;
            if (row.label == "Resources"sv && details.tab.pressure != WebView::PressureLevel::Normal) {
                color = nerd_pressure_color(details.tab.pressure, panel.surface, NerdInk::Text).value_or(panel.text);
                // NB: The color has a text equivalent for those who cannot tell it apart.
                spoken = QStringLiteral("%1. Pressure: %2").arg(spoken, qstring_from_ak_string(nerd_pressure_description(details.tab.pressure)));
            }

            QString shown = full;
            if (row.label == "Process"sv) {
                shown = full.toHtmlEscaped();
                if (m_task_manager_child_id.has_value()) {
                    auto pid = QStringLiteral("PID %1").arg(*details.tab.pid);
                    if (full.startsWith(pid)) {
                        auto link_color = Theme::with_minimum_contrast(panel.link, panel.surface, TEXT_CONTRAST);
                        shown = QStringLiteral("<a href=\"task-manager\" style=\"color: %1; text-decoration: none;\">%2</a>%3")
                                    .arg(link_color.name(QColor::HexRgb), pid.toHtmlEscaped(), full.mid(pid.size()).toHtmlEscaped());
                        spoken = QStringLiteral("%1. Activate to show the process in the Task Manager").arg(spoken);
                    }
                }
            }

            auto style = color_style_sheet(color);
            if (row.value->styleSheet() != style)
                row.value->setStyleSheet(style);
            if (row.text != shown) {
                row.text = shown;
                row.value->setText(shown);
            }
            if (auto needed = row.value->heightForWidth(m_value_width); needed > row.height) {
                row.height = needed;
                row.value->setFixedHeight(needed);
            }
            // NB: The figures are read on focus and hover, never announced as they change.
            if (row.value->toolTip() != spoken) {
                row.value->setToolTip(spoken);
                row.value->setAccessibleName(spoken);
            }
            row.key->setVisible(true);
            row.value->setVisible(true);
        }

        auto const* navigation = details.tab.navigation.has_value() ? &*details.tab.navigation : nullptr;
        Vector<NerdWaterfallSegment> segments;
        if (navigation && navigation->document_timing.has_value())
            segments = nerd_waterfall_segments(*navigation->document_timing);
        m_waterfall->setVisible(!segments.is_empty());
        m_waterfall_spacing->setVisible(!segments.is_empty());
        if (segments.is_empty()) {
            m_waterfall_bar->set_segments({});
            m_legend_text.clear();
            m_transfer->setVisible(false);
            return;
        }

        QStringList legend;
        for (auto const& segment : segments) {
            auto color = waterfall_phase_color(segment.phase, panel.surface);
            legend.append(QStringLiteral("<span style=\"color: %1;\">&#9632;</span>&nbsp;%2&nbsp;%3")
                    .arg(color.name(QColor::HexRgb), qstring_from_ak_string(nerd_waterfall_phase_label(segment.phase)), qstring_from_ak_string(milliseconds_text(segment.duration_microseconds)).toHtmlEscaped().replace(' ', QStringLiteral("&nbsp;"))));
        }
        auto legend_text = legend.join(QStringLiteral(" &nbsp; "));
        if (legend_text != m_legend_text) {
            m_legend_text = legend_text;
            m_legend->setText(legend_text);
        }
        m_waterfall_bar->set_segments(AK::move(segments));
        m_legend->setAccessibleName(m_waterfall_bar->accessibleDescription());

        auto transfer = navigation ? site_technical_transfer_summary(*navigation) : Optional<String> {};
        auto transfer_text = transfer.has_value() ? QFontMetrics(technical_font(font())).elidedText(qstring_from_ak_string(*transfer), Qt::ElideRight, TECHNICAL_TEXT_WIDTH) : QString {};
        if (m_transfer->text() != transfer_text) {
            m_transfer->setText(transfer_text);
            m_transfer->setToolTip(transfer.has_value() ? qstring_from_ak_string(*transfer) : QString {});
        }
        m_transfer->setVisible(transfer.has_value());
    }

    Vector<Row> m_rows;
    QWidget* m_waterfall { nullptr };
    QWidget* m_waterfall_spacing { nullptr };
    NerdWaterfallBar* m_waterfall_bar { nullptr };
    QLabel* m_legend { nullptr };
    QString m_legend_text;
    QLabel* m_transfer { nullptr };
    int m_value_width { TECHNICAL_TEXT_WIDTH };
    Optional<SiteTechnicalDetails> m_details;
    Optional<u64> m_task_manager_child_id;
};

static void add_separator(QWidget& parent, QVBoxLayout& layout, int top_margin, int bottom_margin)
{
    layout.addSpacing(top_margin);
    auto* separator = new QFrame(&parent);
    separator->setObjectName("LadybirdPopoverSeparator");
    separator->setFixedHeight(1);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(10, 0, 10, 0);
    row->addWidget(separator);
    layout.addLayout(row);
    layout.addSpacing(bottom_margin);
}

static QLabel* create_icon(QWidget& parent)
{
    auto* label = new QLabel(&parent);
    label->setFixedSize(16, 16);
    return label;
}

// A page's favicon for the heading of the popover, or a globe for a page without one.
static QPixmap heading_favicon_pixmap(QIcon const& favicon, qreal device_pixel_ratio)
{
    auto const& icon = favicon.isNull() ? create_chrome_icon(ChromeIcon::Globe, Theme::panel().muted) : favicon;
    return icon.pixmap(QSize(16, 16), device_pixel_ratio);
}

static QPushButton* create_link(QWidget& parent, QString const& text)
{
    auto* link = new QPushButton(text, &parent);
    link->setObjectName("LadybirdPopoverLink");
    link->setCursor(Qt::PointingHandCursor);
    // NB: The platform style lays out a push button by a frame of its own rather than by the button, which would
    //     make it overlap its neighbors.
    link->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    return link;
}

// The popover shows the site, and the settings that apply to it. Its content blocking leads on to what was blocked on
// the page, shown in place of the site until the popover goes back to it.
static QString autoplay_policy_name(Web::HTML::AutoplayPolicy policy)
{
    switch (policy) {
    case Web::HTML::AutoplayPolicy::AllowAudioAndVideo:
        return QStringLiteral("Allow");
    case Web::HTML::AutoplayPolicy::BlockAudio:
        return QStringLiteral("Block audio");
    case Web::HTML::AutoplayPolicy::BlockAudioAndVideo:
        return QStringLiteral("Block");
    }
    VERIFY_NOT_REACHED();
}

static QString permission_label(Web::Permissions::PermissionName name)
{
    switch (name) {
    case Web::Permissions::PermissionName::Geolocation:
        return QStringLiteral("Location");
    case Web::Permissions::PermissionName::Microphone:
        return QStringLiteral("Microphone");
    case Web::Permissions::PermissionName::Notifications:
        return QStringLiteral("Notifications");
    }
    VERIFY_NOT_REACHED();
}

static ChromeIcon permission_icon(Web::Permissions::PermissionName name)
{
    switch (name) {
    case Web::Permissions::PermissionName::Geolocation:
        return ChromeIcon::Location;
    case Web::Permissions::PermissionName::Microphone:
        return ChromeIcon::Microphone;
    case Web::Permissions::PermissionName::Notifications:
        return ChromeIcon::Notifications;
    }
    VERIFY_NOT_REACHED();
}

// The value a permission row shows for the site's decision; a site with none is asked.
static QString permission_decision_name(Optional<WebView::PermissionDecision> decision)
{
    if (!decision.has_value())
        return QStringLiteral("Ask");
    switch (*decision) {
    case WebView::PermissionDecision::Allow:
        return QStringLiteral("Allow");
    case WebView::PermissionDecision::AllowOnce:
        return QStringLiteral("Allow this time");
    case WebView::PermissionDecision::Block:
        return QStringLiteral("Block");
    }
    VERIFY_NOT_REACHED();
}

static QPushButton* create_value_button(QWidget& parent)
{
    auto* button = new QPushButton(&parent);
    button->setObjectName("LadybirdPopoverValueButton");
    button->setCursor(Qt::PointingHandCursor);
    button->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    // NB: The chevron follows the value.
    button->setLayoutDirection(Qt::RightToLeft);
    button->setIconSize({ 12, 12 });
    return button;
}

SiteSettingsPopover::SiteSettingsPopover(QWidget* parent, WebView::Settings& settings)
    : Popover(parent)
    , WebView::SettingsObserver(settings)
    , m_settings(settings)
{
    setAccessibleName("Site settings");
    card().setObjectName("LadybirdSiteSettingsPopover");
    card().setFixedWidth(POPOVER_WIDTH);

    auto* pages = new QVBoxLayout(&card());
    pages->setContentsMargins(0, 0, 0, 0);
    pages->setSpacing(0);

    // The site.
    m_site_page = new QWidget(&card());
    auto* layout = new QVBoxLayout(m_site_page);
    layout->setContentsMargins(6, 14, 6, 8);
    layout->setSpacing(0);

    auto* heading = new QHBoxLayout;
    heading->setContentsMargins(10, 0, 10, 0);
    heading->setSpacing(10);
    m_favicon = new QLabel(m_site_page);
    m_favicon->setFixedSize(28, 28);
    m_favicon->setAlignment(Qt::AlignCenter);
    m_favicon->setObjectName("LadybirdSiteSettingsFavicon");
    heading->addWidget(m_favicon);
    auto* heading_text = new QVBoxLayout;
    heading_text->setSpacing(2);
    m_host_label = new QLabel(m_site_page);
    m_host_label->setObjectName("LadybirdSiteSettingsHost");
    m_host_label->setTextFormat(Qt::PlainText);
    heading_text->addWidget(m_host_label);
    m_security_label = new QLabel(m_site_page);
    m_security_label->setObjectName("LadybirdSiteSettingsSecurity");
    m_security_label->setTextFormat(Qt::PlainText);
    heading_text->addWidget(m_security_label);
    heading->addLayout(heading_text, 1);
    layout->addLayout(heading);

    add_separator(*m_site_page, *layout, 12, 6);

    // The permissions the user decided for the site, or the page asked for. The rows are made for each site shown.
    m_permission_rows = new QWidget(m_site_page);
    auto* permission_rows_layout = new QVBoxLayout(m_permission_rows);
    permission_rows_layout->setContentsMargins(0, 0, 0, 0);
    permission_rows_layout->setSpacing(0);
    layout->addWidget(m_permission_rows);

    // Whether media may play on its own.
    auto* autoplay_row = new QHBoxLayout;
    autoplay_row->setContentsMargins(10, 0, 10, 0);
    autoplay_row->setSpacing(10);
    m_autoplay_icon = create_icon(*m_site_page);
    autoplay_row->addWidget(m_autoplay_icon);
    auto* autoplay_label = new QLabel("Autoplay", m_site_page);
    autoplay_label->setFixedHeight(ROW_HEIGHT);
    autoplay_row->addWidget(autoplay_label, 1);
    m_autoplay_button = create_value_button(*m_site_page);
    QObject::connect(m_autoplay_button, &QPushButton::clicked, this, [this] {
        auto const& autoplay = m_settings.autoplay_settings();
        auto site_policy = autoplay.site_filters.get(m_origin);
        QMenu menu(this);

        for (auto policy : { Web::HTML::AutoplayPolicy::AllowAudioAndVideo, Web::HTML::AutoplayPolicy::BlockAudio, Web::HTML::AutoplayPolicy::BlockAudioAndVideo }) {
            auto* action = menu.addAction(autoplay_policy_name(policy));
            action->setData(static_cast<int>(policy));
            action->setCheckable(true);
            action->setChecked(site_policy == policy);
        }

        auto* use_default = menu.addAction(qformatted("Default ({})", autoplay_policy_name(autoplay.policy)));
        use_default->setCheckable(true);
        use_default->setChecked(!site_policy.has_value());

        auto* chosen = menu.exec(m_autoplay_button->mapToGlobal(QPoint(0, m_autoplay_button->height())));
        if (chosen == use_default)
            m_settings.remove_autoplay_site_filter(m_origin);
        else if (chosen)
            m_settings.add_autoplay_site_filter(m_origin, static_cast<Web::HTML::AutoplayPolicy>(chosen->data().toInt()));

        update_autoplay();
    });
    autoplay_row->addWidget(m_autoplay_button);
    layout->addLayout(autoplay_row);

    add_separator(*m_site_page, *layout, 6, 6);

    // Whether pages on the site are darkened, overriding the default for every site.
    auto* force_dark_row = new QHBoxLayout;
    force_dark_row->setContentsMargins(10, 0, 10, 0);
    force_dark_row->setSpacing(10);
    m_force_dark_icon = create_icon(*m_site_page);
    force_dark_row->addWidget(m_force_dark_icon);
    auto* force_dark_label = new QLabel("Force dark mode", m_site_page);
    force_dark_label->setFixedHeight(ROW_HEIGHT);
    force_dark_row->addWidget(force_dark_label, 1);
    m_force_dark_switch = new PopoverSwitch(m_site_page);
    m_force_dark_switch->setAccessibleName("Force dark mode on this site");
    QObject::connect(m_force_dark_switch, &QCheckBox::toggled, this, [this](bool enabled) {
        if (!m_is_private && !m_host.is_empty())
            m_settings.set_force_dark_for_host(m_host, enabled);
    });
    force_dark_row->addWidget(m_force_dark_switch);
    layout->addLayout(force_dark_row);

    // Whether content blocking is on for the site, and what it blocked on the page.
    auto* blocking_row = new QHBoxLayout;
    blocking_row->setContentsMargins(10, 0, 10, 0);
    blocking_row->setSpacing(10);
    m_content_blocking_icon = create_icon(*m_site_page);
    blocking_row->addWidget(m_content_blocking_icon);
    auto* blocking_label = new QLabel("Content blocking", m_site_page);
    blocking_label->setFixedHeight(ROW_HEIGHT);
    blocking_row->addWidget(blocking_label, 1);
    m_content_blocking_switch = new PopoverSwitch(m_site_page);
    m_content_blocking_switch->setAccessibleName("Content blocking on this site");
    QObject::connect(m_content_blocking_switch, &QCheckBox::toggled, this, [this](bool enabled) {
        if (on_content_blocking_toggle)
            on_content_blocking_toggle(enabled);
    });
    blocking_row->addWidget(m_content_blocking_switch);
    layout->addLayout(blocking_row);

    m_blocked_row = new QPushButton(m_site_page);
    m_blocked_row->setObjectName("LadybirdPopoverRow");
    m_blocked_row->setAccessibleName("Blocked on this page");
    m_blocked_row->setFixedHeight(ROW_HEIGHT);
    m_blocked_row->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    auto* blocked_row_layout = new QHBoxLayout(m_blocked_row);
    blocked_row_layout->setContentsMargins(10, 0, 10, 0);
    blocked_row_layout->setSpacing(10);
    // NB: A box layout puts no spacing after a spacer, so this spacer covers the icon and its spacing in the rows above.
    blocked_row_layout->addSpacing(26);
    auto* blocked_label = new QLabel("Blocked on this page", m_blocked_row);
    blocked_label->setAttribute(Qt::WA_TransparentForMouseEvents);
    blocked_row_layout->addWidget(blocked_label, 1);
    m_blocked_count = new QLabel(m_blocked_row);
    m_blocked_count->setObjectName("LadybirdSiteSettingsDetail");
    m_blocked_count->setAttribute(Qt::WA_TransparentForMouseEvents);
    blocked_row_layout->addWidget(m_blocked_count);
    m_blocked_row_chevron = new QLabel(m_blocked_row);
    m_blocked_row_chevron->setFixedSize(12, 12);
    m_blocked_row_chevron->setAttribute(Qt::WA_TransparentForMouseEvents);
    blocked_row_layout->addWidget(m_blocked_row_chevron);
    QObject::connect(m_blocked_row, &QPushButton::clicked, this, [this] { show_blocked_resources(true); });
    layout->addWidget(m_blocked_row);

    // What Nerd Mode measured of the page, above the footer.
    m_site_technical = new SiteTechnicalSection(m_site_page, 6);
    m_site_technical->on_open_task_manager = [this](u64 child_id) {
        close();
        if (on_open_task_manager)
            on_open_task_manager(child_id);
    };
    layout->addWidget(m_site_technical);

    add_separator(*m_site_page, *layout, 6, 2);

    auto* links = new QHBoxLayout;
    links->setContentsMargins(4, 0, 4, 0);
    // What can be set for the site is reset to the defaults.
    m_reset_permissions_link = create_link(*m_site_page, "Reset permissions");
    QObject::connect(m_reset_permissions_link, &QPushButton::clicked, this, [this] {
        m_settings.remove_autoplay_site_filter(m_origin);
        if (!m_is_private)
            m_settings.reset_host_setting(WebView::HostSetting::ForceDark, m_host);
        update_autoplay();
        if (on_reset_permissions)
            on_reset_permissions();
    });
    links->addWidget(m_reset_permissions_link);
    links->addStretch(1);
    m_copy_diagnostics_link = create_link(*m_site_page, "Copy diagnostics");
    m_copy_diagnostics_link->hide();
    QObject::connect(m_copy_diagnostics_link, &QPushButton::clicked, this, [this] { copy_diagnostics(); });
    links->addWidget(m_copy_diagnostics_link);
    auto* site_settings_link = create_link(*m_site_page, "All site settings");
    QObject::connect(site_settings_link, &QPushButton::clicked, this, [this] {
        close();
        if (on_open_all_site_settings)
            on_open_all_site_settings();
    });
    links->addWidget(site_settings_link);
    layout->addLayout(links);
    pages->addWidget(m_site_page);

    // What was blocked on the page.
    m_blocked_page = new QWidget(&card());
    auto* blocked_layout = new QVBoxLayout(m_blocked_page);
    blocked_layout->setContentsMargins(6, 8, 6, 8);
    blocked_layout->setSpacing(0);

    auto* blocked_heading = new QHBoxLayout;
    blocked_heading->setContentsMargins(4, 0, 10, 0);
    blocked_heading->setSpacing(4);
    m_back_button = new QToolButton(m_blocked_page);
    m_back_button->setObjectName("LadybirdPopoverIconButton");
    m_back_button->setAccessibleName("Back to site settings");
    m_back_button->setFixedSize(28, 28);
    m_back_button->setIconSize({ 14, 14 });
    QObject::connect(m_back_button, &QToolButton::clicked, this, [this] { show_blocked_resources(false); });
    blocked_heading->addWidget(m_back_button);
    auto* blocked_title = new QLabel("Blocked on this page", m_blocked_page);
    blocked_title->setObjectName("LadybirdSiteSettingsHost");
    blocked_title->setFixedHeight(32);
    blocked_heading->addWidget(blocked_title, 1);
    m_blocked_page_count = new QLabel(m_blocked_page);
    m_blocked_page_count->setObjectName("LadybirdSiteSettingsDetail");
    blocked_heading->addWidget(m_blocked_page_count);
    blocked_layout->addLayout(blocked_heading);
    blocked_layout->addSpacing(6);

    add_separator(*m_blocked_page, *blocked_layout, 0, 6);

    m_blocked_list = new QVBoxLayout;
    m_blocked_list->setContentsMargins(10, 0, 10, 0);
    m_blocked_list->setSpacing(0);
    blocked_layout->addLayout(m_blocked_list);

    add_separator(*m_blocked_page, *blocked_layout, 8, 6);

    auto* blocked_links = new QHBoxLayout;
    blocked_links->setContentsMargins(4, 2, 4, 0);
    auto* report_link = create_link(*m_blocked_page, "Report a broken site");
    QObject::connect(report_link, &QPushButton::clicked, this, [this] {
        close();
        if (on_report_broken_site)
            on_report_broken_site();
    });
    blocked_links->addWidget(report_link);
    blocked_links->addStretch(1);
    auto* filter_lists_link = create_link(*m_blocked_page, "Filter lists");
    QObject::connect(filter_lists_link, &QPushButton::clicked, this, [this] {
        close();
        if (on_open_filter_lists)
            on_open_filter_lists();
    });
    blocked_links->addWidget(filter_lists_link);
    blocked_layout->addLayout(blocked_links);
    pages->addWidget(m_blocked_page);
    m_blocked_page->hide();

    // A page that is not from a website.
    m_no_site_page = new QWidget(&card());
    auto* no_site_layout = new QVBoxLayout(m_no_site_page);
    no_site_layout->setContentsMargins(6, 14, 6, 8);
    no_site_layout->setSpacing(0);

    auto* no_site_heading = new QHBoxLayout;
    no_site_heading->setContentsMargins(10, 0, 10, 0);
    no_site_heading->setSpacing(10);
    m_no_site_favicon = new QLabel(m_no_site_page);
    m_no_site_favicon->setFixedSize(28, 28);
    m_no_site_favicon->setAlignment(Qt::AlignCenter);
    m_no_site_favicon->setObjectName("LadybirdSiteSettingsFavicon");
    no_site_heading->addWidget(m_no_site_favicon, 0, Qt::AlignTop);
    auto* no_site_text = new QVBoxLayout;
    no_site_text->setSpacing(2);
    m_no_site_title = new QLabel(m_no_site_page);
    m_no_site_title->setObjectName("LadybirdSiteSettingsHost");
    m_no_site_title->setTextFormat(Qt::PlainText);
    no_site_text->addWidget(m_no_site_title);
    m_no_site_explanation = new QLabel(m_no_site_page);
    m_no_site_explanation->setObjectName("LadybirdSiteSettingsDetail");
    m_no_site_explanation->setTextFormat(Qt::PlainText);
    m_no_site_explanation->setWordWrap(true);
    no_site_text->addWidget(m_no_site_explanation);
    no_site_heading->addLayout(no_site_text, 1);
    no_site_layout->addLayout(no_site_heading);

    // A page that is not from a website has no settings, but Nerd Mode still shows what was measured of it.
    m_no_site_technical = new SiteTechnicalSection(m_no_site_page, 12);
    m_no_site_technical->on_open_task_manager = [this](u64 child_id) {
        close();
        if (on_open_task_manager)
            on_open_task_manager(child_id);
    };
    no_site_layout->addWidget(m_no_site_technical);

    add_separator(*m_no_site_page, *no_site_layout, 12, 2);

    auto* no_site_links = new QHBoxLayout;
    no_site_links->setContentsMargins(4, 0, 4, 0);
    m_no_site_copy_diagnostics_link = create_link(*m_no_site_page, "Copy diagnostics");
    m_no_site_copy_diagnostics_link->hide();
    QObject::connect(m_no_site_copy_diagnostics_link, &QPushButton::clicked, this, [this] { copy_diagnostics(); });
    no_site_links->addWidget(m_no_site_copy_diagnostics_link);
    no_site_links->addStretch(1);
    auto* no_site_settings_link = create_link(*m_no_site_page, "All site settings");
    QObject::connect(no_site_settings_link, &QPushButton::clicked, this, [this] {
        close();
        if (on_open_all_site_settings)
            on_open_all_site_settings();
    });
    no_site_links->addWidget(no_site_settings_link);
    no_site_layout->addLayout(no_site_links);
    pages->addWidget(m_no_site_page);
    m_no_site_page->hide();

    update_icons();
}

void SiteSettingsPopover::set_site(Site site)
{
    m_origin = site.origin.serialize();
    m_host = AK::move(site.host_for_settings);
    m_is_private = site.is_private;
    content_settings_changed();
    m_host_label->setText(qstring_from_ak_string(site.origin.host().serialize()));
    // A secure connection is the norm, so only an insecure one is mentioned.
    m_security_label->setText("Connection is not secure");
    m_security_label->setVisible(site.origin.scheme() != "https"sv);

    m_favicon->setPixmap(heading_favicon_pixmap(site.favicon, devicePixelRatioF()));

    set_permissions(site.permissions);
    update_autoplay();
    m_no_site_page->hide();
    show_blocked_resources(false);
    set_content_blocking(site.content_blocking);
    // NB: The section describes the document the popover was opened for, which a site's popover knows by its origin.
    m_bound_document_url = {};
    set_technical_details(AK::move(site.technical));
}

void SiteSettingsPopover::set_page_without_site(QString const& title, QString const& explanation, QIcon const& favicon)
{
    // NB: A long title, such as the path of a file or one a sandboxed page chose, would widen the text past the card,
    //     so it is cut short. The style sheet sets the title's font once it is polished.
    m_no_site_title->ensurePolished();
    m_no_site_title->setText(m_no_site_title->fontMetrics().elidedText(title, Qt::ElideRight, NO_SITE_TITLE_WIDTH));
    m_no_site_explanation->setText(explanation);
    m_no_site_favicon->setPixmap(heading_favicon_pixmap(favicon, devicePixelRatioF()));

    // NB: The page shown before is hidden first, so that the popover never has to fit two pages at once.
    m_site_page->hide();
    m_blocked_page->hide();
    m_no_site_page->show();
    // NB: A page without a site has no origin to bind the section to, so it is bound to the page's URL.
    if (m_tab) {
        auto url = m_tab->url();
        url.set_fragment({});
        m_bound_document_url = AK::move(url);
    }
    set_technical_details({});
    fit_to_page();
}

// A permission the user never decided and the page never asked for has no row.
void SiteSettingsPopover::set_permissions(Vector<WebView::SitePermissionRow> const& permissions)
{
    // The rows go once the event loop is back: a change made from a row's menu arrives from a button in that row.
    auto* rows_layout = m_permission_rows->layout();
    while (auto* item = rows_layout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    m_permissions.clear();
    m_has_decided_permissions = false;

    for (auto const& permission : permissions) {
        if (!permission.decision.has_value() && !permission.requested_by_page)
            continue;
        m_has_decided_permissions |= permission.decision.has_value();

        auto* row = new QWidget(m_permission_rows);
        auto* row_layout = new QHBoxLayout(row);
        row_layout->setContentsMargins(10, 0, 10, 0);
        row_layout->setSpacing(10);
        auto* icon = create_icon(*row);
        row_layout->addWidget(icon);
        auto* label = new QLabel(permission_label(permission.name), row);
        label->setFixedHeight(ROW_HEIGHT);
        row_layout->addWidget(label, 1);
        auto* button = create_value_button(*row);
        button->setObjectName(QStringLiteral("LadybirdSiteSettingsPermission-%1").arg(qstring_from_ak_string(Web::Permissions::to_string(permission.name))));
        button->setText(permission_decision_name(permission.decision));
        QObject::connect(button, &QPushButton::clicked, this, [this, button, name = permission.name, decision = permission.decision, one_time_grant_is_live = permission.one_time_grant_is_live] {
            QMenu menu(this);
            Vector<QAction*> actions;
            Vector<Optional<WebView::PermissionDecision>> choices;
            auto add_choice = [&](QString const& text, Optional<WebView::PermissionDecision> choice) {
                auto* action = menu.addAction(text);
                action->setCheckable(true);
                action->setChecked(choice == decision);
                actions.append(action);
                choices.append(choice);
            };
            add_choice("Allow", WebView::PermissionDecision::Allow);
            // A one-time grant can be kept while it lasts, but not given from here.
            if (one_time_grant_is_live)
                add_choice("Allow this time", WebView::PermissionDecision::AllowOnce);
            add_choice("Ask", {});
            add_choice("Block", WebView::PermissionDecision::Block);
            auto* chosen = menu.exec(button->mapToGlobal(QPoint(0, button->height())));
            if (auto index = actions.find_first_index(chosen); index.has_value() && on_permission_change)
                on_permission_change(name, choices[*index]);
        });
        row_layout->addWidget(button);
        rows_layout->addWidget(row);
        m_permissions.append({ .name = permission.name, .icon = icon, .button = button });
    }

    m_permission_rows->setVisible(!m_permissions.is_empty());
    update_icons();
    update_reset_link();
    fit_to_page();
}

void SiteSettingsPopover::set_content_blocking(WebView::ContentBlockingSnapshot const& blocking)
{
    QSignalBlocker blocker(m_content_blocking_switch);
    m_content_blocking_switch->setChecked(blocking.enabled());
    m_content_blocking_switch->setEnabled(blocking.can_toggle());

    // What was blocked is only listed while content blocking is on.
    m_content_blocking = blocking;
    update_blocked_count();
    m_blocked_row->setVisible(blocking.enabled());
    if (!blocking.enabled())
        show_blocked_resources(false);

    while (auto* item = m_blocked_list->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    if (blocking.blocked_resources.is_empty()) {
        auto* empty = new QLabel("Nothing has been blocked on this page.", m_blocked_page);
        empty->setObjectName("LadybirdSiteSettingsDetail");
        empty->setFixedHeight(BLOCKED_RESOURCE_ROW_HEIGHT);
        m_blocked_list->addWidget(empty);
    }
    for (auto const& resource : blocking.blocked_resources) {
        auto* row = new QWidget(m_blocked_page);
        row->setFixedHeight(BLOCKED_RESOURCE_ROW_HEIGHT);
        auto* row_layout = new QHBoxLayout(row);
        row_layout->setContentsMargins(0, 0, 0, 0);
        row_layout->setSpacing(10);
        auto* host = new QLabel(row);
        host->setTextFormat(Qt::PlainText);
        host->setText(host->fontMetrics().elidedText(qstring_from_ak_string(resource.host), Qt::ElideRight, POPOVER_WIDTH - 120));
        row_layout->addWidget(host, 1);
        auto* kind = new QLabel(qstring_from_ak_string(resource.kind), row);
        kind->setObjectName("LadybirdSiteSettingsDetail");
        row_layout->addWidget(kind);
        m_blocked_list->addWidget(row);
    }
    fit_to_page();
}

void SiteSettingsPopover::update_blocked_count()
{
    auto nerd_mode = m_settings.nerd_mode();
    m_blocked_count->setText(qstring_from_ak_string(site_blocked_row_count_text(m_content_blocking, nerd_mode)));
    m_blocked_page_count->setText(qstring_from_ak_string(site_blocked_list_count_text(m_content_blocking, nerd_mode)));
    // NB: The row has room for one figure, so its tooltip gives both, in the address bar tooltip's words.
    m_blocked_row->setToolTip(nerd_mode
            // NB: qformatted() takes ASCII literals only, so the separator is formatted into a String first.
            ? qstring_from_ak_string(MUST(String::formatted("{} · {}", nerd_blocked_requests_text(m_content_blocking.blocked_request_count), site_blocked_list_count_text(m_content_blocking, true))))
            : QString {});
}

void SiteSettingsPopover::show_blocked_resources(bool show)
{
    // NB: The page shown before is hidden first, so that the popover never has to fit both pages at once.
    (show ? m_site_page : m_blocked_page)->hide();
    (show ? m_blocked_page : m_site_page)->show();
    fit_to_page();
}

void SiteSettingsPopover::fit_to_page()
{
    // NB: The page's and the card's layouts take in a row that shows or hides only once they are activated, so they are
    //     activated before the popover's own, which would otherwise keep the card at its old height. The Technical
    //     details section is a widget of its own on its page, whose rows come and go the same way.
    for (auto* section : { m_site_technical, m_no_site_technical }) {
        if (!section->isHidden())
            section->layout()->activate();
    }
    for (auto* page : { m_site_page, m_blocked_page, m_no_site_page }) {
        if (!page->isHidden())
            page->layout()->activate();
    }
    card().layout()->activate();
    layout()->activate();
    adjustSize();
}

void SiteSettingsPopover::content_settings_changed()
{
    QSignalBlocker blocker(m_force_dark_switch);
    m_force_dark_switch->setChecked(m_settings.force_dark_for_host(m_host));
    m_force_dark_switch->setEnabled(!m_is_private && !m_host.is_empty());
    update_reset_link();
}

void SiteSettingsPopover::update_autoplay()
{
    auto const& autoplay = m_settings.autoplay_settings();
    auto name = autoplay_policy_name(autoplay.site_filters.get(m_origin).value_or(autoplay.policy));
    m_autoplay_button->setText(name);
    m_autoplay_button->setIcon(create_chrome_icon(ChromeIcon::ChevronDown, Theme::panel().muted));
    update_reset_link();
}

// There is something to reset once the site has a decision of its own.
void SiteSettingsPopover::update_reset_link()
{
    if (!m_reset_permissions_link)
        return;
    auto const& autoplay = m_settings.autoplay_settings();
    auto has_force_dark_choice = !m_is_private && m_settings.content_settings().force_dark_per_host.contains(m_host);
    m_reset_permissions_link->setEnabled(m_has_decided_permissions || autoplay.site_filters.contains(m_origin) || has_force_dark_choice);
}

void SiteSettingsPopover::update_chrome_style(QPalette const& palette)
{
    setPalette(palette);
    setStyleSheet(ChromeStyle::site_settings_popover_style_sheet(palette));
    // NB: The popover is kept for its tab, so its icons are drawn again in the colors of the current theme.
    update_icons();
    // NB: The section's colors are checked against the panel of the current theme.
    m_site_technical->update_style();
    m_no_site_technical->update_style();
}

SiteSettingsPopover::~SiteSettingsPopover() = default;

SiteTechnicalSection* SiteSettingsPopover::visible_technical_section() const
{
    return m_no_site_page->isHidden() ? m_site_technical : m_no_site_technical;
}

void SiteSettingsPopover::set_technical_details(Optional<SiteTechnicalDetails> details)
{
    if (!m_settings.nerd_mode())
        details.clear();
    m_technical = AK::move(details);

    auto* shown = visible_technical_section();
    auto* other = shown == m_site_technical ? m_no_site_technical : m_site_technical;
    auto layout_changed = other->set_details({});
    layout_changed |= shown->set_details(m_technical);

    for (auto* link : { m_copy_diagnostics_link, m_no_site_copy_diagnostics_link }) {
        auto visible = m_technical.has_value();
        if (link->isHidden() == visible) {
            link->setVisible(visible);
            layout_changed = true;
        }
    }
    if (layout_changed)
        fit_to_page();
}

void SiteSettingsPopover::show_technical_details()
{
    if (m_no_site_page->isHidden() && !m_blocked_page->isHidden())
        show_blocked_resources(false);
    if (auto* section = visible_technical_section(); section && !section->isHidden())
        section->setFocus(Qt::OtherFocusReason);
}

bool SiteSettingsPopover::is_showing_technical_details() const
{
    auto* section = visible_technical_section();
    return section && !section->isHidden() && !section->parentWidget()->isHidden();
}

Optional<SiteTechnicalDetails> SiteSettingsPopover::technical_details_for(Tab const& tab, WebView::Settings const& settings)
{
    if (!settings.nerd_mode())
        return {};

    SiteTechnicalDetails details;
    details.tab = NerdTelemetry::snapshot_for(tab);
    details.process_policy = settings.tab_settings().tab_processes;
    // NB: Tab::view() asserts on a tab that has not loaded, and nothing here may load one.
    if (tab.is_loaded()) {
        auto origin = tab.view().permission_origin();
        if (!origin.is_opaque() && origin.scheme().has_value()) {
            auto const& scheme = *origin.scheme();
            auto host = origin.host().serialize();
            if (auto port = origin.port().has_value() ? origin.port() : URL::default_port_for_scheme(scheme); port.has_value())
                details.origin = MUST(String::formatted("{}://{}:{}", scheme, host, *port));
            else
                details.origin = MUST(String::formatted("{}://{}", scheme, host));
        }
        if (auto blocking = tab.view().content_blocking_snapshot(); blocking.enabled())
            details.blocked_resources = AK::move(blocking.blocked_resources);
    }
    return details;
}

void SiteSettingsPopover::bind_to_tab(Tab& tab)
{
    if (m_tab == &tab)
        return;
    m_tab = &tab;
    m_nerd_interest = NerdTelemetry::the().register_tab_interest(tab, TECHNICAL_DEMAND);
    update_nerd_interest();
    // NB: The window's surfaces hear of its tabs' samples once a tick, which the open popover refreshes from.
    QObject::connect(&NerdTelemetry::the(), &NerdTelemetry::nerd_stats_changed, this, [this](BrowserWindow* window) {
        if (!m_tab || !isVisible() || static_cast<QWidget*>(window) != m_tab->window())
            return;
        refresh_technical_details();
    });
}

void SiteSettingsPopover::tab_did_commit_navigation()
{
    // NB: What the section showed was of the document the tab left. The new one's samples come with the next tick.
    set_technical_details({});
}

void SiteSettingsPopover::refresh_technical_details()
{
    if (!m_tab || !isVisible())
        return;
    auto details = technical_details_for(*m_tab, m_settings);
    // NB: The section only ever shows the document the popover was opened for. Once the tab is on another, it shows
    //     nothing rather than another page's figures under this one's heading.
    if (details.has_value()) {
        if (m_no_site_page->isHidden()) {
            if (!m_tab->is_loaded() || m_tab->view().permission_origin().serialize() != m_origin)
                details.clear();
        } else {
            auto url = m_tab->url();
            url.set_fragment({});
            if (!m_bound_document_url.has_value() || url != *m_bound_document_url)
                details.clear();
        }
    }
    set_technical_details(AK::move(details));
}

void SiteSettingsPopover::update_nerd_interest()
{
    // NB: The tab stays visible once the popover closes, so the popover says itself that it no longer shows anything.
    m_nerd_interest.set_active(isVisible() && m_settings.nerd_mode());
}

void SiteSettingsPopover::nerd_mode_changed()
{
    update_nerd_interest();
    update_blocked_count();
    fit_to_page();
    if (!m_settings.nerd_mode())
        set_technical_details({});
    else
        refresh_technical_details();
}

void SiteSettingsPopover::showEvent(QShowEvent* event)
{
    Popover::showEvent(event);
    update_nerd_interest();
}

void SiteSettingsPopover::hideEvent(QHideEvent* event)
{
    Popover::hideEvent(event);
    update_nerd_interest();
}

void SiteSettingsPopover::copy_diagnostics()
{
    if (!m_technical.has_value())
        return;
    QGuiApplication::clipboard()->setText(qstring_from_ak_string(site_technical_diagnostics_text(*m_technical)));
}

void SiteSettingsPopover::update_icons()
{
    auto const& panel = Theme::panel();
    for (auto& permission : m_permissions) {
        permission.icon->setPixmap(create_chrome_icon(permission_icon(permission.name), panel.body).pixmap(QSize(16, 16), devicePixelRatioF()));
        permission.button->setIcon(create_chrome_icon(ChromeIcon::ChevronDown, panel.muted));
    }
    m_autoplay_icon->setPixmap(create_chrome_icon(ChromeIcon::Volume, panel.body).pixmap(QSize(16, 16), devicePixelRatioF()));
    m_force_dark_icon->setPixmap(create_chrome_icon(ChromeIcon::Moon, panel.body).pixmap(QSize(16, 16), devicePixelRatioF()));
    m_content_blocking_icon->setPixmap(create_chrome_icon(ChromeIcon::ContentBlocking, panel.body).pixmap(QSize(16, 16), devicePixelRatioF()));
    m_blocked_row_chevron->setPixmap(create_chrome_icon(ChromeIcon::Forward, panel.muted).pixmap(QSize(12, 12), devicePixelRatioF()));
    m_back_button->setIcon(create_chrome_icon(ChromeIcon::Back, panel.body));
}

}
