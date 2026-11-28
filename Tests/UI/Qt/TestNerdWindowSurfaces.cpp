/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ScopeGuard.h>
#include <LibTest/TestCase.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/Motion.h>
#include <UI/Qt/NerdOverlayPill.h>
#include <UI/Qt/NerdWindowPresentation.h>
#include <UI/Qt/PerformanceMonitorWidget.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Theme.h>

#include <QAbstractButton>
#include <QApplication>
#include <QElapsedTimer>
#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QWidget>

using namespace Ladybird;
using WebView::NerdStatsDemand;

// NerdMode.md §5.2, §5.3 and §5.7: the telemetry strip, the pane bars, the find bar's latency, the resize readout and
// the picture-in-picture pill.

static TabNerdSnapshot live_tab()
{
    TabNerdSnapshot snapshot;
    snapshot.title = "Example"_string;
    snapshot.url = "https://example.com/"_string;
    snapshot.scope = NerdScope::from(WebView::IsPrivate::No, ""sv);
    snapshot.lifecycle = NerdTabLifecycle::Loaded;
    snapshot.is_visible = true;
    snapshot.pid = 41202;
    snapshot.child_id = 7;
    snapshot.memory_limit_bytes = 4'000'000'000;
    snapshot.device_pixel_ratio = 2;

    WebView::TabPerformanceStats performance;
    performance.memory_bytes = 64'200'000;
    performance.peak_memory_bytes = 81'000'000;
    performance.most_constrained_process_memory_bytes = 64'200'000;
    performance.cpu_percent = 3.4;
    performance.frames_per_second = 60;
    performance.download_bytes_per_second = 12'400;
    performance.upload_bytes_per_second = 1'100;
    performance.cpu_history = { 1, 3, 2, 4 };
    snapshot.performance = performance;

    WebView::TabNavigationStats navigation;
    navigation.http_status_code = 200;
    navigation.http_protocol = "h2"_string;
    navigation.cache_state = Requests::CacheState::NotCached;
    navigation.load_event_ms = 412;
    navigation.total_requests = 38;
    snapshot.navigation = navigation;

    WebView::RendererNerdStats renderer;
    renderer.dom_node_count = 1842;
    renderer.gc_live_cell_bytes = 18'000'000;
    renderer.gc_external_bytes = 400'000;
    snapshot.renderer = renderer;

    Compositing::CompositorFrameStats compositor;
    compositor.layer_count = 7;
    compositor.uses_gpu_rasterization = true;
    snapshot.compositor = compositor;
    return snapshot;
}

static WebView::BrowserTelemetrySnapshot whole_browser()
{
    WebView::BrowserTelemetrySnapshot snapshot;
    snapshot.total_memory_bytes = 1'120'000'000;
    snapshot.total_cpu_percent = 12.2;
    snapshot.total_process_count = 14;
    snapshot.by_process_type.append({ .type = WebView::ProcessType::WebContent, .count = 6, .memory_bytes = 612'000'000, .cpu_percent = 8 });
    return snapshot;
}

static NerdStripInput strip_input(NerdScopeKind scope = NerdScopeKind::Default)
{
    NerdStripInput input;
    input.tab = live_tab();
    input.scope = scope;
    input.browser = scoped_browser_telemetry(whole_browser(), scope);
    input.inventory = { .total = 3, .loaded = 2, .deferred = 0, .discarded = 1 };
    input.display_refresh_rate = 120;
    return input;
}

static Optional<NerdStripSegment> segment_of(Vector<NerdStripSegment> const& segments, NerdStripSegmentID id)
{
    for (auto const& segment : segments) {
        if (segment.id == id)
            return segment;
    }
    return {};
}

static Vector<NerdStripSegmentID> ids_of(Vector<NerdStripSegment> const& segments)
{
    Vector<NerdStripSegmentID> ids;
    for (auto const& segment : segments)
        ids.append(segment.id);
    return ids;
}

TEST_CASE(strip_row_follows_nerd_mode_its_setting_and_the_legacy_monitor)
{
    // Nerd Mode with its strip setting shows the Nerd Mode layout.
    EXPECT_EQ(nerd_strip_visibility(true, true, false, true), (NerdStripVisibility { .row_is_visible = true, .uses_nerd_layout = true }));
    // The legacy monitor alone keeps its six columns, with Nerd Mode off, or on with its strip turned off.
    EXPECT_EQ(nerd_strip_visibility(false, true, true, true), (NerdStripVisibility { .row_is_visible = true, .uses_nerd_layout = false }));
    EXPECT_EQ(nerd_strip_visibility(true, false, true, true), (NerdStripVisibility { .row_is_visible = true, .uses_nerd_layout = false }));
    // Nothing asks for the row.
    EXPECT_EQ(nerd_strip_visibility(false, true, false, true).row_is_visible, false);
    EXPECT_EQ(nerd_strip_visibility(true, false, false, true).row_is_visible, false);
    // The row leaves with the toolbar, as in full screen.
    EXPECT_EQ(nerd_strip_visibility(true, true, true, false).row_is_visible, false);
}

TEST_CASE(strip_demand_follows_the_chosen_segments)
{
    auto all = NerdStripSegmentSet::all();
    EXPECT_EQ(nerd_strip_demand(all), NerdStatsDemand::TabStats | NerdStatsDemand::BrowserSummary | NerdStatsDemand::Navigation | NerdStatsDemand::Renderer | NerdStatsDemand::Compositor);

    auto fewer = all;
    fewer.set(NerdStripSegmentID::GC, false);
    fewer.set(NerdStripSegmentID::DOM, false);
    fewer.set(NerdStripSegmentID::All, false);
    fewer.set(NerdStripSegmentID::Navigation, false);
    EXPECT_EQ(nerd_strip_demand(fewer), NerdStatsDemand::TabStats | NerdStatsDemand::Compositor);
    fewer.set(NerdStripSegmentID::FPS, false);
    fewer.set(NerdStripSegmentID::Layers, false);
    EXPECT_EQ(nerd_strip_demand(fewer), NerdStatsDemand::TabStats);
}

TEST_CASE(strip_segments_of_a_live_tab)
{
    auto segments = nerd_strip_segments(strip_input());
    EXPECT_EQ(ids_of(segments), (Vector { NerdStripSegmentID::CPU, NerdStripSegmentID::Memory, NerdStripSegmentID::GC, NerdStripSegmentID::Network, NerdStripSegmentID::FPS, NerdStripSegmentID::DOM, NerdStripSegmentID::Layers, NerdStripSegmentID::PID, NerdStripSegmentID::Navigation, NerdStripSegmentID::All }));

    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::CPU)->text(), "CPU 3.4%"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::Memory)->text(), "MEM 64.2 MB"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::GC)->text(), "GC 18.4 MB"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::Network)->text(), "↓ 12 KB/s ↑ 1 KB/s"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::FPS)->text(), "FPS 60"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::DOM)->text(), "DOM 1,842"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::Layers)->text(), "LYR 7 GPU"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::PID)->text(), "PID 41202"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::Navigation)->text(), "H2 200 · 412ms"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::All)->text(), "ALL 1.12 GB · 14 procs · 12%"_string);

    // Each segment that acts says what it is, and each has an accessible name naming it.
    auto pid = segment_of(segments, NerdStripSegmentID::PID).release_value();
    EXPECT_EQ(pid.action, NerdStripAction::OpenTaskManager);
    EXPECT(pid.action_is_available);
    EXPECT_EQ(pid.accessible_name, "Process: 41202"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::Layers)->action, NerdStripAction::ToggleCompositorLayers);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::DOM)->action, NerdStripAction::OpenInspector);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::Navigation)->action, NerdStripAction::OpenSiteTechnicalDetails);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::CPU)->action, NerdStripAction::None);

    // The tooltips go deeper: memory has the peak and the limit, ALL the process types and the tabs.
    auto memory_tooltip = segment_of(segments, NerdStripSegmentID::Memory)->tooltip;
    EXPECT(memory_tooltip.contains("Peak 81.0 MB"sv));
    EXPECT(memory_tooltip.contains("% of the 4.0 GB limit of each process"sv));
    auto all_tooltip = segment_of(segments, NerdStripSegmentID::All)->tooltip;
    EXPECT(all_tooltip.contains("6 WebContent"sv));
    EXPECT(all_tooltip.contains("3 tabs (2 loaded, 1 discarded)"sv));
    auto fps_tooltip = segment_of(segments, NerdStripSegmentID::FPS)->tooltip;
    EXPECT(fps_tooltip.contains("Display 120 Hz"sv));
    // NB: Each process type with its own memory and CPU, and the DOM count with the documents it covers.
    EXPECT(all_tooltip.contains("6 WebContent · 612.0 MB · 8.0% CPU"sv));
    EXPECT(segment_of(segments, NerdStripSegmentID::DOM)->tooltip.contains("Top-level document only"sv));
}

TEST_CASE(strip_says_in_words_what_a_tint_means)
{
    auto input = strip_input();
    input.tab->performance->cpu_percent = 120;
    input.tab->performance->memory_bytes = 300'000'000;
    input.tab->performance->most_constrained_process_memory_bytes = 300'000'000;
    auto segments = nerd_strip_segments(input);
    auto cpu = segment_of(segments, NerdStripSegmentID::CPU).release_value();
    EXPECT_EQ(cpu.runs.first().ink, NerdStripInk::High);
    EXPECT_EQ(cpu.accessible_name, "CPU: 120.0%, high pressure"_string);
    EXPECT(cpu.tooltip.contains("High: "sv));
    auto memory = segment_of(segments, NerdStripSegmentID::Memory).release_value();
    EXPECT_EQ(memory.runs.first().ink, NerdStripInk::Warm);
    EXPECT_EQ(memory.accessible_name, "Memory: 300.0 MB, warm pressure"_string);
    EXPECT(memory.tooltip.contains("Warm: "sv));
    // An untinted value says nothing of pressure.
    EXPECT_EQ(segment_of(nerd_strip_segments(strip_input()), NerdStripSegmentID::CPU)->accessible_name, "CPU: 3.4%"_string);
}

TEST_CASE(strip_marks_shared_processes)
{
    auto input = strip_input();
    input.tab->performance->other_tabs_sharing_processes = 2;
    auto segments = nerd_strip_segments(input);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::CPU)->text(), "CPU 3.4%*"_string);
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::Memory)->text(), "MEM 64.2 MB*"_string);
    EXPECT(segment_of(segments, NerdStripSegmentID::Memory)->tooltip.contains("shared with 2 other tabs"sv));
}

TEST_CASE(strip_keeps_a_slot_while_a_reading_is_missing)
{
    auto input = strip_input();
    input.tab->performance->cpu_percent = {};
    input.tab->renderer = {};
    input.tab->navigation = {};
    auto segments = nerd_strip_segments(input);
    // The segments stay, so that nothing moves when the readings come back.
    EXPECT(segment_of(segments, NerdStripSegmentID::CPU)->runs.is_empty());
    EXPECT(segment_of(segments, NerdStripSegmentID::DOM)->runs.is_empty());
    EXPECT(segment_of(segments, NerdStripSegmentID::Navigation)->runs.is_empty());
    EXPECT_EQ(segment_of(segments, NerdStripSegmentID::CPU)->text(), "CPU —"_string);
}

TEST_CASE(strip_leaves_out_a_figure_the_tab_never_had)
{
    auto input = strip_input();
    input.tab->performance->frames_per_second = {};
    input.tab->renderer = {};
    input.tab->navigation = {};

    // NB: Nothing the tab has had a reading of yet: the frame rate, the heap, the DOM and the response are left out,
    //     rather than shown as "FPS —". CPU and memory always keep their slots.
    input.ever_available = {};
    input.tab->performance->cpu_percent = {};
    auto segments = nerd_strip_segments(input);
    EXPECT(segment_of(segments, NerdStripSegmentID::CPU).has_value());
    EXPECT(!segment_of(segments, NerdStripSegmentID::FPS).has_value());
    EXPECT(!segment_of(segments, NerdStripSegmentID::GC).has_value());
    EXPECT(!segment_of(segments, NerdStripSegmentID::DOM).has_value());
    EXPECT(!segment_of(segments, NerdStripSegmentID::Navigation).has_value());
    EXPECT(segment_of(segments, NerdStripSegmentID::Layers).has_value());

    // NB: What had a reading for the tab keeps its slot while the reading is missing, so nothing moves when it returns.
    auto with_readings = nerd_strip_segments_with_readings(strip_input());
    EXPECT(with_readings.contains(NerdStripSegmentID::FPS));
    EXPECT(with_readings.contains(NerdStripSegmentID::DOM));
    input.ever_available = with_readings;
    segments = nerd_strip_segments(input);
    EXPECT(segment_of(segments, NerdStripSegmentID::FPS)->runs.is_empty());
    EXPECT(segment_of(segments, NerdStripSegmentID::DOM)->runs.is_empty());
    EXPECT(segment_of(segments, NerdStripSegmentID::Navigation).has_value());

    // NB: Asking which segments have readings ignores what the tab had before.
    EXPECT(!nerd_strip_segments_with_readings(input).contains(NerdStripSegmentID::FPS));
}

TEST_CASE(strip_of_unknown_scope_shows_nothing_the_scope_decides)
{
    auto input = strip_input();
    input.scope = {};
    auto segments = nerd_strip_segments(input);
    EXPECT(!segment_of(segments, NerdStripSegmentID::All).has_value());
    auto pid = segment_of(segments, NerdStripSegmentID::PID).release_value();
    EXPECT(!pid.action_is_available);
    EXPECT(pid.tooltip.contains("not known yet"sv));
    EXPECT(!nerd_strip_snapshot_text(input).contains("ALL "sv));
}

TEST_CASE(strip_leaves_out_what_cannot_apply)
{
    // A page that is not HTTP has no navigation chip.
    auto input = strip_input();
    input.tab->url = "about:settings"_string;
    EXPECT(!segment_of(nerd_strip_segments(input), NerdStripSegmentID::Navigation).has_value());

    // Without renderer collection, there is no heap or DOM to show.
    input = strip_input();
    input.collects_renderer_stats = false;
    auto segments = nerd_strip_segments(input);
    EXPECT(!segment_of(segments, NerdStripSegmentID::GC).has_value());
    EXPECT(!segment_of(segments, NerdStripSegmentID::DOM).has_value());

    // A tab without a renderer shows nothing of its own, only the browser summary.
    for (auto lifecycle : { NerdTabLifecycle::Deferred, NerdTabLifecycle::Discarded }) {
        input = strip_input();
        input.tab->lifecycle = lifecycle;
        EXPECT_EQ(ids_of(nerd_strip_segments(input)), (Vector { NerdStripSegmentID::All }));
    }
    input = strip_input();
    input.tab->renderer_crashed = true;
    EXPECT_EQ(ids_of(nerd_strip_segments(input)), (Vector { NerdStripSegmentID::All }));
    input = strip_input();
    input.tab = {};
    EXPECT_EQ(ids_of(nerd_strip_segments(input)), (Vector { NerdStripSegmentID::All }));

    // A segment turned off in the menu is left out.
    input = strip_input();
    input.enabled.set(NerdStripSegmentID::Layers, false);
    EXPECT(!segment_of(nerd_strip_segments(input), NerdStripSegmentID::Layers).has_value());
}

TEST_CASE(strip_has_no_task_manager_links_in_private_or_named_identity_windows)
{
    for (auto scope : { NerdScopeKind::Private, NerdScopeKind::NamedIdentity }) {
        auto segments = nerd_strip_segments(strip_input(scope));
        auto pid = segment_of(segments, NerdStripSegmentID::PID).release_value();
        EXPECT(!pid.action_is_available);
        auto all = segment_of(segments, NerdStripSegmentID::All).release_value();
        // The totals name no process, so they show; the link into every session's processes does not.
        EXPECT_EQ(all.text(), "ALL 1.12 GB · 14 procs · 12%"_string);
        EXPECT(!all.action_is_available);
        EXPECT(!all.tooltip.contains("Click to open the Task Manager"sv));
        // The other actions stay, as they act on the window's own tab.
        EXPECT(segment_of(segments, NerdStripSegmentID::DOM)->action_is_available);
    }
    // A tab whose process has no child ID yet cannot be linked to by it.
    auto input = strip_input();
    input.tab->child_id = {};
    EXPECT(!segment_of(nerd_strip_segments(input), NerdStripSegmentID::PID)->action_is_available);
}

TEST_CASE(strip_hides_segments_in_priority_order)
{
    Vector<NerdStripSlot> slot_widths;
    for (auto id : nerd_strip_segment_ids())
        slot_widths.append({ .id = id, .width = 100 });
    auto shown = [&](int end) {
        Vector<NerdStripSegmentID> ids;
        for (auto const& placement : nerd_strip_layout(slot_widths, 0, end, 10, 20))
            ids.append(placement.id);
        return ids;
    };

    // Everything fits: nine segments, eight separators, the zone gap and the summary.
    auto everything = nerd_strip_layout(slot_widths, 0, 1100, 10, 20);
    EXPECT_EQ(everything.size(), nerd_strip_segment_count);
    EXPECT_EQ(everything.last(), (NerdStripPlacement { .id = NerdStripSegmentID::All, .x = 1000, .width = 100 }));
    EXPECT_EQ(everything[1], (NerdStripPlacement { .id = NerdStripSegmentID::Memory, .x = 110, .width = 100 }));

    // The summary keeps to the end of a wider strip.
    EXPECT_EQ(nerd_strip_layout(slot_widths, 0, 1500, 10, 20).last().x, 1400);

    using enum NerdStripSegmentID;
    EXPECT_EQ(shown(1099), (Vector { CPU, Memory, GC, Network, FPS, DOM, Layers, PID, All }));
    EXPECT_EQ(shown(989), (Vector { CPU, Memory, GC, Network, FPS, DOM, PID, All }));
    EXPECT_EQ(shown(879), (Vector { CPU, Memory, GC, Network, FPS, PID, All }));
    EXPECT_EQ(shown(769), (Vector { CPU, Memory, Network, FPS, PID, All }));
    EXPECT_EQ(shown(659), (Vector { CPU, Memory, Network, FPS, PID }));
    EXPECT_EQ(shown(539), (Vector { CPU, Memory, Network, FPS }));
    EXPECT_EQ(shown(429), (Vector { CPU, Memory, Network }));
    EXPECT_EQ(shown(319), (Vector { CPU, Memory }));
    // CPU and memory never hide.
    EXPECT_EQ(shown(50), (Vector { CPU, Memory }));
}

static QFont strip_font()
{
    QFont font;
    font.setPointSizeF(10);
    font.setFeature("tnum", 1);
    return font;
}

TEST_CASE(strip_slots_fit_every_value)
{
    QFontMetrics metrics(strip_font());
    auto input = strip_input();
    input.tab->performance->memory_bytes = 9'999'900'000;
    input.tab->performance->cpu_percent = 812.5;
    input.tab->performance->other_tabs_sharing_processes = 3;
    input.tab->performance->download_bytes_per_second = 999'900'000;
    input.tab->performance->upload_bytes_per_second = 999'900'000;
    input.tab->renderer->dom_node_count = 99'999;
    input.tab->renderer->is_partial = true;
    input.tab->compositor->layer_count = 99'999;
    input.tab->pid = 9'999'999;
    input.tab->navigation->http_status_code = 503;
    input.tab->navigation->load_event_ms = 59 * 60 * 1000;
    input.browser->total_memory_bytes = 999'990'000'000;
    input.browser->total_process_count = 9999;
    input.browser->total_cpu_percent = 9999;
    input.browser->is_partial = true;
    for (auto const& segment : nerd_strip_segments(input))
        EXPECT(metrics.horizontalAdvance(qstring_from_ak_string(segment.text())) <= nerd_strip_segment_reserved_width(segment.id, metrics));
}

TEST_CASE(strip_snapshot_has_the_tab_and_the_browser)
{
    auto text = nerd_strip_snapshot_text(strip_input());
    EXPECT(text.contains("https://example.com/"sv));
    EXPECT(text.contains("ALL 1.12 GB"sv));
    EXPECT(text.contains("6 WebContent"sv));
}

static constexpr WebView::ColorTheme every_color_theme[] = {
#define __ENUMERATE_COLOR_THEME(name, string) WebView::ColorTheme::name,
    ENUMERATE_COLOR_THEMES(__ENUMERATE_COLOR_THEME)
#undef __ENUMERATE_COLOR_THEME
};

TEST_CASE(strip_inks_are_legible_in_every_theme)
{
    ScopeGuard restore_theme = [] {
        Theme::set_interface_theme(WebView::ThemePreference::System);
        Theme::set_color_theme(WebView::ColorTheme::Neutral);
    };
    QWidget private_window;
    Theme::mark_private_window(private_window);
    static constexpr NerdStripInk inks[] = { NerdStripInk::Text, NerdStripInk::Muted, NerdStripInk::Warm, NerdStripInk::High, NerdStripInk::Download,
        NerdStripInk::Upload, NerdStripInk::RedirectOrCached, NerdStripInk::ClientError, NerdStripInk::ServerError };

    for (auto theme : every_color_theme) {
        Theme::set_color_theme(theme);
        for (auto appearance : { WebView::ThemePreference::Light, WebView::ThemePreference::Dark }) {
            Theme::set_interface_theme(appearance);
            for (auto const* chrome : { &Theme::chrome(), &Theme::chrome(private_window) }) {
                for (auto ink : inks)
                    EXPECT(Theme::contrast_ratio(nerd_strip_ink_color(ink, chrome->text, chrome->toolbar), chrome->toolbar) >= 4.5f);
            }
        }
    }
}

TEST_CASE(pane_bar_label_and_tooltip)
{
    auto tab = live_tab();
    EXPECT_EQ(nerd_pane_bar_label(tab, NerdPaneLabelForm::Full), "PID 41202 · 64 MB · 60 fps"_string);
    EXPECT_EQ(nerd_pane_bar_label(tab, NerdPaneLabelForm::WithoutPID), "64 MB · 60 fps"_string);
    tab.performance->other_tabs_sharing_processes = 1;
    EXPECT_EQ(nerd_pane_bar_label(tab, NerdPaneLabelForm::WithoutPID), "64 MB* · 60 fps"_string);

    auto tooltip = nerd_pane_bar_tooltip(tab, { 720, 840 });
    EXPECT(tooltip.starts_with_bytes("720×840 CSS px · @2.0x"sv));
    EXPECT(tooltip.contains("PID 41202 (shared with 1 other tab)"sv));
    EXPECT(tooltip.contains("CPU 3.4%"sv));
    EXPECT(tooltip.contains("HTTP/2"sv));

    // What was not measured is left out, and a side without a renderer has no label.
    tab.performance->frames_per_second = {};
    EXPECT_EQ(nerd_pane_bar_label(tab, NerdPaneLabelForm::Full), "PID 41202 · 64 MB*"_string);
    tab.lifecycle = NerdTabLifecycle::Discarded;
    EXPECT(!nerd_pane_bar_label(tab, NerdPaneLabelForm::Full).has_value());

    QFontMetrics metrics(strip_font());
    tab = live_tab();
    tab.pid = 9'999'999;
    tab.performance->memory_bytes = 999'000'000;
    tab.performance->frames_per_second = 144;
    tab.performance->other_tabs_sharing_processes = 2;
    for (auto form : { NerdPaneLabelForm::Full, NerdPaneLabelForm::WithoutPID })
        EXPECT(metrics.horizontalAdvance(qstring_from_ak_string(*nerd_pane_bar_label(tab, form))) <= nerd_pane_bar_label_reserved_width(form, metrics));
}

TEST_CASE(find_latency)
{
    EXPECT_EQ(nerd_latency_text(AK::Duration::from_microseconds(1'800)), "1.8 ms"_string);
    EXPECT_EQ(nerd_latency_text(AK::Duration::from_microseconds(42'300)), "42 ms"_string);
    EXPECT_EQ(nerd_latency_text(AK::Duration::from_milliseconds(1'240)), "1.2 s"_string);

    EXPECT_EQ(nerd_find_result_text(2, 42, AK::Duration::from_microseconds(1'800)), "3 of 42 · 1.8 ms"_string);
    EXPECT_EQ(nerd_find_result_text(2, 42, {}), "3 of 42"_string);
    EXPECT_EQ(nerd_find_result_text(0, 0, AK::Duration::from_microseconds(900)), "No matches · 0.9 ms"_string);
    EXPECT(!nerd_find_result_text(0, {}, {}).has_value());

    // Each reply takes the oldest request still waiting, so a next-match reply is not timed from the search before it.
    NerdReplyLatency latency;
    auto start = MonotonicTime::now();
    EXPECT(!latency.did_reply(start).has_value());
    latency.did_send(start);
    latency.did_send(start + AK::Duration::from_milliseconds(5));
    EXPECT_EQ(latency.did_reply(start + AK::Duration::from_milliseconds(6)), AK::Duration::from_milliseconds(6));
    EXPECT_EQ(latency.did_reply(start + AK::Duration::from_milliseconds(7)), AK::Duration::from_milliseconds(2));
    EXPECT(!latency.did_reply(start + AK::Duration::from_milliseconds(8)).has_value());

    // Closing the bar forgets what still waits.
    latency.did_send(start);
    latency.clear();
    EXPECT_EQ(latency.waiting_count(), 0u);

    // A request that was never answered is dropped once it is that old, so that the replies after it are timed from
    // their own requests rather than each from the one before.
    latency.did_send(start);
    auto later = start + NerdReplyLatency::maximum_wait + AK::Duration::from_seconds(1);
    latency.did_send(later);
    latency.did_send(later + AK::Duration::from_milliseconds(1));
    EXPECT_EQ(latency.did_reply(later + AK::Duration::from_milliseconds(3)), AK::Duration::from_milliseconds(3));
    EXPECT_EQ(latency.did_reply(later + AK::Duration::from_milliseconds(4)), AK::Duration::from_milliseconds(3));
    EXPECT_EQ(latency.waiting_count(), 0u);
    // A reply to nothing that is still waiting is not timed.
    latency.did_send(start);
    EXPECT(!latency.did_reply(later).has_value());
}

TEST_CASE(viewport_readout)
{
    NerdViewportReadout readout;
    readout.css_size = nerd_css_size({ 1440, 900 }, 1);
    readout.device_size = { 2880, 1800 };
    readout.device_pixel_ratio = 2;
    readout.refresh_rate = 120;
    readout.shows_high_dynamic_range = true;
    EXPECT_EQ(nerd_viewport_readout_text(readout), "1440 × 900 CSS px  (2880 × 1800 dev · @2.0x · 120 Hz · HDR)"_string);

    readout.refresh_rate = {};
    readout.shows_high_dynamic_range = {};
    readout.device_pixel_ratio = 1.25;
    readout.device_size = { 1800, 1125 };
    EXPECT_EQ(nerd_viewport_readout_text(readout), "1440 × 900 CSS px  (1800 × 1125 dev · @1.25x)"_string);

    // Zooming in makes the page fewer CSS pixels across.
    EXPECT_EQ(nerd_css_size({ 1440, 900 }, 2), (Gfx::IntSize { 720, 450 }));
    EXPECT_EQ(nerd_css_size({ 1000, 600 }, 1.25), (Gfx::IntSize { 800, 480 }));
}

TEST_CASE(picture_in_picture_pill)
{
    EXPECT_EQ(nerd_picture_in_picture_text({ 640, 360 }, {}), "640×360"_string);
    EXPECT_EQ(nerd_picture_in_picture_text({ 640, 360 }, 60.0), "640×360 · 60 fps"_string);

    // The rate is known only once a whole second was watched, and counts the frames of the last second.
    NerdFrameRateMeter meter;
    auto start = MonotonicTime::now();
    meter.did_present(start);
    EXPECT(!meter.frames_per_second(start).has_value());
    meter.start(start);
    for (int i = 1; i <= 60; ++i)
        meter.did_present(start + AK::Duration::from_microseconds(i * 16'667));
    EXPECT(!meter.frames_per_second(start + AK::Duration::from_milliseconds(500)).has_value());
    EXPECT_EQ(meter.frames_per_second(start + AK::Duration::from_milliseconds(1'000)), 60.0);
    EXPECT_EQ(meter.frames_per_second(start + AK::Duration::from_milliseconds(1'510)), 30.0);
    meter.stop();
    EXPECT(!meter.frames_per_second(start + AK::Duration::from_milliseconds(1'500)).has_value());
}

// The widget keeps the legacy monitor's six columns as they were.
TEST_CASE(legacy_monitor_layout_is_unchanged)
{
    QWidget window;
    PerformanceMonitorWidget monitor(&window);
    auto metrics = monitor.fontMetrics();
    static constexpr char const* labels[] = { "CPU ", "MEM ", "PEAK ", "↓ ", "↑ ", "FPS " };
    static constexpr char const* shared_labels[] = { "CPU* ", "MEM* ", "PEAK* ", "↓ ", "↑ ", "FPS " };
    static constexpr char const* values[] = { "9999%", "999.9 MB", "999.9 MB", "999.9 MB/s", "999.9 MB/s", "999" };
    int width = 48 + 4 + 12 * 5;
    for (size_t i = 0; i < 6; ++i)
        width += max(metrics.horizontalAdvance(labels[i]), metrics.horizontalAdvance(shared_labels[i])) + metrics.horizontalAdvance(values[i]);
    EXPECT_EQ(monitor.sizeHint(), QSize(width, 24));
    EXPECT_EQ(monitor.size(), QSize(width, 24));
    EXPECT(!monitor.uses_nerd_layout());
    EXPECT(!monitor.segment_button(NerdStripSegmentID::CPU));

    // Nerd Mode and back leaves it as it was, and nothing of the Nerd Mode tab behind.
    monitor.set_uses_nerd_layout(true);
    monitor.set_nerd_input(strip_input());
    monitor.set_uses_nerd_layout(false);
    EXPECT_EQ(monitor.size(), QSize(width, 24));
    EXPECT(!monitor.nerd_input().tab.has_value());
    EXPECT(!monitor.segment_button(NerdStripSegmentID::CPU));
}

static void send_key(QWidget& widget, Qt::Key key)
{
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, " ");
    QApplication::sendEvent(&widget, &press);
    QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, " ");
    QApplication::sendEvent(&widget, &release);
}

TEST_CASE(strip_segments_hide_keep_focus_and_act_from_the_keyboard)
{
    QWidget window;
    window.resize(2000, 40);
    auto* monitor = new PerformanceMonitorWidget(&window);
    monitor->set_uses_nerd_layout(true);
    monitor->set_nerd_input(strip_input());
    monitor->resize(monitor->sizeHint().width(), 26);
    window.show();
    window.activateWindow();
    QCoreApplication::processEvents();

    EXPECT_EQ(monitor->size().height(), 26);
    EXPECT_EQ(monitor->shown_segments().size(), nerd_strip_segment_count);

    Vector<NerdStripSegmentID> activated;
    monitor->on_segment_activated = [&](NerdStripSegmentID id) { activated.append(id); };

    // Only segments that act take the keyboard's focus.
    EXPECT_EQ(monitor->segment_button(NerdStripSegmentID::CPU)->focusPolicy(), Qt::NoFocus);
    EXPECT_EQ(monitor->segment_button(NerdStripSegmentID::PID)->focusPolicy(), Qt::TabFocus);
    EXPECT_EQ(monitor->segment_button(NerdStripSegmentID::PID)->accessibleName(), QStringLiteral("Process: 41202"));

    auto* navigation = monitor->segment_button(NerdStripSegmentID::Navigation);
    VERIFY(navigation);
    navigation->setFocus();
    EXPECT(navigation->hasFocus());

    // The navigation chip hides first as the strip narrows, and the focus moves to the nearest segment before it.
    auto width = monitor->width();
    while (width > 0 && monitor->segment_button(NerdStripSegmentID::Navigation))
        monitor->resize(--width, 26);
    auto shown = monitor->shown_segments();
    EXPECT_EQ(shown.size(), nerd_strip_segment_count - 1);
    EXPECT(!shown.contains_slow(NerdStripSegmentID::Navigation));
    auto* pid = monitor->segment_button(NerdStripSegmentID::PID);
    VERIFY(pid);
    EXPECT(pid->hasFocus());

    // The focused segment acts on Space.
    send_key(*pid, Qt::Key_Space);
    EXPECT_EQ(activated, (Vector { NerdStripSegmentID::PID }));

    // A focused name holds still while the figures change, and is read again on focus.
    auto changed = strip_input();
    changed.tab->pid = 41203;
    monitor->set_nerd_input(changed);
    EXPECT_EQ(pid->accessibleName(), QStringLiteral("Process: 41202"));
    pid->clearFocus();
    pid->setFocus();
    EXPECT_EQ(pid->accessibleName(), QStringLiteral("Process: 41203"));

    // Another tab's name replaces it at once, even while focused, so a focused segment never names the last tab.
    monitor->did_change_tab();
    changed.tab->pid = 50000;
    monitor->set_nerd_input(changed);
    EXPECT(pid->hasFocus());
    EXPECT_EQ(pid->accessibleName(), QStringLiteral("Process: 50000"));

    // In a private window, the Task Manager link neither takes the focus nor acts.
    monitor->set_nerd_input(strip_input(NerdScopeKind::Private));
    pid = monitor->segment_button(NerdStripSegmentID::PID);
    EXPECT_EQ(pid->focusPolicy(), Qt::NoFocus);
    pid->click();
    EXPECT_EQ(activated.size(), 1u);
}

TEST_CASE(strip_focus_moves_on_when_no_segment_can_take_it)
{
    QWidget window;
    window.resize(2000, 80);
    auto* monitor = new PerformanceMonitorWidget(&window);
    monitor->set_uses_nerd_layout(true);
    monitor->set_nerd_input(strip_input());
    monitor->resize(monitor->sizeHint().width(), 26);
    auto* next = new QWidget(&window);
    next->setFocusPolicy(Qt::StrongFocus);
    next->setGeometry(0, 40, 100, 20);
    window.show();
    window.activateWindow();
    QCoreApplication::processEvents();

    // A focused segment that stops acting gives the focus to the nearest one before it that still acts.
    auto* pid = monitor->segment_button(NerdStripSegmentID::PID);
    VERIFY(pid);
    pid->setFocus();
    EXPECT(pid->hasFocus());
    auto without_child = strip_input();
    without_child.tab->child_id = {};
    monitor->set_nerd_input(without_child);
    EXPECT_EQ(pid->focusPolicy(), Qt::NoFocus);
    EXPECT(!pid->hasFocus());
    EXPECT(monitor->segment_button(NerdStripSegmentID::Layers)->hasFocus());

    // With no segment left that acts, as in a private window whose tab lost its renderer, the focus goes on to the next
    // control of the window, never to the strip, which takes none.
    auto crashed = strip_input(NerdScopeKind::Private);
    crashed.tab->renderer_crashed = true;
    monitor->set_nerd_input(crashed);
    auto* focused = QApplication::focusWidget();
    EXPECT_EQ(focused, next);
    EXPECT(focused != monitor);
}

TEST_CASE(strip_menu_choice_reaches_every_strip)
{
    ScopeGuard restore = [] { PerformanceMonitorWidget::set_segment_enabled(NerdStripSegmentID::DOM, true); };
    QWidget window;
    PerformanceMonitorWidget first(&window);
    PerformanceMonitorWidget second(&window);
    for (auto* monitor : { &first, &second }) {
        monitor->set_uses_nerd_layout(true);
        monitor->set_nerd_input(strip_input());
        monitor->resize(monitor->sizeHint().width(), 26);
    }
    size_t changes = 0;
    second.on_enabled_segments_changed = [&] { ++changes; };

    PerformanceMonitorWidget::set_segment_enabled(NerdStripSegmentID::DOM, false);
    EXPECT(!first.segment_button(NerdStripSegmentID::DOM));
    EXPECT(!second.segment_button(NerdStripSegmentID::DOM));
    EXPECT(!second.shown_segments().contains_slow(NerdStripSegmentID::DOM));
    EXPECT_EQ(changes, 1u);
    // The renderer heap still shows, so the renderer's figures are still asked for.
    EXPECT(has_flag(nerd_strip_demand(PerformanceMonitorWidget::enabled_segments()), NerdStatsDemand::Renderer));

    // Turning it on again shows it again; repeating a choice changes nothing.
    PerformanceMonitorWidget::set_segment_enabled(NerdStripSegmentID::DOM, true);
    PerformanceMonitorWidget::set_segment_enabled(NerdStripSegmentID::DOM, true);
    EXPECT(first.segment_button(NerdStripSegmentID::DOM));
    EXPECT_EQ(changes, 2u);
}

static void run_event_loop_for(int milliseconds)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < milliseconds)
        QApplication::processEvents(QEventLoop::AllEvents, 5);
}

template<typename Condition>
static bool run_event_loop_until(Condition condition, int timeout_ms = 3000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition()) {
        if (timer.elapsed() > timeout_ms)
            return false;
        QApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    return true;
}

// NerdMode.md §5.7.3: the resize readout shows while the window resizes and fades out once resizing stops. Each resize
// shows the pill again and restarts the delay, as BrowserWindow::update_viewport_readout() does. Where the system asks
// for less motion it hides without fading, so only what holds on both paths is checked.
TEST_CASE(overlay_pill_fades_out_only_once_resizing_stops)
{
    static constexpr int DELAY_MS = 200;
    QWidget window;
    window.resize(400, 300);
    window.show();
    NerdOverlayPill pill(window);

    pill.show_text(QStringLiteral("1280 × 720 CSS px"), window.mapToGlobal(QPoint(12, 12)));
    pill.fade_out_after(DELAY_MS);
    EXPECT(pill.isVisible());
    EXPECT(pill.text() == QStringLiteral("1280 × 720 CSS px"));
    EXPECT_EQ(pill.windowOpacity(), 1.0);
    EXPECT_EQ(pill.size(), pill.sizeHint());
    EXPECT_EQ(pill.pos(), window.mapToGlobal(QPoint(12, 12)));

    // The pill never takes the pointer or the focus.
    EXPECT(pill.testAttribute(Qt::WA_TransparentForMouseEvents));
    EXPECT(pill.testAttribute(Qt::WA_ShowWithoutActivating));
    EXPECT_EQ(pill.focusPolicy(), Qt::NoFocus);

    // Resizing again before the delay runs out shows the new size at full strength and starts the delay again.
    for (auto width : { 1270, 1260, 1250 }) {
        run_event_loop_for(DELAY_MS / 2);
        EXPECT(pill.isVisible());
        pill.show_text(QStringLiteral("%1 × 720 CSS px").arg(width), window.mapToGlobal(QPoint(12, 12)));
        pill.fade_out_after(DELAY_MS);
        EXPECT_EQ(pill.windowOpacity(), 1.0);
    }
    EXPECT(pill.text() == QStringLiteral("1250 × 720 CSS px"));
    EXPECT_EQ(pill.size(), pill.sizeHint());

    // Once resizing stops, the pill is gone after the delay and at most one fade.
    run_event_loop_for(DELAY_MS / 2);
    EXPECT(pill.isVisible());
    EXPECT(run_event_loop_until([&] { return !pill.isVisible(); }, DELAY_MS + Motion::BASE + 2000));
}

TEST_CASE(overlay_pill_shown_mid_fade_returns_to_full_strength)
{
    QWidget window;
    window.resize(400, 300);
    window.show();
    NerdOverlayPill pill(window);

    pill.show_text(QStringLiteral("800 × 600 CSS px"), window.mapToGlobal(QPoint(12, 12)));
    pill.fade_out_after(0);
    // Whether it fades or hides at once, a resize that follows shows it again and keeps it shown.
    run_event_loop_for(Motion::BASE / 2);
    pill.show_text(QStringLiteral("810 × 600 CSS px"), window.mapToGlobal(QPoint(12, 12)));
    EXPECT(pill.isVisible());
    EXPECT_EQ(pill.windowOpacity(), 1.0);
    run_event_loop_for(Motion::BASE * 2);
    EXPECT(pill.isVisible());
    EXPECT_EQ(pill.windowOpacity(), 1.0);
}

TEST_CASE(overlay_pill_hides_at_once_and_stays_hidden)
{
    QWidget window;
    window.resize(400, 300);
    window.show();
    NerdOverlayPill pill(window);

    pill.show_text(QStringLiteral("800 × 600 CSS px"), window.mapToGlobal(QPoint(12, 12)));
    pill.fade_out_after(50);
    // Nerd Mode turning off, or the window minimizing, hides the readout without waiting for the delay.
    pill.hide_now();
    EXPECT(!pill.isVisible());
    // The delay that was pending does nothing afterwards.
    run_event_loop_for(50 + Motion::BASE * 2);
    EXPECT(!pill.isVisible());
}
