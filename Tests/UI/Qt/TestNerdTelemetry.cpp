/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonObject.h>
#include <AK/ScopeGuard.h>
#include <AK/JsonValue.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/NerdPresentation.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Theme.h>

#include <QFont>
#include <QFontMetrics>
#include <QWidget>

using namespace Ladybird;
using WebView::NerdStatsDemand;
using WebView::PressureLevel;

static TabNerdSnapshot loaded_tab()
{
    TabNerdSnapshot snapshot;
    snapshot.title = "GitHub — Ladyflock/Ladyflock"_string;
    snapshot.url = "https://github.com/Ladyflock/Ladyflock"_string;
    snapshot.scope = NerdScope::from(WebView::IsPrivate::No, ""sv);
    snapshot.lifecycle = NerdTabLifecycle::Loaded;
    snapshot.is_visible = false;
    snapshot.pid = 41202;
    snapshot.child_id = 7;
    snapshot.memory_limit_bytes = 4'000'000'000;

    WebView::TabPerformanceStats performance;
    performance.memory_bytes = 64'200'000;
    performance.peak_memory_bytes = 81'000'000;
    performance.most_constrained_process_memory_bytes = 64'000'000;
    performance.cpu_percent = 3.4;
    performance.frames_per_second = 60;
    performance.download_bytes_per_second = 12'400;
    performance.upload_bytes_per_second = 1'100;
    performance.total_download_bytes = 4'200'000;
    performance.subframe_count = 2;
    performance.process_count = 3;
    performance.seconds_until_discarded = (1 * 60 + 42) * 60;
    snapshot.performance = performance;

    WebView::TabNavigationStats navigation;
    navigation.http_status_code = 200;
    navigation.http_protocol = "h2"_string;
    navigation.cache_state = Requests::CacheState::NotCached;
    navigation.load_event_ms = 412;
    navigation.total_requests = 38;
    snapshot.navigation = navigation;
    snapshot.blocked_request_count = 6;

    WebView::RendererNerdStats renderer;
    renderer.dom_node_count = 1842;
    renderer.gc_live_cell_bytes = 18'000'000;
    renderer.gc_external_bytes = 400'000;
    renderer.quirks_mode = "Standards"_string;
    renderer.character_encoding = "UTF-8"_string;
    snapshot.renderer = renderer;

    Compositing::CompositorFrameStats compositor;
    compositor.layer_count = 7;
    compositor.uses_gpu_rasterization = true;
    compositor.last_frame_time_microseconds = 800;
    snapshot.compositor = compositor;
    return snapshot;
}

TEST_CASE(scopes_match_completely)
{
    auto default_scope = NerdScope::from(WebView::IsPrivate::No, ""sv);
    auto work = NerdScope::from(WebView::IsPrivate::No, "work"sv);
    auto private_scope = NerdScope::from(WebView::IsPrivate::Yes, "work"sv);

    EXPECT_EQ(default_scope.kind, NerdScopeKind::Default);
    // NB: The Hub reports the default identity as "default"; it must not become a named identity.
    EXPECT_EQ(NerdScope::from(WebView::IsPrivate::No, "default"sv), default_scope);
    EXPECT_EQ(work.kind, NerdScopeKind::NamedIdentity);
    EXPECT_EQ(private_scope.kind, NerdScopeKind::Private);
    EXPECT(private_scope.identity_id.is_empty());

    EXPECT(nerd_scope_includes(default_scope, default_scope));
    EXPECT(nerd_scope_includes(work, NerdScope::from(WebView::IsPrivate::No, "work"sv)));
    // NB: An empty identity is the default one, never a wildcard.
    EXPECT(!nerd_scope_includes(work, default_scope));
    EXPECT(!nerd_scope_includes(default_scope, work));
    EXPECT(!nerd_scope_includes(work, NerdScope::from(WebView::IsPrivate::No, "home"sv)));
    EXPECT(!nerd_scope_includes(default_scope, private_scope));
    EXPECT(!nerd_scope_includes(private_scope, default_scope));
    // NB: A tab whose scope is unknown counts nowhere.
    EXPECT(!nerd_scope_includes(default_scope, {}));
    EXPECT(!nerd_scope_includes(private_scope, {}));

    EXPECT_EQ(nerd_scope_label(default_scope), "default"_string);
    EXPECT_EQ(nerd_scope_label(work), "work"_string);
    EXPECT_EQ(nerd_scope_label(private_scope), "private"_string);
}

TEST_CASE(scope_policy_table)
{
    auto default_policy = nerd_scope_policy(NerdScopeKind::Default);
    EXPECT(default_policy.browser_totals);
    EXPECT(default_policy.process_type_breakdown);
    EXPECT(default_policy.disk_cache);
    EXPECT(default_policy.process_list);
    EXPECT(default_policy.task_manager_links);

    for (auto kind : { NerdScopeKind::NamedIdentity, NerdScopeKind::Private }) {
        auto policy = nerd_scope_policy(kind);
        EXPECT(policy.browser_totals);
        EXPECT(policy.process_type_breakdown);
        EXPECT(!policy.disk_cache);
        EXPECT(!policy.process_list);
        EXPECT(!policy.task_manager_links);
    }
}

static WebView::BrowserTelemetrySnapshot browser_snapshot()
{
    WebView::BrowserTelemetrySnapshot snapshot;
    snapshot.total_memory_bytes = 1'120'000'000;
    snapshot.total_cpu_percent = 12.2;
    snapshot.total_process_count = 14;
    snapshot.http_disk_cache_bytes = 52'000'000;
    snapshot.http_disk_cache_limit_bytes = 1'000'000'000;
    snapshot.by_process_type.append({ .type = WebView::ProcessType::Browser, .count = 1, .memory_bytes = 300'000'000, .cpu_percent = 2 });
    snapshot.by_process_type.append({ .type = WebView::ProcessType::Compositor, .count = 1, .memory_bytes = 100'000'000, .cpu_percent = 1 });
    snapshot.by_process_type.append({ .type = WebView::ProcessType::WebContent, .count = 6, .memory_bytes = 612'000'000, .cpu_percent = 8 });
    snapshot.by_process_type.append({ .type = WebView::ProcessType::RequestServer, .count = 2, .memory_bytes = 40'000'000, .cpu_percent = 1 });
    return snapshot;
}

TEST_CASE(scoped_browser_telemetry_drops_what_the_scope_may_not_see)
{
    auto in_default = scoped_browser_telemetry(browser_snapshot(), NerdScopeKind::Default);
    EXPECT_EQ(in_default.http_disk_cache_bytes, Optional<u64> { 52'000'000 });
    EXPECT_EQ(in_default.by_process_type.size(), 4u);

    for (auto kind : { NerdScopeKind::NamedIdentity, NerdScopeKind::Private }) {
        auto scoped = scoped_browser_telemetry(browser_snapshot(), kind);
        EXPECT(!scoped.http_disk_cache_bytes.has_value());
        EXPECT_EQ(scoped.http_disk_cache_limit_bytes, 0u);
        EXPECT_EQ(scoped.total_memory_bytes, 1'120'000'000u);
        EXPECT_EQ(scoped.total_process_count, 14u);
    }

    EXPECT_EQ(nerd_browser_summary_text(in_default, NerdScopeKind::Default), "ALL 1.12 GB · 14 procs · 12%"_string);
    auto partial = in_default;
    partial.is_partial = true;
    EXPECT_EQ(nerd_browser_summary_text(partial, NerdScopeKind::Private), "ALL ≥1.12 GB · 14 procs · 12%"_string);
    EXPECT(!nerd_browser_summary_text({}, NerdScopeKind::Default).has_value());
    EXPECT_EQ(nerd_process_type_breakdown_text(in_default, NerdScopeKind::Default), "1 Browser, 1 Compositor, 6 WebContent, 2 RequestServer"_string);

    // NB: The ALL tooltip gives each type its memory and CPU, which every scope may see, as they name no tab or site.
    auto lines = nerd_process_type_breakdown_lines(in_default, NerdScopeKind::Default);
    EXPECT_EQ(lines.size(), 4u);
    EXPECT_EQ(lines[2], "6 WebContent · 612.0 MB · 8.0% CPU"_string);
    EXPECT_EQ(nerd_process_type_breakdown_lines(scoped_browser_telemetry(browser_snapshot(), NerdScopeKind::Private), NerdScopeKind::Private).size(), 4u);
}

TEST_CASE(a_sample_counts_only_for_the_process_it_came_from)
{
    // NB: The tab's current process, while samples are collected.
    EXPECT(nerd_tab_sample_is_current(true, 41202, 41202));
    // After a crash and reload, or a navigation to another process, the old sample and its child ID are not the tab's.
    EXPECT(!nerd_tab_sample_is_current(true, 41300, 41202));
    // A crashed tab has no live process, and a tab whose sample was let go holds none.
    EXPECT(!nerd_tab_sample_is_current(true, {}, 41202));
    EXPECT(!nerd_tab_sample_is_current(true, 41202, 0));
    EXPECT(!nerd_tab_sample_is_current(true, 0, 0));
    // Once the collection stopped, the last sample describes a time that is gone.
    EXPECT(!nerd_tab_sample_is_current(false, 41202, 41202));
}

TEST_CASE(dom_counts_say_which_documents_they_cover)
{
    WebView::RendererNerdStats renderer;
    renderer.dom_node_count = 1842;
    EXPECT_EQ(nerd_dom_count_coverage_text(renderer), "Top-level document only"_string);
    renderer.iframe_count = 1;
    EXPECT_EQ(nerd_dom_count_coverage_text(renderer), "Top-level document only (excludes 1 frame document)"_string);
    renderer.iframe_count = 3;
    EXPECT_EQ(nerd_dom_count_coverage_text(renderer), "Top-level document only (excludes 3 frame documents)"_string);

    // NB: The tooltip's compact row says so only where the page has frames; the diagnostics always do.
    auto snapshot = loaded_tab();
    snapshot.renderer->iframe_count = 2;
    auto tooltip = nerd_tab_tooltip(snapshot);
    auto engine = tooltip.rows.first_matching([](auto const& row) { return row.label == "Engine"sv; });
    VERIFY(engine.has_value());
    EXPECT(engine->value.starts_with_bytes("DOM 1,842 nodes (excludes 2 frame documents) · "sv));
    EXPECT(nerd_tab_diagnostics_text(snapshot).contains("DOM: 1,842 nodes, top-level document only (excludes 2 frame documents)"sv));
    auto json = MUST(JsonValue::from_string(nerd_tab_diagnostics_json(snapshot)));
    EXPECT_EQ(json.as_object().get_object("engine"sv)->get_string("domCountCoverage"sv).value(), "topLevelDocument"_string);
}

TEST_CASE(the_hub_of_a_separate_hub_build_is_named_the_hub)
{
    auto snapshot = browser_snapshot();
    relabel_browser_process_as_hub(snapshot);
    EXPECT_EQ(snapshot.by_process_type.size(), 4u);
    EXPECT_EQ(snapshot.by_process_type[0].type, WebView::ProcessType::Hub);
    EXPECT_EQ(snapshot.by_process_type[0].memory_bytes, 300'000'000u);
    EXPECT_EQ(snapshot.total_process_count, 14u);

    // NB: A Hub row that is already there takes the Browser row in.
    snapshot = browser_snapshot();
    snapshot.by_process_type.append({ .type = WebView::ProcessType::Hub, .count = 1, .memory_bytes = 10, .cpu_percent = 0.5 });
    relabel_browser_process_as_hub(snapshot);
    EXPECT_EQ(snapshot.by_process_type.size(), 4u);
    EXPECT_EQ(snapshot.by_process_type[0].type, WebView::ProcessType::Hub);
    EXPECT_EQ(snapshot.by_process_type[0].count, 2u);
    EXPECT_EQ(snapshot.by_process_type[0].memory_bytes, 300'000'010u);
    for (auto const& type : snapshot.by_process_type)
        EXPECT_NE(type.type, WebView::ProcessType::Browser);
}

TEST_CASE(memory_pill)
{
    auto snapshot = loaded_tab();
    snapshot.performance->memory_bytes = 48'000'000;
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "48 MB"_string);

    snapshot.performance->other_tabs_sharing_processes = 2;
    EXPECT(snapshot.shares_processes());
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "48 MB*"_string);

    snapshot.performance->memory_bytes = 4'200'000;
    snapshot.performance->other_tabs_sharing_processes = 0;
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "4.2 MB"_string);
    snapshot.performance->memory_bytes = 999'400'000;
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "999 MB"_string);
    snapshot.performance->memory_bytes = 999'600'000;
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "1.0 GB"_string);
    snapshot.performance->memory_bytes = 1'240'000'000;
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "1.2 GB"_string);
    snapshot.performance->memory_bytes = 12'400'000'000;
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "12 GB"_string);

    snapshot.performance->memory_bytes = {};
    EXPECT(!nerd_memory_pill_text(snapshot).has_value());
    snapshot.performance = {};
    EXPECT(!nerd_memory_pill_text(snapshot).has_value());

    snapshot.lifecycle = NerdTabLifecycle::Discarded;
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "Zz"_string);
    snapshot.lifecycle = NerdTabLifecycle::Deferred;
    EXPECT_EQ(nerd_memory_pill_text(snapshot), "Zz"_string);
}

TEST_CASE(compact_tab_stats)
{
    auto snapshot = loaded_tab();
    snapshot.performance->memory_bytes = 48'000'000;
    snapshot.performance->cpu_percent = 2.2;
    EXPECT_EQ(nerd_vertical_tab_stat_text(snapshot, true), "48 MB · 2%"_string);
    EXPECT_EQ(nerd_vertical_tab_stat_text(snapshot, false), "48 MB"_string);
    EXPECT_EQ(nerd_pinned_micro_label(snapshot), "48M"_string);
    snapshot.performance->memory_bytes = 1'500'000'000;
    EXPECT_EQ(nerd_pinned_micro_label(snapshot), "1.5G"_string);
    snapshot.lifecycle = NerdTabLifecycle::Discarded;
    EXPECT_EQ(nerd_vertical_tab_stat_text(snapshot, true), "Zz"_string);
}

// NB: The pills keep their width as the numbers change only if the reserved template is at least as wide as every value,
//     in the tabular figures they are drawn with.
TEST_CASE(reserved_widths_fit_every_value)
{
    QFont font;
    font.setPointSizeF(10);
    font.setFeature("tnum", 1);
    QFontMetrics metrics(font);
    auto pill_width = nerd_memory_pill_reserved_width(metrics);
    auto vertical_width = nerd_vertical_tab_stat_reserved_width(metrics);

    auto snapshot = loaded_tab();
    snapshot.performance->other_tabs_sharing_processes = 1;
    for (double cpu : { 0.0, 100.0, 250.0, 1600.0 }) {
        snapshot.performance->cpu_percent = cpu;
        snapshot.performance->memory_bytes = 888'000'000;
        EXPECT(metrics.horizontalAdvance(qstring_from_ak_string(*nerd_vertical_tab_stat_text(snapshot, true))) <= vertical_width);
    }
    snapshot.performance->cpu_percent = 100;
    for (u64 bytes : { 100'000ull, 9'940'000ull, 48'000'000ull, 888'000'000ull, 999'400'000ull, 999'600'000ull, 9'940'000'000ull, 9'960'000'000ull, 99'900'000'000ull, 999'400'000'000ull }) {
        snapshot.performance->memory_bytes = bytes;
        EXPECT(metrics.horizontalAdvance(qstring_from_ak_string(*nerd_memory_pill_text(snapshot))) <= pill_width);
        EXPECT(metrics.horizontalAdvance(qstring_from_ak_string(*nerd_vertical_tab_stat_text(snapshot, true))) <= vertical_width);
    }
}

TEST_CASE(compact_durations)
{
    EXPECT_EQ(nerd_compact_duration_ms(0), "0ms"_string);
    EXPECT_EQ(nerd_compact_duration_ms(412), "412ms"_string);
    EXPECT_EQ(nerd_compact_duration_ms(1'400), "1.4s"_string);
    EXPECT_EQ(nerd_compact_duration_ms(9'949), "9.9s"_string);
    EXPECT_EQ(nerd_compact_duration_ms(9'950), "10s"_string);
    EXPECT_EQ(nerd_compact_duration_ms(125'000), "2m 05s"_string);
    EXPECT_EQ(nerd_compact_duration_ms(2 * 3'600'000 + 60'000), "2h 01m"_string);
}

TEST_CASE(status_and_load_chips)
{
    WebView::TabNavigationStats stats;
    EXPECT(!nerd_status_chip_text(stats).has_value());
    EXPECT(!nerd_load_time_chip_text(stats).has_value());

    stats.http_status_code = 200;
    stats.http_protocol = "h3"_string;
    EXPECT_EQ(nerd_status_chip_text(stats), "H3 200"_string);
    EXPECT_EQ(nerd_status_tone(stats), NerdStatusTone::Neutral);

    stats.http_protocol = "h2"_string;
    stats.http_status_code = 304;
    EXPECT_EQ(nerd_status_chip_text(stats), "H2 304"_string);
    EXPECT_EQ(nerd_status_tone(stats), NerdStatusTone::RedirectOrCached);

    stats.http_protocol = "http/1.1"_string;
    stats.http_status_code = 404;
    EXPECT_EQ(nerd_status_chip_text(stats), "H1 404"_string);
    EXPECT_EQ(nerd_status_tone(stats), NerdStatusTone::ClientError);

    stats.http_status_code = 503;
    EXPECT_EQ(nerd_status_tone(stats), NerdStatusTone::ServerError);

    stats.http_status_code = 200;
    stats.cache_state = Requests::CacheState::Local;
    EXPECT_EQ(nerd_status_tone(stats), NerdStatusTone::RedirectOrCached);

    stats.http_protocol = {};
    EXPECT_EQ(nerd_status_chip_text(stats), "200"_string);

    stats.load_event_ms = 412;
    EXPECT_EQ(nerd_load_time_chip_text(stats), "412ms"_string);
    stats.load_event_ms = 1'400;
    EXPECT_EQ(nerd_load_time_chip_text(stats), "1.4s"_string);

    EXPECT_EQ(nerd_tls_version_display("TLSv1.3"sv), "TLS 1.3"_string);
    EXPECT_EQ(nerd_tls_version_display("TLSv1"sv), "TLS 1.0"_string);
    EXPECT_EQ(nerd_protocol_description("h2"sv), "HTTP/2 (ALPN h2)"_string);
    EXPECT(!nerd_protocol_description(""sv).has_value());
}

static Requests::RequestTimingInfo tls_timing()
{
    Requests::RequestTimingInfo timing;
    timing.domain_lookup_start_microseconds = 1'000;
    timing.domain_lookup_end_microseconds = 13'000;
    timing.connect_start_microseconds = 13'000;
    timing.secure_connect_start_microseconds = 37'000;
    timing.connect_end_microseconds = 68'000;
    timing.request_start_microseconds = 68'000;
    timing.response_start_microseconds = 253'000;
    timing.response_end_microseconds = 413'000;
    timing.encoded_body_size = 1'200'000;
    return timing;
}

TEST_CASE(waterfall_from_a_new_tls_connection)
{
    auto timing = tls_timing();
    auto segments = nerd_waterfall_segments(timing);
    // NB: The waterfall shows only what derive_request_timing_phases() measured, starting at the first phase.
    auto phases = Requests::derive_request_timing_phases(timing);
    EXPECT(phases.tls_microseconds.has_value());
    EXPECT_EQ(segments.size(), 5u);
    EXPECT_EQ(segments[0], (NerdWaterfallSegment { NerdWaterfallPhase::DNS, 0, 12'000 }));
    EXPECT_EQ(segments[1].phase, NerdWaterfallPhase::TCP);
    EXPECT_EQ(segments[1].start_microseconds, 12'000);
    EXPECT_EQ(segments[1].duration_microseconds, *phases.tcp_microseconds);
    EXPECT_EQ(segments[2].phase, NerdWaterfallPhase::TLS);
    EXPECT_EQ(segments[2].duration_microseconds, *phases.tls_microseconds);
    EXPECT_EQ(segments[3], (NerdWaterfallSegment { NerdWaterfallPhase::Waiting, 67'000, 185'000 }));
    EXPECT_EQ(segments[4], (NerdWaterfallSegment { NerdWaterfallPhase::Download, 252'000, 160'000 }));

    WebView::TabNavigationStats stats;
    stats.document_timing = timing;
    EXPECT_EQ(nerd_timing_breakdown_text(stats), "DNS 12ms · TCP 24ms · TLS 31ms · TTFB 185ms · Body 160ms · 1.2 MB"_string);
    EXPECT_EQ(nerd_waterfall_text_equivalent(segments), "DNS 12 ms, TCP 24 ms, TLS 31 ms, time to first byte 185 ms, body 160 ms; 412 ms in all"_string);
}

TEST_CASE(waterfall_leaves_out_unmeasured_phases)
{
    // NB: A reused connection has no DNS, TCP or TLS phase, and none is shown as 0.
    Requests::RequestTimingInfo reused;
    reused.request_start_microseconds = 5'000;
    reused.response_start_microseconds = 25'000;
    reused.response_end_microseconds = 30'000;
    auto segments = nerd_waterfall_segments(reused);
    EXPECT_EQ(segments.size(), 2u);
    EXPECT_EQ(segments[0], (NerdWaterfallSegment { NerdWaterfallPhase::Waiting, 0, 20'000 }));
    EXPECT_EQ(segments[1], (NerdWaterfallSegment { NerdWaterfallPhase::Download, 20'000, 5'000 }));

    WebView::TabNavigationStats stats;
    stats.document_timing = reused;
    EXPECT_EQ(nerd_timing_breakdown_text(stats), "TTFB 20ms · Body 5ms"_string);

    // NB: A response from the disk cache has no measured phase at all.
    stats.document_timing = Requests::RequestTimingInfo {};
    EXPECT(!nerd_timing_breakdown_text(stats).has_value());
    EXPECT(nerd_waterfall_segments({}).is_empty());
    EXPECT_EQ(nerd_waterfall_text_equivalent({}), "No timing measured"_string);
}

TEST_CASE(full_tab_tooltip)
{
    auto tooltip = nerd_tab_tooltip(loaded_tab());
    EXPECT_EQ(tooltip.header.size(), 2u);
    EXPECT_EQ(tooltip.header[0], "GitHub — Ladyflock/Ladyflock"_string);
    EXPECT_EQ(tooltip.header[1], "https://github.com/Ladyflock/Ladyflock  ·  Identity: default"_string);

    Vector<NerdTooltipRow> expected {
        { "Process"_string, "PID 41202 (WebContent, isolated) · 2 OOP frames"_string },
        { "Memory"_string, "64.2 MB (Peak 81.0 MB · 1.6% of limit)"_string },
        { "Compute"_string, "CPU 3.4% · FPS 60 (paint 0.8 ms) · 7 layers (GPU)"_string },
        { "Network"_string, "h2 200 (Miss) · ↓ 12 KB/s ↑ 1 KB/s · 4.2 MB total (38 req, 6 blocked)"_string },
        { "Engine"_string, "DOM 1,842 nodes · GC 18.4 MB (shared heap) · Load 412 ms · Standards · UTF-8"_string },
        { "Lifecycle"_string, "Hidden · Eligible for unload in 1h 42m"_string },
    };
    EXPECT_EQ(tooltip.rows, expected);

    auto text = nerd_tab_tooltip_text(loaded_tab());
    EXPECT(text.starts_with_bytes("GitHub — Ladyflock/Ladyflock\nhttps://github.com/Ladyflock/Ladyflock  ·  Identity: default\n\nProcess  PID 41202"sv));
    EXPECT(!text.contains("N/A"sv));
}

TEST_CASE(tooltip_notes_shared_processes_and_protection)
{
    auto snapshot = loaded_tab();
    snapshot.performance->other_tabs_sharing_processes = 2;
    snapshot.performance->seconds_until_discarded = {};
    snapshot.performance->discard_blockers = WebView::DiscardBlockers::Visible | WebView::DiscardBlockers::PlayingAudio;
    snapshot.is_visible = true;
    auto tooltip = nerd_tab_tooltip(snapshot);
    EXPECT_EQ(tooltip.rows[0].value, "PID 41202 (shared with 2 other tabs — RAM/CPU include shared process) · 2 OOP frames"_string);
    EXPECT_EQ(tooltip.rows[1].value, "64.2 MB* (Peak 81.0 MB · 1.6% of limit)"_string);
    EXPECT(tooltip.rows[2].value.starts_with_bytes("CPU 3.4%*"sv));
    EXPECT_EQ(tooltip.rows.last().value, "Visible · Protected: playing audio"_string);

    snapshot.performance->other_tabs_sharing_processes = 1;
    EXPECT(nerd_tab_tooltip(snapshot).rows[0].value.starts_with_bytes("PID 41202 (shared with 1 other tab —"sv));
}

TEST_CASE(tooltip_omits_what_was_not_measured)
{
    // NB: A built-in page has no HTTP response, and a background tab has no renderer figures yet.
    auto snapshot = loaded_tab();
    snapshot.url = "about:settings"_string;
    snapshot.navigation = {};
    snapshot.renderer = {};
    snapshot.compositor = {};
    snapshot.blocked_request_count = {};
    snapshot.memory_limit_bytes = 0;
    auto tooltip = nerd_tab_tooltip(snapshot);
    for (auto const& row : tooltip.rows) {
        EXPECT_NE(row.label, "Engine"_string);
        EXPECT(!row.value.contains("of limit"sv));
        EXPECT(!row.value.contains("req"sv));
        EXPECT(!row.value.contains("layers"sv));
    }
    EXPECT_EQ(tooltip.rows[3], (NerdTooltipRow { "Network"_string, "↓ 12 KB/s ↑ 1 KB/s · 4.2 MB total"_string }));

    // NB: Without the tab statistics, only what the view knows is left.
    snapshot.performance = {};
    tooltip = nerd_tab_tooltip(snapshot);
    EXPECT_EQ(tooltip.rows.size(), 2u);
    EXPECT_EQ(tooltip.rows[0], (NerdTooltipRow { "Process"_string, "PID 41202 (WebContent)"_string }));
    EXPECT_EQ(tooltip.rows[1], (NerdTooltipRow { "Lifecycle"_string, "Hidden"_string }));
}

TEST_CASE(tooltip_of_a_tab_without_a_renderer)
{
    auto snapshot = loaded_tab();
    snapshot.title = "Wikipedia — Ladybird"_string;
    snapshot.url = "https://en.wikipedia.org/wiki/Ladybird"_string;
    snapshot.scope = {};
    snapshot.lifecycle = NerdTabLifecycle::Discarded;
    EXPECT_EQ(nerd_tab_tooltip_text(snapshot), "Wikipedia — Ladybird\nhttps://en.wikipedia.org/wiki/Ladybird\nDiscarded · No live renderer · Click to restore session history"_string);
    EXPECT(nerd_tab_tooltip(snapshot).rows.is_empty());

    snapshot.lifecycle = NerdTabLifecycle::Deferred;
    EXPECT_EQ(nerd_tab_tooltip(snapshot).header.size(), 3u);
    EXPECT(nerd_tab_tooltip(snapshot).rows.is_empty());
}

TEST_CASE(tab_diagnostics)
{
    auto snapshot = loaded_tab();
    auto text = nerd_tab_diagnostics_text(snapshot);
    EXPECT(text.starts_with_bytes("Title: GitHub — Ladyflock/Ladyflock\nURL: https://github.com/Ladyflock/Ladyflock\nIdentity: default\nState: loaded, hidden\nChild ID: 7\n"sv));
    EXPECT(text.contains("Process: PID 41202"sv));
    EXPECT(text.contains("GC (shared heap): "sv));
    EXPECT(!text.ends_with_bytes("\n"sv));

    auto json = MUST(JsonValue::from_string(nerd_tab_diagnostics_json(snapshot)));
    EXPECT(json.is_object());
    auto const& object = json.as_object();
    EXPECT_EQ(object.get_string("url"sv).value(), "https://github.com/Ladyflock/Ladyflock"_string);
    EXPECT_EQ(object.get_integer<i64>("pid"sv).value(), 41202);
    EXPECT_EQ(object.get_integer<u64>("childId"sv).value(), 7u);
    EXPECT_EQ(object.get_object("network"sv)->get_integer<u32>("status"sv).value(), 200u);
    EXPECT_EQ(object.get_object("engine"sv)->get_object("gc"sv)->get_bool("sharedHeap"sv).value(), true);
    EXPECT_EQ(object.get_integer<u32>("blockedRequests"sv).value(), 6u);

    // NB: Fields that were not measured are left out rather than written as null.
    snapshot.renderer = {};
    snapshot.navigation = {};
    auto sparse = MUST(JsonValue::from_string(nerd_tab_diagnostics_json(snapshot)));
    EXPECT(!sparse.as_object().has("engine"sv));
    EXPECT(!sparse.as_object().has("network"sv));
}

TEST_CASE(hovered_link_tags)
{
    auto parse = [](StringView url) { return URL::Parser::basic_parse(url).release_value(); };
    auto page = parse("https://example.com/"sv);

    EXPECT(nerd_hover_link_tags(parse("https://example.com/a"sv), page, 0).is_empty());
    EXPECT_EQ(nerd_hover_link_tags(parse("https://other.org/"sv), page, 0), (Vector<NerdHoverTag> { { "[ext]"_string, false } }));
    EXPECT_EQ(nerd_hover_link_tags(parse("http://example.com/"sv), page, 0), (Vector<NerdHoverTag> { { "[ext]"_string, false }, { "[http]"_string, true } }));
    EXPECT_EQ(nerd_hover_link_tags(parse("javascript:void(0)"sv), page, 0), (Vector<NerdHoverTag> { { "[js]"_string, false } }));
    EXPECT_EQ(nerd_hover_link_tags(parse("mailto:a@example.com"sv), page, 0), (Vector<NerdHoverTag> { { "[mailto]"_string, false } }));
    EXPECT_EQ(nerd_hover_link_tags(parse("https://example.com/?utm_source=x"sv), page, 1), (Vector<NerdHoverTag> { { "[-1 tracking parameter]"_string, false } }));
    EXPECT_EQ(nerd_hover_link_tags(parse("https://example.com/?a&b"sv), page, 2), (Vector<NerdHoverTag> { { "[-2 tracking parameters]"_string, false } }));
    // NB: A link from a page that is not on the web has no origin to compare with.
    EXPECT(nerd_hover_link_tags(parse("http://example.com/"sv), parse("about:blank"sv), 0).is_empty());
}

TEST_CASE(demand_follows_nerd_mode_visibility_and_settings)
{
    auto all = NerdStatsDemand::TabStats | NerdStatsDemand::BrowserSummary | NerdStatsDemand::Navigation | NerdStatsDemand::Renderer | NerdStatsDemand::Compositor;
    NerdDemandSettings on { .nerd_mode = true, .collect_renderer_stats = true };
    NerdDemandSettings off { .nerd_mode = false, .collect_renderer_stats = true };
    NerdDemandSettings without_renderer { .nerd_mode = true, .collect_renderer_stats = false };

    EXPECT_EQ(nerd_browser_demand(all, on), NerdStatsDemand::TabStats | NerdStatsDemand::BrowserSummary);
    EXPECT_EQ(nerd_browser_demand(all, off), NerdStatsDemand::None);
    EXPECT_EQ(nerd_view_demand(all, true, on), NerdStatsDemand::Navigation | NerdStatsDemand::Renderer | NerdStatsDemand::Compositor);
    // NB: A hidden view keeps its navigation figures (Tier 2), and only the renderer's and compositor's wait for it to show.
    EXPECT_EQ(nerd_view_demand(all, false, on), NerdStatsDemand::Navigation);
    EXPECT_EQ(nerd_view_demand(NerdStatsDemand::Renderer | NerdStatsDemand::Compositor, false, on), NerdStatsDemand::None);
    EXPECT_EQ(nerd_view_demand(all, false, off), NerdStatsDemand::None);
    EXPECT_EQ(nerd_view_demand(all, true, off), NerdStatsDemand::None);
    EXPECT_EQ(nerd_view_demand(all, true, without_renderer), NerdStatsDemand::Navigation | NerdStatsDemand::Compositor);
    EXPECT_EQ(nerd_view_demand(NerdStatsDemand::TabStats, true, on), NerdStatsDemand::None);
}

TEST_CASE(merged_demand_follows_visible_views)
{
    NerdDemandSettings on { .nerd_mode = true, .collect_renderer_stats = true };
    auto strip = NerdStatsDemand::TabStats | NerdStatsDemand::BrowserSummary | NerdStatsDemand::Navigation | NerdStatsDemand::Renderer | NerdStatsDemand::Compositor;
    auto view_kinds = NerdStatsDemand::Navigation | NerdStatsDemand::Renderer | NerdStatsDemand::Compositor;
    auto browser_kinds = NerdStatsDemand::TabStats | NerdStatsDemand::BrowserSummary;

    // NB: Window 1 shows a split view of views 10 and 11 and hides 12. Window 2 is minimized, so none of its views is
    //     visible.
    Vector<NerdViewInput> views {
        { .view_id = 10, .window_key = 1, .is_visible = true },
        { .view_id = 11, .window_key = 1, .is_visible = true },
        { .view_id = 12, .window_key = 1, .is_visible = false },
        { .view_id = 20, .window_key = 2, .is_visible = false },
    };
    Vector<NerdInterestInput> interests {
        { .target = NerdInterestTarget::Window, .window_key = 1, .view_id = {}, .demand = strip, .is_active = true },
    };
    auto merged = nerd_merge_demand(interests, views, on);
    EXPECT_EQ(merged.browser, browser_kinds);
    EXPECT_EQ(merged.views.size(), 3u);
    EXPECT(merged.views.get(10) == (view_kinds));
    EXPECT(merged.views.get(11) == (view_kinds));
    // NB: The window's background tab keeps only its navigation figures, for its tooltip and diagnostics.
    EXPECT(merged.views.get(12) == (NerdStatsDemand::Navigation));

    // NB: A minimized or hidden window asks for nothing, not even the browser-wide figures.
    interests = { { .target = NerdInterestTarget::Window, .window_key = 2, .view_id = {}, .demand = strip, .is_active = true } };
    merged = nerd_merge_demand(interests, views, on);
    EXPECT_EQ(merged.browser, NerdStatsDemand::None);
    EXPECT(merged.views.is_empty());

    // NB: A surface of one tab counts only while the tab shows, and a deferred tab has no view to ask of.
    interests = {
        { .target = NerdInterestTarget::Tab, .window_key = 0, .view_id = 12, .demand = strip, .is_active = true },
        { .target = NerdInterestTarget::Tab, .window_key = 0, .view_id = {}, .demand = strip, .is_active = true },
    };
    merged = nerd_merge_demand(interests, views, on);
    EXPECT_EQ(merged.browser, NerdStatsDemand::None);
    EXPECT(merged.views.is_empty());
    interests = { { .target = NerdInterestTarget::Tab, .window_key = 0, .view_id = 11, .demand = NerdStatsDemand::Navigation, .is_active = true } };
    merged = nerd_merge_demand(interests, views, on);
    EXPECT(merged.views.get(11) == (NerdStatsDemand::Navigation));
    EXPECT_EQ(merged.views.size(), 1u);

    // NB: Interests merge, and an inactive one counts for nothing.
    interests = {
        { .target = NerdInterestTarget::Tab, .window_key = 0, .view_id = 10, .demand = NerdStatsDemand::Navigation, .is_active = true },
        { .target = NerdInterestTarget::Window, .window_key = 1, .view_id = {}, .demand = NerdStatsDemand::Compositor, .is_active = true },
        { .target = NerdInterestTarget::Global, .window_key = 0, .view_id = {}, .demand = NerdStatsDemand::BrowserSummary, .is_active = false },
        { .target = NerdInterestTarget::Global, .window_key = 0, .view_id = {}, .demand = NerdStatsDemand::TabStats, .is_active = true },
    };
    merged = nerd_merge_demand(interests, views, on);
    EXPECT_EQ(merged.browser, NerdStatsDemand::TabStats);
    EXPECT(merged.views.get(10) == (NerdStatsDemand::Navigation | NerdStatsDemand::Compositor));
    EXPECT(merged.views.get(11) == (NerdStatsDemand::Compositor));

    // NB: A global surface does not need a visible window.
    interests = { { .target = NerdInterestTarget::Global, .window_key = 0, .view_id = {}, .demand = NerdStatsDemand::BrowserSummary, .is_active = true } };
    EXPECT_EQ(nerd_merge_demand(interests, {}, on).browser, NerdStatsDemand::BrowserSummary);

    // NB: Releasing the last interest asks for nothing, and so does Nerd Mode turning off.
    merged = nerd_merge_demand({}, views, on);
    EXPECT_EQ(merged.browser, NerdStatsDemand::None);
    EXPECT(merged.views.is_empty());
    interests = { { .target = NerdInterestTarget::Window, .window_key = 1, .view_id = {}, .demand = strip, .is_active = true } };
    merged = nerd_merge_demand(interests, views, { .nerd_mode = false, .collect_renderer_stats = true });
    EXPECT_EQ(merged.browser, NerdStatsDemand::None);
    EXPECT(merged.views.is_empty());
    merged = nerd_merge_demand(interests, views, { .nerd_mode = true, .collect_renderer_stats = false });
    EXPECT(merged.views.get(10) == (NerdStatsDemand::Navigation | NerdStatsDemand::Compositor));
}

TEST_CASE(a_window_repaints_once_an_interval)
{
    EXPECT_EQ(nerd_emission_delay_ms({}, 500), nerd_burst_coalescing_ms);
    EXPECT_EQ(nerd_emission_delay_ms(600, 500), nerd_burst_coalescing_ms);
    EXPECT_EQ(nerd_emission_delay_ms(100, 500), 400u);
    EXPECT_EQ(nerd_emission_delay_ms(490, 500), nerd_burst_coalescing_ms);
    EXPECT_EQ(nerd_emission_delay_ms(0, 250), 250u);
    EXPECT_EQ(nerd_emission_delay_ms(1'000, 5'000), 4'000u);
}

TEST_CASE(pressure_follows_the_most_constrained_process)
{
    WebView::TabPerformanceStats stats;
    stats.memory_bytes = 120 * MiB;
    stats.most_constrained_process_memory_bytes = 60 * MiB;
    // NB: Two renderers of 60 MiB under a 100 MiB limit each are both at 60%, which is not near the limit.
    EXPECT_EQ(nerd_pressure_level(stats, {}, 100 * MiB), PressureLevel::Normal);
    stats.most_constrained_process_memory_bytes = 75 * MiB;
    EXPECT_EQ(nerd_pressure_level(stats, {}, 100 * MiB), PressureLevel::High);

    stats.most_constrained_process_memory_bytes = 60 * MiB;
    stats.frames_per_second = 20;
    EXPECT_EQ(nerd_pressure_level(stats, {}, 0), PressureLevel::Normal);
    WebView::RendererNerdStats animating;
    animating.active_animations_count = 1;
    EXPECT_EQ(nerd_pressure_level(stats, animating, 0), PressureLevel::Warm);

    EXPECT_EQ(nerd_pressure_description(PressureLevel::Normal), "Normal"sv);
    EXPECT(nerd_pressure_description(PressureLevel::Warm).starts_with("Warm"sv));
    EXPECT(nerd_pressure_description(PressureLevel::High).starts_with("High"sv));
}

static constexpr WebView::ColorTheme all_color_themes[] = {
#define __ENUMERATE_COLOR_THEME(name, string) WebView::ColorTheme::name,
    ENUMERATE_COLOR_THEMES(__ENUMERATE_COLOR_THEME)
#undef __ENUMERATE_COLOR_THEME
};

// NB: Pressure and status colors sit on the strip, the toolbar, the sidebar and floating panels, in every color theme,
//     both appearances and the private chrome.
static void expect_legible_on(QColor const& background, QColor const& text_color)
{
    for (auto level : { PressureLevel::Warm, PressureLevel::High }) {
        auto text = nerd_pressure_color(level, background, NerdInk::Text);
        auto mark = nerd_pressure_color(level, background, NerdInk::Mark);
        EXPECT(text.has_value() && mark.has_value());
        EXPECT(Theme::contrast_ratio(*text, background) >= 4.5f);
        EXPECT(Theme::contrast_ratio(*mark, background) >= 3.0f);
    }
    EXPECT(!nerd_pressure_color(PressureLevel::Normal, background, NerdInk::Text).has_value());
    auto muted = nerd_muted_text_color(text_color, background);
    EXPECT(Theme::contrast_ratio(muted, background) >= 4.5f);
    for (auto tone : { NerdStatusTone::Neutral, NerdStatusTone::RedirectOrCached, NerdStatusTone::ClientError, NerdStatusTone::ServerError })
        EXPECT(Theme::contrast_ratio(nerd_status_color(tone, muted, background), background) >= 4.5f);
}

TEST_CASE(pressure_and_status_colors_are_legible_in_every_theme)
{
    ScopeGuard restore_theme = [] {
        Theme::set_interface_theme(WebView::ThemePreference::System);
        Theme::set_color_theme(WebView::ColorTheme::Neutral);
    };
    QWidget private_window;
    Theme::mark_private_window(private_window);

    for (auto theme : all_color_themes) {
        Theme::set_color_theme(theme);
        for (auto appearance : { WebView::ThemePreference::Light, WebView::ThemePreference::Dark }) {
            Theme::set_interface_theme(appearance);
            auto const& chrome = Theme::chrome();
            for (auto const& background : { chrome.strip, chrome.toolbar, chrome.sidebar })
                expect_legible_on(background, chrome.text);
            expect_legible_on(Theme::panel().surface, Theme::panel().text);
            auto const& private_chrome = Theme::chrome(private_window);
            for (auto const& background : { private_chrome.strip, private_chrome.toolbar, private_chrome.sidebar })
                expect_legible_on(background, private_chrome.text);
        }
    }
}
