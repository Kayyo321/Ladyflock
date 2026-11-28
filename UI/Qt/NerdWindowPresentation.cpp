/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/StringBuilder.h>
#include <LibWebView/ProcessManager.h>
#include <UI/Qt/NerdWindowPresentation.h>
#include <UI/Qt/BrandColors.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Theme.h>

#include <QFontMetrics>
#include <QString>

namespace Ladybird {

using WebView::NerdStatsDemand;

static constexpr StringView separator = " · "sv;

static String join(Vector<String> const& parts, StringView between)
{
    StringBuilder builder;
    builder.join(between, parts);
    return MUST(builder.to_string());
}

static constexpr Array<NerdStripSegmentID, nerd_strip_segment_count> s_segment_ids {
    NerdStripSegmentID::CPU,
    NerdStripSegmentID::Memory,
    NerdStripSegmentID::GC,
    NerdStripSegmentID::Network,
    NerdStripSegmentID::FPS,
    NerdStripSegmentID::DOM,
    NerdStripSegmentID::Layers,
    NerdStripSegmentID::PID,
    NerdStripSegmentID::Navigation,
    NerdStripSegmentID::All,
};

ReadonlySpan<NerdStripSegmentID> nerd_strip_segment_ids()
{
    return s_segment_ids.span();
}

StringView nerd_strip_segment_name(NerdStripSegmentID id)
{
    switch (id) {
    case NerdStripSegmentID::CPU:
        return "CPU"sv;
    case NerdStripSegmentID::Memory:
        return "Memory"sv;
    case NerdStripSegmentID::GC:
        return "Renderer heap"sv;
    case NerdStripSegmentID::Network:
        return "Network"sv;
    case NerdStripSegmentID::FPS:
        return "Frame rate"sv;
    case NerdStripSegmentID::DOM:
        return "DOM nodes"sv;
    case NerdStripSegmentID::Layers:
        return "Compositor layers"sv;
    case NerdStripSegmentID::PID:
        return "Process"sv;
    case NerdStripSegmentID::Navigation:
        return "Protocol and load time"sv;
    case NerdStripSegmentID::All:
        return "Browser total"sv;
    }
    VERIFY_NOT_REACHED();
}

NerdStripSegmentSet NerdStripSegmentSet::all()
{
    NerdStripSegmentSet set;
    for (auto id : s_segment_ids)
        set.set(id, true);
    return set;
}

void NerdStripSegmentSet::set(NerdStripSegmentID id, bool shown)
{
    if (shown)
        m_bits |= bit(id);
    else
        m_bits &= ~bit(id);
}

NerdStatsDemand nerd_strip_demand(NerdStripSegmentSet segments)
{
    // NB: CPU and memory always show, and they come with the tab statistics, as do the network, frame rate and PID.
    auto demand = NerdStatsDemand::TabStats;
    if (segments.contains(NerdStripSegmentID::GC) || segments.contains(NerdStripSegmentID::DOM))
        demand |= NerdStatsDemand::Renderer;
    // The frame rate's tooltip shows the compositor's frame times.
    if (segments.contains(NerdStripSegmentID::Layers) || segments.contains(NerdStripSegmentID::FPS))
        demand |= NerdStatsDemand::Compositor;
    if (segments.contains(NerdStripSegmentID::Navigation))
        demand |= NerdStatsDemand::Navigation;
    if (segments.contains(NerdStripSegmentID::All))
        demand |= NerdStatsDemand::BrowserSummary;
    return demand;
}

NerdStripVisibility nerd_strip_visibility(bool nerd_mode, bool show_toolbar_strip, bool show_tab_performance_monitor, bool toolbar_is_visible)
{
    auto uses_nerd_layout = nerd_mode && show_toolbar_strip;
    auto wanted = uses_nerd_layout || show_tab_performance_monitor;
    return { .row_is_visible = wanted && toolbar_is_visible, .uses_nerd_layout = uses_nerd_layout };
}

String NerdStripSegment::text() const
{
    StringBuilder builder;
    builder.append(label);
    if (runs.is_empty()) {
        if (!label.is_empty())
            builder.append(' ');
        builder.append("—"sv);
        return MUST(builder.to_string());
    }
    for (size_t i = 0; i < runs.size(); ++i) {
        if (i == 0 && !label.is_empty())
            builder.append(' ');
        builder.append(runs[i].text);
    }
    return MUST(builder.to_string());
}

QColor nerd_strip_ink_color(NerdStripInk ink, QColor const& text, QColor const& background)
{
    auto dark = background.lightnessF() < 0.5;
    auto muted = nerd_muted_text_color(text, background);
    switch (ink) {
    case NerdStripInk::Text:
        return Theme::with_minimum_contrast(text, background, 4.5f);
    case NerdStripInk::Muted:
        return muted;
    case NerdStripInk::Warm:
        return nerd_pressure_color(WebView::PressureLevel::Warm, background, NerdInk::Text).value_or(text);
    case NerdStripInk::High:
        return nerd_pressure_color(WebView::PressureLevel::High, background, NerdInk::Text).value_or(text);
    // NB: The arrows keep the legacy monitor's slate blue and violet, held to the contrast of text.
    case NerdStripInk::Download:
        return Theme::with_minimum_contrast(QColor(dark ? BrandColors::SlateBlue100 : BrandColors::SlateBlue900), background, 4.5f);
    case NerdStripInk::Upload:
        return Theme::with_minimum_contrast(QColor(dark ? BrandColors::Violet50 : BrandColors::Violet900), background, 4.5f);
    case NerdStripInk::RedirectOrCached:
        return nerd_status_color(NerdStatusTone::RedirectOrCached, muted, background);
    case NerdStripInk::ClientError:
        return nerd_status_color(NerdStatusTone::ClientError, muted, background);
    case NerdStripInk::ServerError:
        return nerd_status_color(NerdStatusTone::ServerError, muted, background);
    }
    VERIFY_NOT_REACHED();
}

static NerdStripInk ink_for_pressure(Optional<WebView::PressureLevel> level)
{
    if (!level.has_value())
        return NerdStripInk::Text;
    switch (*level) {
    case WebView::PressureLevel::Normal:
        return NerdStripInk::Text;
    case WebView::PressureLevel::Warm:
        return NerdStripInk::Warm;
    case WebView::PressureLevel::High:
        return NerdStripInk::High;
    }
    VERIFY_NOT_REACHED();
}

static NerdStripInk ink_for_status(NerdStatusTone tone)
{
    switch (tone) {
    case NerdStatusTone::Neutral:
        return NerdStripInk::Text;
    case NerdStatusTone::RedirectOrCached:
        return NerdStripInk::RedirectOrCached;
    case NerdStatusTone::ClientError:
        return NerdStripInk::ClientError;
    case NerdStatusTone::ServerError:
        return NerdStripInk::ServerError;
    }
    VERIFY_NOT_REACHED();
}

// The pressure of a figure on its own, so that the value that crossed a threshold is the one tinted.
static WebView::PressureLevel cpu_pressure(double percent)
{
    if (percent >= WebView::nerd_mode_high_cpu_percent)
        return WebView::PressureLevel::High;
    if (percent >= WebView::nerd_mode_warm_cpu_percent)
        return WebView::PressureLevel::Warm;
    return WebView::PressureLevel::Normal;
}

static WebView::PressureLevel memory_pressure(WebView::TabPerformanceStats const& stats, u64 limit)
{
    WebView::PressureInputs inputs;
    inputs.memory_bytes = stats.memory_bytes;
    Array<u64, 1> contributing { stats.most_constrained_process_memory_bytes.value_or(stats.memory_bytes.value_or(0)) };
    inputs.contributing_process_memory_bytes = contributing.span();
    inputs.web_content_memory_limit_bytes = limit;
    return WebView::pressure_level(inputs);
}

// What a tinted value means in words, for its tooltip and accessible name (NerdMode.md §7).
static Optional<StringView> pressure_words(WebView::PressureLevel level)
{
    switch (level) {
    case WebView::PressureLevel::Normal:
        return {};
    case WebView::PressureLevel::Warm:
        return "warm"sv;
    case WebView::PressureLevel::High:
        return "high"sv;
    }
    VERIFY_NOT_REACHED();
}

static Optional<WebView::PressureLevel> pressure_of(NerdStripSegment const& segment)
{
    for (auto const& run : segment.runs) {
        if (run.ink == NerdStripInk::Warm)
            return WebView::PressureLevel::Warm;
        if (run.ink == NerdStripInk::High)
            return WebView::PressureLevel::High;
    }
    return {};
}

static String shared_note(u32 other_tabs)
{
    if (other_tabs == 1)
        return "* Includes processes shared with 1 other tab"_string;
    return MUST(String::formatted("* Includes processes shared with {} other tabs", other_tabs));
}

static String milliseconds_from_microseconds(u64 microseconds)
{
    return nerd_latency_text(AK::Duration::from_microseconds(static_cast<i64>(microseconds)));
}

static String lines(Vector<String> const& parts)
{
    return join(parts, "\n"sv);
}

// NB: A scope that cannot be established may see nothing that names or counts other sessions' work.
static NerdScopePolicy policy_of(Optional<NerdScopeKind> scope)
{
    if (!scope.has_value())
        return {};
    return nerd_scope_policy(*scope);
}

static StringView task_manager_unavailable_reason(Optional<NerdScopeKind> scope)
{
    if (!scope.has_value())
        return "This window's browsing scope is not known yet, so it does not link to the Task Manager"sv;
    switch (*scope) {
    case NerdScopeKind::Default:
        return {};
    case NerdScopeKind::NamedIdentity:
        return "The Task Manager shows every identity's processes, so this window links to it only from the default identity"sv;
    case NerdScopeKind::Private:
        return "The Task Manager shows every session's processes, so private windows do not link to it"sv;
    }
    VERIFY_NOT_REACHED();
}

static String accessible_name_for(NerdStripSegment const& segment)
{
    StringBuilder builder;
    builder.append(nerd_strip_segment_name(segment.id));
    builder.append(": "sv);
    if (segment.runs.is_empty()) {
        builder.append("no reading yet"sv);
    } else {
        for (auto const& run : segment.runs)
            builder.append(run.text);
    }
    if (auto level = pressure_of(segment); level.has_value())
        builder.appendff(", {} pressure", *pressure_words(*level));
    return MUST(builder.to_string());
}

static NerdStripSegment make_segment(NerdStripSegmentID id, StringView label, NerdStripAction action = NerdStripAction::None, bool action_is_available = false)
{
    NerdStripSegment segment;
    segment.id = id;
    segment.label = label;
    segment.action = action;
    segment.action_is_available = action_is_available;
    return segment;
}

static NerdStripSegment cpu_segment(TabNerdSnapshot const& tab)
{
    auto segment = make_segment(NerdStripSegmentID::CPU, "CPU"sv);
    Vector<String> tooltip;
    if (tab.performance.has_value() && tab.performance->cpu_percent.has_value()) {
        auto percent = *tab.performance->cpu_percent;
        auto mark = tab.shares_processes() ? "*"sv : ""sv;
        segment.runs.append({ MUST(String::formatted("{:.1f}%{}", percent, mark)), ink_for_pressure(cpu_pressure(percent)) });
        tooltip.append(MUST(String::formatted("CPU {:.1f}% of one core", percent)));
    } else {
        tooltip.append("CPU: no reading yet"_string);
    }
    if (auto level = pressure_of(segment); level.has_value())
        tooltip.append(MUST(String::from_utf8(nerd_pressure_description(*level))));
    if (tab.shares_processes())
        tooltip.append(shared_note(tab.performance->other_tabs_sharing_processes));
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment memory_segment(TabNerdSnapshot const& tab)
{
    auto segment = make_segment(NerdStripSegmentID::Memory, "MEM"sv);
    Vector<String> tooltip;
    if (tab.performance.has_value() && tab.performance->memory_bytes.has_value()) {
        auto const& performance = *tab.performance;
        auto mark = tab.shares_processes() ? "*"sv : ""sv;
        segment.runs.append({ MUST(String::formatted("{}{}", WebView::format_performance_bytes(*performance.memory_bytes), mark)), ink_for_pressure(memory_pressure(performance, tab.memory_limit_bytes)) });
        tooltip.append(MUST(String::formatted("Memory {}", WebView::format_performance_bytes(*performance.memory_bytes))));
        if (performance.peak_memory_bytes.has_value())
            tooltip.append(MUST(String::formatted("Peak {}", WebView::format_performance_bytes(*performance.peak_memory_bytes))));
        auto constrained = performance.most_constrained_process_memory_bytes.value_or(*performance.memory_bytes);
        if (auto percent = WebView::percent_of_memory_limit(constrained, tab.memory_limit_bytes); percent.has_value())
            tooltip.append(MUST(String::formatted("{:.1f}% of the {} limit of each process", *percent, WebView::format_performance_bytes(tab.memory_limit_bytes))));
        if (auto level = pressure_of(segment); level.has_value())
            tooltip.append(MUST(String::from_utf8(nerd_pressure_description(*level))));
        if (tab.shares_processes())
            tooltip.append(shared_note(performance.other_tabs_sharing_processes));
    } else {
        tooltip.append("Memory: no reading yet"_string);
    }
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment gc_segment(TabNerdSnapshot const& tab)
{
    auto segment = make_segment(NerdStripSegmentID::GC, "GC"sv);
    Vector<String> tooltip;
    if (tab.renderer.has_value()) {
        auto const& renderer = *tab.renderer;
        // NB: The heap belongs to the renderer thread, so another tab's pages may live in it too.
        auto mark = tab.shares_processes() ? "*"sv : ""sv;
        segment.runs.append({ MUST(String::formatted("{}{}", WebView::format_performance_bytes(renderer.gc_live_cell_bytes + renderer.gc_external_bytes), mark)), NerdStripInk::Text });
        tooltip.append("Renderer heap, shared by every page of this renderer"_string);
        tooltip.append(MUST(String::formatted("Live cells {} at the last collection", WebView::format_performance_bytes(renderer.gc_live_cell_bytes))));
        tooltip.append(MUST(String::formatted("External {}", WebView::format_performance_bytes(renderer.gc_external_bytes))));
        tooltip.append(MUST(String::formatted("Allocated since then {}", WebView::format_performance_bytes(renderer.gc_allocated_since_last_gc))));
        if (renderer.gc_threshold_bytes > 0)
            tooltip.append(MUST(String::formatted("Next collection at {}", WebView::format_performance_bytes(renderer.gc_threshold_bytes))));
        tooltip.append(MUST(String::formatted("{} collection{}{}last pause {}", WebView::format_grouped_count(renderer.gc_total_collections), renderer.gc_total_collections == 1 ? ""sv : "s"sv, separator, milliseconds_from_microseconds(renderer.gc_last_pause_microseconds))));
        if (renderer.gc_allocation_bytes_per_second > 0)
            tooltip.append(MUST(String::formatted("Allocating {}/s", WebView::format_performance_bytes(renderer.gc_allocation_bytes_per_second))));
    } else {
        tooltip.append("Renderer heap: no reading yet"_string);
    }
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment network_segment(TabNerdSnapshot const& tab)
{
    auto segment = make_segment(NerdStripSegmentID::Network, {});
    Vector<String> tooltip;
    if (tab.performance.has_value()) {
        auto const& performance = *tab.performance;
        segment.runs.append({ MUST(String::formatted("↓ {}/s", WebView::format_performance_bytes(performance.download_bytes_per_second))), NerdStripInk::Download });
        segment.runs.append({ MUST(String::formatted(" ↑ {}/s", WebView::format_performance_bytes(performance.upload_bytes_per_second))), NerdStripInk::Upload });
        tooltip.append(MUST(String::formatted("Download {}/s", WebView::format_performance_bytes(performance.download_bytes_per_second))));
        tooltip.append(MUST(String::formatted("Upload {}/s", WebView::format_performance_bytes(performance.upload_bytes_per_second))));
        if (performance.total_download_bytes.has_value() || performance.total_upload_bytes.has_value()) {
            tooltip.append(MUST(String::formatted("This document: {} down{}{} up", WebView::format_performance_bytes(performance.total_download_bytes.value_or(0)), separator, WebView::format_performance_bytes(performance.total_upload_bytes.value_or(0)))));
        } else if (performance.observed_download_bytes.has_value() || performance.observed_upload_bytes.has_value()) {
            tooltip.append(MUST(String::formatted("Seen since sampling began: {} down{}{} up", WebView::format_performance_bytes(performance.observed_download_bytes.value_or(0)), separator, WebView::format_performance_bytes(performance.observed_upload_bytes.value_or(0)))));
        }
        if (tab.shares_processes())
            tooltip.append(shared_note(performance.other_tabs_sharing_processes));
    } else {
        tooltip.append("Network: no reading yet"_string);
    }
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment fps_segment(TabNerdSnapshot const& tab, NerdStripInput const& input)
{
    auto segment = make_segment(NerdStripSegmentID::FPS, "FPS"sv);
    Vector<String> tooltip;
    if (tab.performance.has_value() && tab.performance->frames_per_second.has_value()) {
        auto fps = *tab.performance->frames_per_second;
        auto janky = fps < WebView::nerd_mode_warm_animation_frames_per_second && tab.renderer.has_value() && tab.renderer->active_animations_count > 0;
        segment.runs.append({ MUST(String::formatted("{:.0f}", fps)), janky ? NerdStripInk::Warm : NerdStripInk::Text });
        tooltip.append(MUST(String::formatted("{:.0f} frames a second", fps)));
        if (janky)
            tooltip.append("Warm: an animation runs at under 30 frames a second"_string);
    } else {
        tooltip.append("Frame rate: no frames presented lately"_string);
    }
    // NB: The compositor's frame time is its own paint and submit time, not the interval between frames.
    if (tab.compositor.has_value() && tab.compositor->last_frame_time_microseconds > 0)
        tooltip.append(MUST(String::formatted("Frame paint {}{}95th percentile {}", milliseconds_from_microseconds(tab.compositor->last_frame_time_microseconds), separator, milliseconds_from_microseconds(tab.compositor->p95_frame_time_microseconds))));
    Vector<String> display;
    if (input.display_refresh_rate.has_value())
        display.append(MUST(String::formatted("Display {:.0f} Hz", *input.display_refresh_rate)));
    if (tab.compositor.has_value())
        display.append(tab.compositor->hdr_active ? "HDR"_string : "SDR"_string);
    else if (input.display_shows_high_dynamic_range.has_value())
        display.append(*input.display_shows_high_dynamic_range ? "HDR display"_string : "SDR display"_string);
    if (!display.is_empty())
        tooltip.append(join(display, separator));
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment dom_segment(TabNerdSnapshot const& tab)
{
    auto segment = make_segment(NerdStripSegmentID::DOM, "DOM"sv, NerdStripAction::OpenInspector, true);
    Vector<String> tooltip;
    if (tab.renderer.has_value()) {
        auto const& renderer = *tab.renderer;
        auto partial = renderer.is_partial ? "≥"sv : ""sv;
        segment.runs.append({ MUST(String::formatted("{}{}", partial, WebView::format_compact_count(renderer.dom_node_count))), NerdStripInk::Text });
        tooltip.append(MUST(String::formatted("{}{} nodes{}{} elements", partial, WebView::format_grouped_count(renderer.dom_node_count), separator, WebView::format_grouped_count(renderer.dom_element_count))));
        tooltip.append(nerd_dom_count_coverage_text(renderer));
        if (renderer.is_partial)
            tooltip.append("Still counting a document that had loaded before"_string);
        tooltip.append(MUST(String::formatted("{} stylesheets{}{} iframes{}{} animations", renderer.stylesheet_count, separator, renderer.iframe_count, separator, renderer.active_animations_count)));
        tooltip.append(MUST(String::formatted("Style {}{}Layout {}{}Paint {}", milliseconds_from_microseconds(renderer.last_style_recalc_microseconds), separator,
            milliseconds_from_microseconds(renderer.last_layout_microseconds), separator, milliseconds_from_microseconds(renderer.last_paint_record_microseconds))));
        Vector<String> document;
        for (auto const& part : { renderer.quirks_mode, renderer.character_encoding, renderer.content_type }) {
            if (!part.is_empty())
                document.append(part);
        }
        if (!document.is_empty())
            tooltip.append(join(document, separator));
    } else {
        tooltip.append("DOM: no reading yet"_string);
    }
    tooltip.append("Click to open the Inspector"_string);
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment layers_segment(TabNerdSnapshot const& tab)
{
    auto segment = make_segment(NerdStripSegmentID::Layers, "LYR"sv, NerdStripAction::ToggleCompositorLayers, true);
    Vector<String> tooltip;
    if (tab.compositor.has_value()) {
        auto const& compositor = *tab.compositor;
        auto raster = compositor.uses_gpu_rasterization ? "GPU"sv : "CPU"sv;
        segment.runs.append({ MUST(String::formatted("{} {}", WebView::format_grouped_count(compositor.layer_count), raster)), NerdStripInk::Text });
        tooltip.append(MUST(String::formatted("{} compositor layer{}", WebView::format_grouped_count(compositor.layer_count), compositor.layer_count == 1 ? ""sv : "s"sv)));
        tooltip.append(MUST(String::formatted("Tiles rastered: {} last frame{}{} in all", compositor.tiles_rastered_last_frame, separator, WebView::format_grouped_count(compositor.tiles_rastered_total))));
        tooltip.append(MUST(String::formatted("{} rasterization{}", raster, compositor.uses_remote_layer ? " · shown through a remote layer"sv : ""sv)));
    } else {
        tooltip.append("Compositor layers: no frame presented yet"_string);
    }
    tooltip.append("Click to show or hide the compositor layers"_string);
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment pid_segment(TabNerdSnapshot const& tab, NerdStripInput const& input)
{
    auto links = policy_of(input.scope).task_manager_links;
    auto segment = make_segment(NerdStripSegmentID::PID, "PID"sv, NerdStripAction::OpenTaskManager, links && tab.child_id.has_value());
    Vector<String> tooltip;
    if (tab.pid.has_value()) {
        segment.runs.append({ String::number(*tab.pid), NerdStripInk::Text });
        tooltip.append(MUST(String::formatted("PID {} (WebContent)", *tab.pid)));
    } else {
        tooltip.append("Process: no reading yet"_string);
    }
    if (tab.performance.has_value()) {
        auto const& performance = *tab.performance;
        if (performance.process_count > 1 || performance.subframe_count > 0)
            tooltip.append(MUST(String::formatted("{} processes{}{} out-of-process frames", performance.process_count, separator, performance.subframe_count)));
        if (performance.other_tabs_sharing_processes == 1)
            tooltip.append("Shared with 1 other tab"_string);
        else if (performance.other_tabs_sharing_processes > 1)
            tooltip.append(MUST(String::formatted("Shared with {} other tabs", performance.other_tabs_sharing_processes)));
    }
    if (segment.action_is_available)
        tooltip.append("Click to show it in the Task Manager"_string);
    else if (!links)
        tooltip.append(MUST(String::from_utf8(task_manager_unavailable_reason(input.scope))));
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment navigation_segment(TabNerdSnapshot const& tab)
{
    auto segment = make_segment(NerdStripSegmentID::Navigation, {}, NerdStripAction::OpenSiteTechnicalDetails, true);
    Vector<String> tooltip;
    if (tab.navigation.has_value()) {
        auto const& navigation = *tab.navigation;
        if (auto status = nerd_status_chip_text(navigation); status.has_value()) {
            segment.runs.append({ status.release_value(), ink_for_status(nerd_status_tone(navigation)) });
            if (auto load = nerd_load_time_chip_text(navigation); load.has_value())
                segment.runs.append({ MUST(String::formatted("{}{}", separator, *load)), NerdStripInk::Text });
        }
        Vector<String> first;
        if (auto protocol = nerd_protocol_description(navigation.http_protocol); protocol.has_value())
            first.append(protocol.release_value());
        if (navigation.http_status_code.has_value())
            first.append(String::number(*navigation.http_status_code));
        if (navigation.cache_state.has_value())
            first.append(MUST(String::formatted("Cache: {}", nerd_cache_state_label(*navigation.cache_state))));
        if (!first.is_empty())
            tooltip.append(join(first, separator));
        if (navigation.tls_version.has_value()) {
            auto tls = nerd_tls_version_display(*navigation.tls_version);
            if (navigation.tls_cipher_suite.has_value())
                tooltip.append(MUST(String::formatted("{}{}{}", tls, separator, *navigation.tls_cipher_suite)));
            else
                tooltip.append(tls);
        }
        if (auto timing = nerd_timing_breakdown_text(navigation); timing.has_value())
            tooltip.append(timing.release_value());
        // NB: The renderer counts the top-level document's own requests only, never its frames' (NerdMode.md §4.2).
        tooltip.append(MUST(String::formatted("{} requests by the page, not its frames{}{} failed{}{} from the cache{}", navigation.total_requests, separator, navigation.failed_requests, separator, navigation.cached_requests,
            navigation.is_partial ? " (counted since Nerd Mode turned on)"sv : ""sv)));
    } else {
        tooltip.append("Protocol and load time: no response observed yet"_string);
    }
    if (tab.blocked_request_count.has_value() && *tab.blocked_request_count > 0)
        tooltip.append(MUST(String::formatted("{} request{} blocked", *tab.blocked_request_count, *tab.blocked_request_count == 1 ? ""sv : "s"sv)));
    tooltip.append("Click to show the site's technical details"_string);
    segment.tooltip = lines(tooltip);
    return segment;
}

static NerdStripSegment all_segment(NerdStripInput const& input)
{
    // NB: The caller adds this segment only for a known scope that may show the totals.
    VERIFY(input.scope.has_value());
    auto scope = *input.scope;
    auto policy = nerd_scope_policy(scope);
    auto segment = make_segment(NerdStripSegmentID::All, "ALL"sv, NerdStripAction::OpenTaskManager, policy.task_manager_links);
    Vector<String> tooltip;
    if (input.browser.has_value()) {
        if (auto summary = nerd_browser_summary_text(*input.browser, scope); summary.has_value()) {
            auto text = summary->bytes_as_string_view();
            if (text.starts_with("ALL "sv))
                text = text.substring_view(4);
            segment.runs.append({ MUST(String::from_utf8(text)), NerdStripInk::Text });
        }
    }
    tooltip.append("Every browser process, each counted once"_string);
    if (input.browser.has_value()) {
        auto const& browser = *input.browser;
        tooltip.append(MUST(String::formatted("{}{}{:.1f}% CPU{}{} processes", WebView::format_performance_bytes(browser.total_memory_bytes), separator, browser.total_cpu_percent, separator, browser.total_process_count)));
        // NB: Each type with its own memory and CPU, which rule 5 lets every scope see, as they name no tab or site.
        tooltip.extend(nerd_process_type_breakdown_lines(browser, scope));
        if (browser.http_disk_cache_bytes.has_value()) {
            if (browser.http_disk_cache_limit_bytes > 0)
                tooltip.append(MUST(String::formatted("HTTP cache {} of {}", WebView::format_performance_bytes(*browser.http_disk_cache_bytes), WebView::format_performance_bytes(browser.http_disk_cache_limit_bytes))));
            else
                tooltip.append(MUST(String::formatted("HTTP cache {}", WebView::format_performance_bytes(*browser.http_disk_cache_bytes))));
        }
        tooltip.append(browser.gpu_painting_enabled ? "GPU painting on"_string : "GPU painting off"_string);
        if (browser.is_partial)
            tooltip.append("Some processes had no reading, so the totals leave them out"_string);
    } else {
        tooltip.append("No reading yet"_string);
    }
    auto const& inventory = input.inventory;
    if (inventory.total > 0) {
        Vector<String> kinds;
        kinds.append(MUST(String::formatted("{} loaded", inventory.loaded)));
        if (inventory.deferred > 0)
            kinds.append(MUST(String::formatted("{} not loaded yet", inventory.deferred)));
        if (inventory.discarded > 0)
            kinds.append(MUST(String::formatted("{} discarded", inventory.discarded)));
        tooltip.append(MUST(String::formatted("{} tab{} ({})", inventory.total, inventory.total == 1 ? ""sv : "s"sv, join(kinds, ", "sv))));
    }
    if (segment.action_is_available)
        tooltip.append("Click to open the Task Manager"_string);
    else
        tooltip.append(MUST(String::from_utf8(task_manager_unavailable_reason(input.scope))));
    segment.tooltip = lines(tooltip);
    return segment;
}

static bool is_http_url(StringView url)
{
    return url.starts_with("https://"sv, CaseSensitivity::CaseInsensitive) || url.starts_with("http://"sv, CaseSensitivity::CaseInsensitive);
}

Vector<NerdStripSegment> nerd_strip_segments(NerdStripInput const& input)
{
    Vector<NerdStripSegment> segments;
    auto add = [&](NerdStripSegment segment) {
        if (!input.enabled.contains(segment.id))
            return;
        // NB: Hiding a figure the tab never had keeps "omit what is unavailable", and keeping the slot of one it had
        //     keeps the strip still between samples. Both hold at once only this way.
        auto anchors_the_strip = segment.id == NerdStripSegmentID::CPU || segment.id == NerdStripSegmentID::Memory;
        if (segment.runs.is_empty() && !anchors_the_strip && !input.ever_available.contains(segment.id))
            return;
        segment.accessible_name = accessible_name_for(segment);
        segments.append(move(segment));
    };

    // NB: A tab without a live renderer has no figures of its own, and whatever the strip showed before belongs to
    //     another tab, so only the browser-wide summary stays.
    if (input.tab.has_value() && input.tab->is_live()) {
        auto const& tab = *input.tab;
        add(cpu_segment(tab));
        add(memory_segment(tab));
        if (input.collects_renderer_stats)
            add(gc_segment(tab));
        add(network_segment(tab));
        add(fps_segment(tab, input));
        if (input.collects_renderer_stats)
            add(dom_segment(tab));
        add(layers_segment(tab));
        add(pid_segment(tab, input));
        if (is_http_url(tab.url))
            add(navigation_segment(tab));
    }
    if (policy_of(input.scope).browser_totals)
        add(all_segment(input));
    return segments;
}

NerdStripSegmentSet nerd_strip_segments_with_readings(NerdStripInput const& input)
{
    auto everything = input;
    everything.ever_available = NerdStripSegmentSet::all();
    NerdStripSegmentSet with_readings;
    for (auto const& segment : nerd_strip_segments(everything)) {
        if (!segment.runs.is_empty())
            with_readings.set(segment.id, true);
    }
    return with_readings;
}

ReadonlySpan<StringView> nerd_strip_segment_width_templates(NerdStripSegmentID id)
{
    // NB: Every digit is as wide as any other in tabular figures, so the widest form of each is enough.
    static constexpr Array cpu { "CPU 999.9%*"sv, "CPU —"sv };
    static constexpr Array memory { "MEM 9999.9 MB*"sv, "MEM 9999.9 GB*"sv };
    static constexpr Array gc { "GC 9999.9 MB*"sv, "GC 9999.9 GB*"sv };
    static constexpr Array network { "↓ 999.9 MB/s ↑ 999.9 MB/s"sv, "↓ 999 KB/s ↑ 999 KB/s"sv };
    static constexpr Array fps { "FPS 999"sv };
    static constexpr Array dom { "DOM ≥99,999"sv, "DOM ≥999.9M"sv };
    static constexpr Array layers { "LYR 99,999 GPU"sv, "LYR 99,999 CPU"sv };
    static constexpr Array pid { "PID 9999999"sv };
    static constexpr Array navigation { "H3 599 · 59m 59s"sv, "H1 599 · 99h 59m"sv };
    static constexpr Array all { "ALL ≥999.99 GB · 9999 procs · 9999%"sv, "ALL ≥999 MB · 9999 procs · 9999%"sv };
    switch (id) {
    case NerdStripSegmentID::CPU:
        return cpu.span();
    case NerdStripSegmentID::Memory:
        return memory.span();
    case NerdStripSegmentID::GC:
        return gc.span();
    case NerdStripSegmentID::Network:
        return network.span();
    case NerdStripSegmentID::FPS:
        return fps.span();
    case NerdStripSegmentID::DOM:
        return dom.span();
    case NerdStripSegmentID::Layers:
        return layers.span();
    case NerdStripSegmentID::PID:
        return pid.span();
    case NerdStripSegmentID::Navigation:
        return navigation.span();
    case NerdStripSegmentID::All:
        return all.span();
    }
    VERIFY_NOT_REACHED();
}

static int widest(ReadonlySpan<StringView> templates, QFontMetrics const& metrics)
{
    int width = 0;
    for (auto text : templates)
        width = max(width, metrics.horizontalAdvance(qstring_from_ak_string(MUST(String::from_utf8(text)))));
    return width;
}

int nerd_strip_segment_reserved_width(NerdStripSegmentID id, QFontMetrics const& metrics)
{
    return widest(nerd_strip_segment_width_templates(id), metrics);
}

ReadonlySpan<NerdStripSegmentID> nerd_strip_hiding_order()
{
    static constexpr Array order {
        NerdStripSegmentID::Navigation,
        NerdStripSegmentID::Layers,
        NerdStripSegmentID::DOM,
        NerdStripSegmentID::GC,
        NerdStripSegmentID::All,
        NerdStripSegmentID::PID,
        NerdStripSegmentID::FPS,
        NerdStripSegmentID::Network,
    };
    return order.span();
}

Vector<NerdStripPlacement> nerd_strip_layout(ReadonlySpan<NerdStripSlot> slot_widths, int start, int end, int separator_width, int zone_gap)
{
    Vector<bool> shown;
    shown.resize(slot_widths.size());
    for (auto& value : shown)
        value = true;

    auto needed_width = [&] {
        int left = 0;
        int left_count = 0;
        int summary = 0;
        for (size_t i = 0; i < slot_widths.size(); ++i) {
            if (!shown[i])
                continue;
            if (slot_widths[i].id == NerdStripSegmentID::All) {
                summary = slot_widths[i].width;
                continue;
            }
            left += slot_widths[i].width;
            ++left_count;
        }
        if (left_count > 1)
            left += separator_width * (left_count - 1);
        if (summary > 0)
            left += (left_count > 0 ? zone_gap : 0) + summary;
        return left;
    };

    for (auto id : nerd_strip_hiding_order()) {
        if (needed_width() <= end - start)
            break;
        for (size_t i = 0; i < slot_widths.size(); ++i) {
            if (slot_widths[i].id == id)
                shown[i] = false;
        }
    }

    Vector<NerdStripPlacement> placements;
    auto x = start;
    for (size_t i = 0; i < slot_widths.size(); ++i) {
        if (!shown[i] || slot_widths[i].id == NerdStripSegmentID::All)
            continue;
        if (!placements.is_empty())
            x += separator_width;
        placements.append({ .id = slot_widths[i].id, .x = x, .width = slot_widths[i].width });
        x += slot_widths[i].width;
    }
    for (size_t i = 0; i < slot_widths.size(); ++i) {
        if (shown[i] && slot_widths[i].id == NerdStripSegmentID::All)
            placements.append({ .id = slot_widths[i].id, .x = max(placements.is_empty() ? start : x + zone_gap, end - slot_widths[i].width), .width = slot_widths[i].width });
    }
    return placements;
}

String nerd_strip_snapshot_text(NerdStripInput const& input)
{
    Vector<String> parts;
    if (input.tab.has_value())
        parts.append(nerd_tab_diagnostics_text(*input.tab));
    if (input.browser.has_value() && input.scope.has_value()) {
        if (auto summary = nerd_browser_summary_text(*input.browser, *input.scope); summary.has_value())
            parts.append(summary.release_value());
        if (auto breakdown = nerd_process_type_breakdown_text(*input.browser, *input.scope); breakdown.has_value())
            parts.append(breakdown.release_value());
    }
    return join(parts, "\n"sv);
}

static Optional<String> pane_memory(TabNerdSnapshot const& tab)
{
    if (!tab.performance.has_value() || !tab.performance->memory_bytes.has_value())
        return {};
    return MUST(String::formatted("{}{}", nerd_compact_memory_text(*tab.performance->memory_bytes), tab.shares_processes() ? "*"sv : ""sv));
}

Optional<String> nerd_pane_bar_label(TabNerdSnapshot const& tab, NerdPaneLabelForm form)
{
    if (!tab.is_live())
        return {};
    Vector<String> parts;
    if (form == NerdPaneLabelForm::Full && tab.pid.has_value())
        parts.append(MUST(String::formatted("PID {}", *tab.pid)));
    if (auto memory = pane_memory(tab); memory.has_value())
        parts.append(memory.release_value());
    if (tab.performance.has_value() && tab.performance->frames_per_second.has_value())
        parts.append(MUST(String::formatted("{:.0f} fps", *tab.performance->frames_per_second)));
    if (parts.is_empty())
        return {};
    return join(parts, separator);
}

ReadonlySpan<StringView> nerd_pane_bar_label_width_templates(NerdPaneLabelForm form)
{
    static constexpr Array full { "PID 9999999 · 999 MB* · 999 fps"sv, "PID 9999999 · 9.9 GB* · 999 fps"sv, "PID 9999999 · 99 GB* · 999 fps"sv };
    static constexpr Array without_pid { "999 MB* · 999 fps"sv, "9.9 GB* · 999 fps"sv, "99 GB* · 999 fps"sv };
    return form == NerdPaneLabelForm::Full ? full.span() : without_pid.span();
}

int nerd_pane_bar_label_reserved_width(NerdPaneLabelForm form, QFontMetrics const& metrics)
{
    return widest(nerd_pane_bar_label_width_templates(form), metrics);
}

String nerd_pane_bar_tooltip(TabNerdSnapshot const& tab, Gfx::IntSize css_size)
{
    Vector<String> tooltip;
    tooltip.append(MUST(String::formatted("{}×{} CSS px{}{}", css_size.width(), css_size.height(), separator, nerd_device_pixel_ratio_text(tab.device_pixel_ratio))));
    if (tab.pid.has_value()) {
        if (tab.shares_processes())
            tooltip.append(MUST(String::formatted("PID {} (shared with {} other tab{})", *tab.pid, tab.performance->other_tabs_sharing_processes, tab.performance->other_tabs_sharing_processes == 1 ? ""sv : "s"sv)));
        else
            tooltip.append(MUST(String::formatted("PID {}", *tab.pid)));
    }
    if (tab.performance.has_value()) {
        auto const& performance = *tab.performance;
        if (performance.memory_bytes.has_value())
            tooltip.append(MUST(String::formatted("Memory {}{}", WebView::format_performance_bytes(*performance.memory_bytes), tab.shares_processes() ? "*"sv : ""sv)));
        if (performance.cpu_percent.has_value())
            tooltip.append(MUST(String::formatted("CPU {:.1f}%", *performance.cpu_percent)));
        if (performance.frames_per_second.has_value())
            tooltip.append(MUST(String::formatted("{:.0f} fps", *performance.frames_per_second)));
    }
    if (tab.navigation.has_value()) {
        if (auto protocol = nerd_protocol_description(tab.navigation->http_protocol); protocol.has_value())
            tooltip.append(protocol.release_value());
    }
    return join(tooltip, "\n"sv);
}

String nerd_latency_text(AK::Duration duration)
{
    auto microseconds = max<i64>(0, duration.to_microseconds());
    if (microseconds < 9'950)
        return MUST(String::formatted("{:.1f} ms", static_cast<double>(microseconds) / 1'000.0));
    if (microseconds < 999'500)
        return MUST(String::formatted("{} ms", (microseconds + 500) / 1'000));
    return MUST(String::formatted("{:.1f} s", static_cast<double>(microseconds) / 1'000'000.0));
}

Optional<String> nerd_find_result_text(size_t current_match_index, Optional<size_t> total_match_count, Optional<AK::Duration> latency)
{
    if (!total_match_count.has_value())
        return {};
    auto count = *total_match_count == 0 ? "No matches"_string : MUST(String::formatted("{} of {}", current_match_index + 1, *total_match_count));
    if (!latency.has_value())
        return count;
    return MUST(String::formatted("{}{}{}", count, separator, nerd_latency_text(*latency)));
}

StringView nerd_find_latency_width_template()
{
    return " · 999 ms"sv;
}

void NerdReplyLatency::did_send(MonotonicTime time)
{
    if (m_sent.size() >= maximum_waiting) {
        m_sent.clear();
        return;
    }
    m_sent.append(time);
}

Optional<AK::Duration> NerdReplyLatency::did_reply(MonotonicTime time)
{
    if (m_sent.is_empty())
        return {};
    // NB: Replies come in the order of their requests, so the requests that went unanswered are the oldest ones, and
    //     this reply answers the oldest that is left.
    m_sent.remove_all_matching([&](auto sent) { return time - sent > maximum_wait; });
    if (m_sent.is_empty())
        return {};
    auto sent = m_sent.take_first();
    return time - sent;
}

String nerd_device_pixel_ratio_text(double ratio)
{
    auto hundredths = static_cast<i64>(ratio * 100 + 0.5);
    if (hundredths % 10 == 0)
        return MUST(String::formatted("@{:.1f}x", ratio));
    return MUST(String::formatted("@{:.2f}x", ratio));
}

String nerd_viewport_readout_text(NerdViewportReadout const& readout)
{
    Vector<String> details;
    details.append(MUST(String::formatted("{} × {} dev", readout.device_size.width(), readout.device_size.height())));
    details.append(nerd_device_pixel_ratio_text(readout.device_pixel_ratio));
    if (readout.refresh_rate.has_value() && *readout.refresh_rate > 0)
        details.append(MUST(String::formatted("{:.0f} Hz", *readout.refresh_rate)));
    if (readout.shows_high_dynamic_range.has_value())
        details.append(*readout.shows_high_dynamic_range ? "HDR"_string : "SDR"_string);
    return MUST(String::formatted("{} × {} CSS px  ({})", readout.css_size.width(), readout.css_size.height(), join(details, separator)));
}

Gfx::IntSize nerd_css_size(Gfx::IntSize logical_size, double zoom_level)
{
    if (zoom_level <= 0)
        zoom_level = 1;
    return { static_cast<int>(logical_size.width() / zoom_level + 0.5), static_cast<int>(logical_size.height() / zoom_level + 0.5) };
}

String nerd_picture_in_picture_text(Gfx::IntSize video_size, Optional<double> frames_per_second)
{
    if (!frames_per_second.has_value())
        return MUST(String::formatted("{}×{}", video_size.width(), video_size.height()));
    return MUST(String::formatted("{}×{}{}{:.0f} fps", video_size.width(), video_size.height(), separator, *frames_per_second));
}

static constexpr auto frame_rate_window = AK::Duration::from_seconds(1);

void NerdFrameRateMeter::start(MonotonicTime now)
{
    m_started_at = now;
    m_presents.clear();
}

void NerdFrameRateMeter::stop()
{
    m_started_at.clear();
    m_presents.clear();
}

void NerdFrameRateMeter::did_present(MonotonicTime now)
{
    if (!m_started_at.has_value())
        return;
    m_presents.append(now);
    while (!m_presents.is_empty() && now - m_presents.first() > frame_rate_window)
        m_presents.take_first();
}

Optional<double> NerdFrameRateMeter::frames_per_second(MonotonicTime now) const
{
    if (!m_started_at.has_value() || now - *m_started_at < frame_rate_window)
        return {};
    size_t count = 0;
    for (auto present : m_presents) {
        if (now - present <= frame_rate_window)
            ++count;
    }
    return static_cast<double>(count);
}

}
