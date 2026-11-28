/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/QuickSort.h>
#include <AK/StringBuilder.h>
#include <LibPrivacy/Identity/Types.h>
#include <LibURL/Origin.h>
#include <LibWebView/ProcessManager.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/BrandColors.h>
#include <UI/Qt/NerdPresentation.h>
#include <UI/Qt/Theme.h>

#include <QFontMetrics>

namespace Ladybird {

using WebView::NerdStatsDemand;
using WebView::PressureLevel;

static constexpr StringView separator = " · "sv;

static String join(Vector<String> const& parts, StringView between)
{
    StringBuilder builder;
    builder.join(between, parts);
    return MUST(builder.to_string());
}

NerdScope NerdScope::from(WebView::IsPrivate is_private, StringView identity_id)
{
    if (is_private == WebView::IsPrivate::Yes)
        return { .kind = NerdScopeKind::Private, .identity_id = {} };
    // NB: The Hub names the default identity explicitly, so both spellings mean the default scope.
    if (identity_id.is_empty() || identity_id == Privacy::DEFAULT_IDENTITY_ID)
        return { .kind = NerdScopeKind::Default, .identity_id = {} };
    return { .kind = NerdScopeKind::NamedIdentity, .identity_id = MUST(String::from_utf8(identity_id)) };
}

String nerd_scope_label(NerdScope const& scope)
{
    switch (scope.kind) {
    case NerdScopeKind::Default:
        return "default"_string;
    case NerdScopeKind::Private:
        return "private"_string;
    case NerdScopeKind::NamedIdentity:
        return scope.identity_id;
    }
    VERIFY_NOT_REACHED();
}

String nerd_scope_display_label(NerdScope const& scope, StringView identity_name)
{
    if (scope.kind == NerdScopeKind::NamedIdentity && !identity_name.is_empty())
        return MUST(String::from_utf8(identity_name));
    return nerd_scope_label(scope);
}

bool nerd_scope_includes(NerdScope const& consumer, Optional<NerdScope> const& tab)
{
    return tab.has_value() && *tab == consumer;
}

NerdScopePolicy nerd_scope_policy(NerdScopeKind kind)
{
    switch (kind) {
    case NerdScopeKind::Default:
        return {
            .browser_totals = true,
            .process_type_breakdown = true,
            .disk_cache = true,
            .process_list = true,
            .task_manager_links = true,
        };
    // NB: Rule 5 lets a private window, or a named identity's, show only counters that name nothing: the totals and the
    //     count of each kind of process. The disk cache is measured across every identity's cache, so its size moves
    //     with what other sessions load, and the Task Manager lists the tabs of every session.
    case NerdScopeKind::NamedIdentity:
    case NerdScopeKind::Private:
        return {
            .browser_totals = true,
            .process_type_breakdown = true,
            .disk_cache = false,
            .process_list = false,
            .task_manager_links = false,
        };
    }
    VERIFY_NOT_REACHED();
}

WebView::BrowserTelemetrySnapshot scoped_browser_telemetry(WebView::BrowserTelemetrySnapshot snapshot, NerdScopeKind kind)
{
    auto policy = nerd_scope_policy(kind);
    if (!policy.browser_totals) {
        snapshot.total_memory_bytes = 0;
        snapshot.total_cpu_percent = 0;
        snapshot.total_process_count = 0;
    }
    if (!policy.process_type_breakdown)
        snapshot.by_process_type.clear();
    if (!policy.disk_cache) {
        snapshot.http_disk_cache_bytes.clear();
        snapshot.http_disk_cache_limit_bytes = 0;
    }
    return snapshot;
}

void relabel_browser_process_as_hub(WebView::BrowserTelemetrySnapshot& snapshot)
{
    auto& types = snapshot.by_process_type;
    Optional<size_t> hub_index;
    for (size_t i = 0; i < types.size(); ++i) {
        if (types[i].type == WebView::ProcessType::Hub)
            hub_index = i;
    }
    for (size_t i = 0; i < types.size();) {
        if (types[i].type != WebView::ProcessType::Browser) {
            ++i;
            continue;
        }
        if (!hub_index.has_value()) {
            types[i].type = WebView::ProcessType::Hub;
            hub_index = i;
            ++i;
            continue;
        }
        auto& hub = types[*hub_index];
        hub.count += types[i].count;
        hub.memory_bytes += types[i].memory_bytes;
        hub.cpu_percent += types[i].cpu_percent;
        types.remove(i);
        if (*hub_index > i)
            --*hub_index;
    }
    quick_sort(types, [](auto const& a, auto const& b) { return to_underlying(a.type) < to_underlying(b.type); });
}

PressureLevel nerd_pressure_level(WebView::TabPerformanceStats const& stats, Optional<WebView::RendererNerdStats> const& renderer, u64 memory_limit_bytes)
{
    Vector<u64, 1> contributing;
    if (stats.most_constrained_process_memory_bytes.has_value())
        contributing.append(*stats.most_constrained_process_memory_bytes);
    return WebView::pressure_level({
        .memory_bytes = stats.memory_bytes,
        .contributing_process_memory_bytes = contributing.span(),
        .web_content_memory_limit_bytes = memory_limit_bytes,
        .cpu_percent = stats.cpu_percent,
        .frames_per_second = stats.frames_per_second,
        .is_animating = renderer.has_value() && renderer->active_animations_count > 0,
    });
}

StringView nerd_pressure_description(PressureLevel level)
{
    switch (level) {
    case PressureLevel::Normal:
        return "Normal"sv;
    case PressureLevel::Warm:
        return "Warm: high memory, CPU or a slow animation"sv;
    case PressureLevel::High:
        return "High: near the memory limit or CPU saturated"sv;
    }
    VERIFY_NOT_REACHED();
}

String nerd_compact_memory_text(u64 bytes)
{
    // NB: Each form switches before rounding would widen it, so no form has more than three digits.
    if (bytes >= 9'950'000'000)
        return MUST(String::formatted("{} GB", (bytes + 500'000'000) / 1'000'000'000));
    if (bytes >= 999'500'000)
        return MUST(String::formatted("{:.1f} GB", static_cast<double>(bytes) / 1'000'000'000.0));
    if (bytes >= 9'950'000)
        return MUST(String::formatted("{} MB", (bytes + 500'000) / 1'000'000));
    return MUST(String::formatted("{:.1f} MB", static_cast<double>(bytes) / 1'000'000.0));
}

static Optional<String> memory_with_shared_mark(TabNerdSnapshot const& snapshot)
{
    if (!snapshot.performance.has_value() || !snapshot.performance->memory_bytes.has_value())
        return {};
    auto text = nerd_compact_memory_text(*snapshot.performance->memory_bytes);
    if (snapshot.shares_processes())
        return MUST(String::formatted("{}*", text));
    return text;
}

static constexpr StringView no_renderer_mark = "Zz"sv;

Optional<String> nerd_memory_pill_text(TabNerdSnapshot const& snapshot)
{
    if (snapshot.lifecycle != NerdTabLifecycle::Loaded)
        return MUST(String::from_utf8(no_renderer_mark));
    return memory_with_shared_mark(snapshot);
}

static constexpr StringView memory_pill_templates[] = { "999 MB*"sv, "9.9 MB*"sv, "999 GB*"sv, "9.9 GB*"sv, "Zz"sv };
// NB: CPU counts each core, so a busy tab can use more than 100%.
static constexpr StringView vertical_tab_stat_templates[] = { "999 MB* · 9999%"sv, "9.9 MB* · 9999%"sv, "999 GB* · 9999%"sv, "9.9 GB* · 9999%"sv, "Zz"sv };

ReadonlySpan<StringView> nerd_memory_pill_width_templates()
{
    return memory_pill_templates;
}

static int widest(QFontMetrics const& metrics, ReadonlySpan<StringView> templates)
{
    int width = 0;
    for (auto text : templates)
        width = max(width, metrics.horizontalAdvance(QString::fromUtf8(text.characters_without_null_termination(), static_cast<qsizetype>(text.length()))));
    return width;
}

int nerd_memory_pill_reserved_width(QFontMetrics const& metrics)
{
    return widest(metrics, memory_pill_templates);
}

Optional<String> nerd_vertical_tab_stat_text(TabNerdSnapshot const& snapshot, bool with_cpu)
{
    if (snapshot.lifecycle != NerdTabLifecycle::Loaded)
        return MUST(String::from_utf8(no_renderer_mark));
    auto memory = memory_with_shared_mark(snapshot);
    if (!memory.has_value())
        return {};
    if (!with_cpu || !snapshot.performance->cpu_percent.has_value())
        return memory;
    return MUST(String::formatted("{}{}{:.0f}%", *memory, separator, *snapshot.performance->cpu_percent));
}

ReadonlySpan<StringView> nerd_vertical_tab_stat_width_templates()
{
    return vertical_tab_stat_templates;
}

int nerd_vertical_tab_stat_reserved_width(QFontMetrics const& metrics)
{
    return widest(metrics, vertical_tab_stat_templates);
}

Optional<String> nerd_pinned_micro_label(TabNerdSnapshot const& snapshot)
{
    if (snapshot.lifecycle != NerdTabLifecycle::Loaded)
        return MUST(String::from_utf8(no_renderer_mark));
    if (!snapshot.performance.has_value() || !snapshot.performance->memory_bytes.has_value())
        return {};
    auto bytes = *snapshot.performance->memory_bytes;
    if (bytes >= 999'500'000)
        return MUST(String::formatted("{:.1f}G", static_cast<double>(bytes) / 1'000'000'000.0));
    return MUST(String::formatted("{}M", (bytes + 500'000) / 1'000'000));
}

String nerd_compact_duration_ms(u64 milliseconds)
{
    if (milliseconds < 1'000)
        return MUST(String::formatted("{}ms", milliseconds));
    if (milliseconds < 9'950)
        return MUST(String::formatted("{:.1f}s", static_cast<double>(milliseconds) / 1'000.0));
    auto seconds = (milliseconds + 500) / 1'000;
    if (seconds < 60)
        return MUST(String::formatted("{}s", seconds));
    auto minutes = seconds / 60;
    if (minutes < 60)
        return MUST(String::formatted("{}m {:02}s", minutes, seconds % 60));
    return MUST(String::formatted("{}h {:02}m", minutes / 60, minutes % 60));
}

String nerd_tls_version_display(StringView version)
{
    if (version.starts_with("TLSv"sv)) {
        auto number = version.substring_view(4);
        if (number == "1"sv)
            number = "1.0"sv;
        return MUST(String::formatted("TLS {}", number));
    }
    if (version.starts_with("SSLv"sv))
        return MUST(String::formatted("SSL {}", version.substring_view(4)));
    return MUST(String::from_utf8(version));
}

Optional<StringView> nerd_protocol_chip_label(StringView alpn)
{
    if (alpn.equals_ignoring_ascii_case("h3"sv))
        return "H3"sv;
    if (alpn.equals_ignoring_ascii_case("h2"sv))
        return "H2"sv;
    if (alpn.equals_ignoring_ascii_case("http/1.1"sv) || alpn.equals_ignoring_ascii_case("http/1.0"sv))
        return "H1"sv;
    return {};
}

Optional<String> nerd_protocol_description(StringView alpn)
{
    if (alpn.equals_ignoring_ascii_case("h3"sv))
        return "HTTP/3 (ALPN h3)"_string;
    if (alpn.equals_ignoring_ascii_case("h2"sv))
        return "HTTP/2 (ALPN h2)"_string;
    if (alpn.equals_ignoring_ascii_case("http/1.1"sv))
        return "HTTP/1.1 (ALPN http/1.1)"_string;
    if (alpn.equals_ignoring_ascii_case("http/1.0"sv))
        return "HTTP/1.0"_string;
    return {};
}

StringView nerd_cache_state_label(Requests::CacheState state)
{
    switch (state) {
    case Requests::CacheState::NotCached:
        return "Miss"sv;
    case Requests::CacheState::Local:
        return "Hit"sv;
    case Requests::CacheState::Validated:
        return "Revalidated"sv;
    }
    VERIFY_NOT_REACHED();
}

Optional<String> nerd_status_chip_text(WebView::TabNavigationStats const& stats)
{
    if (!stats.http_status_code.has_value())
        return {};
    if (auto label = nerd_protocol_chip_label(stats.http_protocol); label.has_value())
        return MUST(String::formatted("{} {}", *label, *stats.http_status_code));
    return String::number(*stats.http_status_code);
}

NerdStatusTone nerd_status_tone(WebView::TabNavigationStats const& stats)
{
    auto code = stats.http_status_code.value_or(0);
    if (code >= 500)
        return NerdStatusTone::ServerError;
    if (code >= 400)
        return NerdStatusTone::ClientError;
    auto from_cache = stats.cache_state.has_value() && *stats.cache_state != Requests::CacheState::NotCached;
    if (code >= 300 || from_cache)
        return NerdStatusTone::RedirectOrCached;
    return NerdStatusTone::Neutral;
}

Optional<String> nerd_load_time_chip_text(WebView::TabNavigationStats const& stats)
{
    if (!stats.load_event_ms.has_value())
        return {};
    return nerd_compact_duration_ms(*stats.load_event_ms);
}

Vector<NerdWaterfallSegment> nerd_waterfall_segments(Requests::RequestTimingInfo const& timing)
{
    auto phases = Requests::derive_request_timing_phases(timing);
    struct Candidate {
        NerdWaterfallPhase phase;
        Optional<i64> duration;
        i64 start;
    };
    Candidate const candidates[] = {
        { NerdWaterfallPhase::DNS, phases.dns_microseconds, timing.domain_lookup_start_microseconds },
        // NB: As derive_request_timing_phases() has it, a connection that reports no start began with its lookup.
        { NerdWaterfallPhase::TCP, phases.tcp_microseconds, timing.connect_start_microseconds > 0 ? timing.connect_start_microseconds : timing.domain_lookup_start_microseconds },
        { NerdWaterfallPhase::TLS, phases.tls_microseconds, timing.secure_connect_start_microseconds },
        { NerdWaterfallPhase::Waiting, phases.waiting_microseconds, timing.request_start_microseconds },
        { NerdWaterfallPhase::Download, phases.receiving_microseconds, timing.response_start_microseconds },
    };

    Optional<i64> origin;
    for (auto const& candidate : candidates) {
        if (candidate.duration.has_value())
            origin = min(origin.value_or(candidate.start), candidate.start);
    }

    Vector<NerdWaterfallSegment> segments;
    for (auto const& candidate : candidates) {
        if (!candidate.duration.has_value())
            continue;
        segments.append({
            .phase = candidate.phase,
            .start_microseconds = candidate.start - *origin,
            .duration_microseconds = *candidate.duration,
        });
    }
    return segments;
}

StringView nerd_waterfall_phase_label(NerdWaterfallPhase phase)
{
    switch (phase) {
    case NerdWaterfallPhase::DNS:
        return "DNS"sv;
    case NerdWaterfallPhase::TCP:
        return "TCP"sv;
    case NerdWaterfallPhase::TLS:
        return "TLS"sv;
    case NerdWaterfallPhase::Waiting:
        return "TTFB"sv;
    case NerdWaterfallPhase::Download:
        return "Body"sv;
    }
    VERIFY_NOT_REACHED();
}

static StringView waterfall_phase_spoken_name(NerdWaterfallPhase phase)
{
    switch (phase) {
    case NerdWaterfallPhase::DNS:
        return "DNS"sv;
    case NerdWaterfallPhase::TCP:
        return "TCP"sv;
    case NerdWaterfallPhase::TLS:
        return "TLS"sv;
    case NerdWaterfallPhase::Waiting:
        return "time to first byte"sv;
    case NerdWaterfallPhase::Download:
        return "body"sv;
    }
    VERIFY_NOT_REACHED();
}

// NB: A phase that took under half a millisecond still took time, which "0ms" would deny.
static String microseconds_as_milliseconds(i64 microseconds, StringView unit)
{
    if (microseconds > 0 && microseconds < 500)
        return MUST(String::formatted("<1{}", unit));
    return MUST(String::formatted("{}{}", (microseconds + 500) / 1000, unit));
}

String nerd_waterfall_text_equivalent(ReadonlySpan<NerdWaterfallSegment> segments)
{
    if (segments.is_empty())
        return "No timing measured"_string;
    Vector<String> parts;
    i64 end = 0;
    for (auto const& segment : segments) {
        parts.append(MUST(String::formatted("{} {}", waterfall_phase_spoken_name(segment.phase), microseconds_as_milliseconds(segment.duration_microseconds, " ms"sv))));
        end = max(end, segment.start_microseconds + segment.duration_microseconds);
    }
    return MUST(String::formatted("{}; {} in all", join(parts, ", "sv), microseconds_as_milliseconds(end, " ms"sv)));
}

Optional<String> nerd_timing_breakdown_text(WebView::TabNavigationStats const& stats)
{
    if (!stats.document_timing.has_value())
        return {};
    auto segments = nerd_waterfall_segments(*stats.document_timing);
    Vector<String> parts;
    for (auto const& segment : segments)
        parts.append(MUST(String::formatted("{} {}", nerd_waterfall_phase_label(segment.phase), microseconds_as_milliseconds(segment.duration_microseconds, "ms"sv))));
    if (stats.document_timing->encoded_body_size > 0)
        parts.append(WebView::format_performance_bytes(static_cast<u64>(stats.document_timing->encoded_body_size)));
    if (parts.is_empty())
        return {};
    return join(parts, separator);
}

static String percent_text(double percent)
{
    return MUST(String::formatted("{:.1f}%", percent));
}

static String plural(u64 count, StringView singular, StringView plural)
{
    return MUST(String::formatted("{} {}", WebView::format_grouped_count(count), count == 1 ? singular : plural));
}

static Optional<StringView> discard_protection(WebView::DiscardBlockers blockers)
{
    using enum WebView::DiscardBlockers;
    struct Reason {
        WebView::DiscardBlockers blocker;
        StringView text;
    };
    // NB: In the order a person would most want to know of. Being visible or current is the lifecycle's own word.
    static constexpr Reason reasons[] = {
        { PlayingAudio, "playing audio"sv },
        { CapturingAudio, "capturing audio"sv },
        { UsingLocation, "using location"sv },
        { Downloading, "downloading"sv },
        { UserEdits, "unsaved edits"sv },
        { AwaitingPermissionPrompt, "waiting on a permission prompt"sv },
        { DevToolsConnected, "DevTools connected"sv },
        { RecentlyPlayedAudio, "played audio recently"sv },
        { Pinned, "pinned"sv },
        { Loading, "loading"sv },
        { OwnsAView, "has an open popup"sv },
        { MayShowNotifications, "may show notifications"sv },
        { ChangedTitleWhileHidden, "updated its title in the background"sv },
        { ChangedFaviconWhileHidden, "updated its icon in the background"sv },
        { NotRestorable, "cannot be restored"sv },
        { Crashed, "crashed"sv },
    };
    for (auto const& reason : reasons) {
        if (has_flag(blockers, reason.blocker))
            return reason.text;
    }
    return {};
}

static Optional<String> process_row(TabNerdSnapshot const& snapshot)
{
    if (!snapshot.pid.has_value())
        return {};
    Vector<String> parts;
    auto const* performance = snapshot.performance.has_value() ? &*snapshot.performance : nullptr;
    if (performance && performance->other_tabs_sharing_processes > 0) {
        auto others = performance->other_tabs_sharing_processes;
        parts.append(MUST(String::formatted("PID {} (shared with {} — RAM/CPU include shared process)", *snapshot.pid, plural(others, "other tab"sv, "other tabs"sv))));
    } else if (performance) {
        parts.append(MUST(String::formatted("PID {} (WebContent, isolated)", *snapshot.pid)));
    } else {
        parts.append(MUST(String::formatted("PID {} (WebContent)", *snapshot.pid)));
    }
    if (performance && performance->subframe_count > 0)
        parts.append(plural(performance->subframe_count, "OOP frame"sv, "OOP frames"sv));
    return join(parts, separator);
}

static Optional<String> memory_row(TabNerdSnapshot const& snapshot)
{
    if (!snapshot.performance.has_value() || !snapshot.performance->memory_bytes.has_value())
        return {};
    auto const& performance = *snapshot.performance;
    StringBuilder builder;
    builder.append(WebView::format_performance_bytes(*performance.memory_bytes));
    if (snapshot.shares_processes())
        builder.append('*');
    Vector<String> details;
    if (performance.peak_memory_bytes.has_value())
        details.append(MUST(String::formatted("Peak {}", WebView::format_performance_bytes(*performance.peak_memory_bytes))));
    if (performance.most_constrained_process_memory_bytes.has_value()) {
        if (auto percent = WebView::percent_of_memory_limit(*performance.most_constrained_process_memory_bytes, snapshot.memory_limit_bytes); percent.has_value())
            details.append(MUST(String::formatted("{} of limit", percent_text(*percent))));
    }
    if (!details.is_empty())
        builder.appendff(" ({})", join(details, separator));
    if (performance.is_partial)
        builder.append(" · some processes unread"sv);
    return MUST(builder.to_string());
}

static Optional<String> compute_row(TabNerdSnapshot const& snapshot)
{
    Vector<String> parts;
    if (snapshot.performance.has_value()) {
        if (auto cpu = snapshot.performance->cpu_percent; cpu.has_value())
            parts.append(MUST(String::formatted("CPU {}{}", percent_text(*cpu), snapshot.shares_processes() ? "*"sv : ""sv)));
        if (auto fps = snapshot.performance->frames_per_second; fps.has_value()) {
            if (snapshot.compositor.has_value() && snapshot.compositor->last_frame_time_microseconds > 0)
                // NB: The compositor's frame time is its own work to paint and submit a frame, not the interval between frames.
                parts.append(MUST(String::formatted("FPS {:.0f} (paint {:.1f} ms)", *fps, snapshot.compositor->last_frame_time_microseconds / 1000.0)));
            else
                parts.append(MUST(String::formatted("FPS {:.0f}", *fps)));
        }
    }
    if (snapshot.compositor.has_value()) {
        auto const& compositor = *snapshot.compositor;
        parts.append(MUST(String::formatted("{} ({})", plural(compositor.layer_count, "layer"sv, "layers"sv), compositor.uses_gpu_rasterization ? "GPU"sv : "CPU"sv)));
    }
    if (parts.is_empty())
        return {};
    return join(parts, separator);
}

static String requests_text(WebView::TabNavigationStats const& navigation, Optional<u32> blocked)
{
    Vector<String> parts;
    parts.append(MUST(String::formatted("{}{} req", navigation.is_partial ? "≥"sv : ""sv, WebView::format_grouped_count(navigation.total_requests))));
    if (navigation.failed_requests > 0)
        parts.append(MUST(String::formatted("{} failed", WebView::format_grouped_count(navigation.failed_requests))));
    if (blocked.has_value() && *blocked > 0)
        parts.append(MUST(String::formatted("{} blocked", WebView::format_grouped_count(*blocked))));
    return join(parts, ", "sv);
}

static Optional<String> network_row(TabNerdSnapshot const& snapshot)
{
    Vector<String> parts;
    if (snapshot.navigation.has_value()) {
        auto const& navigation = *snapshot.navigation;
        if (navigation.http_status_code.has_value()) {
            StringBuilder builder;
            if (!navigation.http_protocol.is_empty())
                builder.appendff("{} ", navigation.http_protocol);
            builder.appendff("{}", *navigation.http_status_code);
            if (navigation.cache_state.has_value())
                builder.appendff(" ({})", nerd_cache_state_label(*navigation.cache_state));
            parts.append(MUST(builder.to_string()));
        }
    }
    if (snapshot.performance.has_value()) {
        auto const& performance = *snapshot.performance;
        parts.append(MUST(String::formatted("↓ {}/s ↑ {}/s", WebView::format_performance_bytes(performance.download_bytes_per_second), WebView::format_performance_bytes(performance.upload_bytes_per_second))));
        Optional<String> total;
        if (performance.total_download_bytes.has_value())
            total = MUST(String::formatted("{} total", WebView::format_performance_bytes(*performance.total_download_bytes)));
        else if (performance.observed_download_bytes.has_value())
            total = MUST(String::formatted("{} seen", WebView::format_performance_bytes(*performance.observed_download_bytes)));
        if (total.has_value() && snapshot.navigation.has_value())
            parts.append(MUST(String::formatted("{} ({})", *total, requests_text(*snapshot.navigation, snapshot.blocked_request_count))));
        else if (total.has_value())
            parts.append(total.release_value());
        else if (snapshot.navigation.has_value())
            parts.append(requests_text(*snapshot.navigation, snapshot.blocked_request_count));
    } else if (snapshot.navigation.has_value()) {
        parts.append(requests_text(*snapshot.navigation, snapshot.blocked_request_count));
    }
    if (parts.is_empty())
        return {};
    return join(parts, separator);
}

static Optional<String> engine_row(TabNerdSnapshot const& snapshot)
{
    Vector<String> parts;
    if (snapshot.renderer.has_value()) {
        auto const& renderer = *snapshot.renderer;
        // NB: The count covers the top-level document alone, which only needs saying where the page has frames.
        if (renderer.iframe_count > 0)
            parts.append(MUST(String::formatted("DOM {}{} nodes (excludes {} frame document{})", renderer.is_partial ? "≥"sv : ""sv, WebView::format_grouped_count(renderer.dom_node_count), renderer.iframe_count, renderer.iframe_count == 1 ? ""sv : "s"sv)));
        else
            parts.append(MUST(String::formatted("DOM {}{} nodes", renderer.is_partial ? "≥"sv : ""sv, WebView::format_grouped_count(renderer.dom_node_count))));
        // NB: Every page of the renderer thread shares its heap, so the figure is never the tab's alone.
        parts.append(MUST(String::formatted("GC {} (shared heap)", WebView::format_performance_bytes(renderer.gc_live_cell_bytes + renderer.gc_external_bytes))));
    }
    if (snapshot.navigation.has_value() && snapshot.navigation->load_event_ms.has_value())
        parts.append(MUST(String::formatted("Load {}", WebView::format_duration_ms(*snapshot.navigation->load_event_ms))));
    if (snapshot.renderer.has_value()) {
        if (!snapshot.renderer->quirks_mode.is_empty())
            parts.append(snapshot.renderer->quirks_mode);
        if (!snapshot.renderer->character_encoding.is_empty())
            parts.append(snapshot.renderer->character_encoding);
    }
    if (parts.is_empty())
        return {};
    return join(parts, separator);
}

static String lifecycle_row(TabNerdSnapshot const& snapshot)
{
    if (snapshot.renderer_crashed)
        return "Renderer crashed"_string;
    Vector<String> parts;
    parts.append(snapshot.is_visible ? "Visible"_string : "Hidden"_string);
    if (snapshot.is_loading)
        parts.append("Loading"_string);
    if (snapshot.performance.has_value()) {
        auto const& performance = *snapshot.performance;
        if (performance.seconds_until_discarded.has_value()) {
            auto seconds = max<i64>(0, *performance.seconds_until_discarded);
            parts.append(MUST(String::formatted("Eligible for unload in {}", WebView::format_duration_ms(static_cast<u64>(seconds) * 1000))));
        } else if (performance.discard_blockers.has_value()) {
            if (auto protection = discard_protection(*performance.discard_blockers); protection.has_value())
                parts.append(MUST(String::formatted("Protected: {}", *protection)));
        }
    }
    return join(parts, separator);
}

static String url_line(TabNerdSnapshot const& snapshot)
{
    if (!snapshot.scope.has_value())
        return snapshot.url;
    return MUST(String::formatted("{}  ·  Identity: {}", snapshot.url, nerd_scope_label(*snapshot.scope)));
}

NerdTabTooltip nerd_tab_tooltip(TabNerdSnapshot const& snapshot)
{
    NerdTabTooltip tooltip;
    tooltip.header.append(snapshot.title);
    tooltip.header.append(url_line(snapshot));

    switch (snapshot.lifecycle) {
    case NerdTabLifecycle::Discarded:
        tooltip.header.append(MUST(String::formatted("Discarded{}No live renderer{}Click to restore session history", separator, separator)));
        return tooltip;
    case NerdTabLifecycle::Deferred:
        tooltip.header.append(MUST(String::formatted("Not loaded yet{}No live renderer{}Click to load", separator, separator)));
        return tooltip;
    case NerdTabLifecycle::Loaded:
        break;
    }

    auto add = [&](StringView label, Optional<String> value) {
        if (value.has_value())
            tooltip.rows.append({ MUST(String::from_utf8(label)), value.release_value() });
    };
    add("Process"sv, process_row(snapshot));
    add("Memory"sv, memory_row(snapshot));
    add("Compute"sv, compute_row(snapshot));
    add("Network"sv, network_row(snapshot));
    add("Engine"sv, engine_row(snapshot));
    add("Lifecycle"sv, lifecycle_row(snapshot));
    return tooltip;
}

String nerd_tab_tooltip_text(TabNerdSnapshot const& snapshot)
{
    auto tooltip = nerd_tab_tooltip(snapshot);
    StringBuilder builder;
    builder.join('\n', tooltip.header);
    if (!tooltip.rows.is_empty())
        builder.append("\n"sv);
    for (auto const& row : tooltip.rows)
        builder.appendff("\n{}  {}", row.label, row.value);
    return MUST(builder.to_string());
}

static StringView lifecycle_name(TabNerdSnapshot const& snapshot)
{
    if (snapshot.renderer_crashed)
        return "crashed"sv;
    switch (snapshot.lifecycle) {
    case NerdTabLifecycle::Loaded:
        return "loaded"sv;
    case NerdTabLifecycle::Deferred:
        return "deferred"sv;
    case NerdTabLifecycle::Discarded:
        return "discarded"sv;
    }
    VERIFY_NOT_REACHED();
}

String nerd_tab_diagnostics_text(TabNerdSnapshot const& snapshot)
{
    StringBuilder builder;
    auto line = [&](StringView label, Optional<String> const& value) {
        if (value.has_value())
            builder.appendff("{}: {}\n", label, *value);
    };
    line("Title"sv, snapshot.title);
    line("URL"sv, snapshot.url);
    if (snapshot.scope.has_value())
        line("Identity"sv, nerd_scope_label(*snapshot.scope));
    line("State"sv, MUST(String::formatted("{}, {}", lifecycle_name(snapshot), snapshot.is_visible ? "visible"sv : "hidden"sv)));
    if (snapshot.child_id.has_value())
        line("Child ID"sv, String::number(*snapshot.child_id));

    for (auto const& row : nerd_tab_tooltip(snapshot).rows) {
        if (row.label != "Lifecycle"sv)
            line(row.label, row.value);
    }

    if (snapshot.navigation.has_value()) {
        auto const& navigation = *snapshot.navigation;
        if (navigation.tls_version.has_value()) {
            if (navigation.tls_cipher_suite.has_value())
                line("TLS"sv, MUST(String::formatted("{}{}{}", nerd_tls_version_display(*navigation.tls_version), separator, *navigation.tls_cipher_suite)));
            else
                line("TLS"sv, nerd_tls_version_display(*navigation.tls_version));
        }
        line("Timing"sv, nerd_timing_breakdown_text(navigation));
        if (navigation.dom_content_loaded_ms.has_value())
            line("DOMContentLoaded"sv, WebView::format_duration_ms(*navigation.dom_content_loaded_ms));
        if (!navigation.dns_mode.is_empty())
            line("DNS"sv, navigation.dns_mode);
    }
    if (snapshot.renderer.has_value()) {
        auto const& renderer = *snapshot.renderer;
        line("DOM"sv, MUST(String::formatted("{}{} nodes, {}", renderer.is_partial ? "≥"sv : ""sv, WebView::format_grouped_count(renderer.dom_node_count), nerd_dom_count_coverage_text(renderer).to_ascii_lowercase())));
        line("Document"sv, MUST(String::formatted("{} elements{}{}{}{}", WebView::format_grouped_count(renderer.dom_element_count), separator, plural(renderer.stylesheet_count, "stylesheet"sv, "stylesheets"sv), separator, plural(renderer.iframe_count, "iframe"sv, "iframes"sv))));
        line("Rendering"sv, MUST(String::formatted("style {:.1f} ms{}layout {:.1f} ms{}paint record {:.1f} ms", renderer.last_style_recalc_microseconds / 1000.0, separator, renderer.last_layout_microseconds / 1000.0, separator, renderer.last_paint_record_microseconds / 1000.0)));
        line("GC (shared heap)"sv, MUST(String::formatted("{} marked at the last collection, {} external, {} collections, last pause {:.1f} ms", WebView::format_performance_bytes(renderer.gc_live_cell_bytes), WebView::format_performance_bytes(renderer.gc_external_bytes), WebView::format_grouped_count(renderer.gc_total_collections), renderer.gc_last_pause_microseconds / 1000.0)));
        if (!renderer.content_type.is_empty())
            line("Content type"sv, renderer.content_type);
        if (!renderer.viewport_css_size.is_empty())
            line("Viewport"sv, MUST(String::formatted("{}×{} CSS px @{:.1f}x, {:.0f}% zoom", renderer.viewport_css_size.width(), renderer.viewport_css_size.height(), snapshot.device_pixel_ratio, snapshot.zoom_level * 100)));
    }
    if (snapshot.compositor.has_value() && snapshot.compositor->p95_frame_time_microseconds > 0)
        line("Frame time"sv, MUST(String::formatted("last {:.1f} ms, p95 {:.1f} ms", snapshot.compositor->last_frame_time_microseconds / 1000.0, snapshot.compositor->p95_frame_time_microseconds / 1000.0)));
    line("Lifecycle"sv, snapshot.lifecycle == NerdTabLifecycle::Loaded ? Optional<String> { lifecycle_row(snapshot) } : Optional<String> {});

    auto text = builder.string_view();
    return MUST(String::from_utf8(text.trim("\n"sv, TrimMode::Right)));
}

String nerd_tab_diagnostics_json(TabNerdSnapshot const& snapshot)
{
    JsonObject object;
    object.set("title"sv, snapshot.title);
    object.set("url"sv, snapshot.url);
    if (snapshot.scope.has_value())
        object.set("identity"sv, nerd_scope_label(*snapshot.scope));
    object.set("state"sv, lifecycle_name(snapshot));
    object.set("visible"sv, snapshot.is_visible);
    if (snapshot.child_id.has_value())
        object.set("childId"sv, *snapshot.child_id);
    if (snapshot.pid.has_value())
        object.set("pid"sv, static_cast<i64>(*snapshot.pid));

    if (snapshot.performance.has_value()) {
        auto const& performance = *snapshot.performance;
        JsonObject resources;
        if (performance.memory_bytes.has_value())
            resources.set("memoryBytes"sv, *performance.memory_bytes);
        if (performance.peak_memory_bytes.has_value())
            resources.set("peakMemoryBytes"sv, *performance.peak_memory_bytes);
        if (performance.most_constrained_process_memory_bytes.has_value())
            resources.set("mostConstrainedProcessMemoryBytes"sv, *performance.most_constrained_process_memory_bytes);
        if (snapshot.memory_limit_bytes > 0)
            resources.set("memoryLimitBytes"sv, snapshot.memory_limit_bytes);
        if (performance.cpu_percent.has_value())
            resources.set("cpuPercent"sv, *performance.cpu_percent);
        if (performance.frames_per_second.has_value())
            resources.set("framesPerSecond"sv, *performance.frames_per_second);
        resources.set("downloadBytesPerSecond"sv, performance.download_bytes_per_second);
        resources.set("uploadBytesPerSecond"sv, performance.upload_bytes_per_second);
        if (performance.total_download_bytes.has_value())
            resources.set("totalDownloadBytes"sv, *performance.total_download_bytes);
        if (performance.total_upload_bytes.has_value())
            resources.set("totalUploadBytes"sv, *performance.total_upload_bytes);
        if (performance.observed_download_bytes.has_value())
            resources.set("observedDownloadBytes"sv, *performance.observed_download_bytes);
        if (performance.observed_upload_bytes.has_value())
            resources.set("observedUploadBytes"sv, *performance.observed_upload_bytes);
        resources.set("processCount"sv, performance.process_count);
        resources.set("subframeCount"sv, performance.subframe_count);
        resources.set("otherTabsSharingProcesses"sv, performance.other_tabs_sharing_processes);
        if (performance.seconds_until_discarded.has_value())
            resources.set("secondsUntilDiscardEligible"sv, *performance.seconds_until_discarded);
        resources.set("partial"sv, performance.is_partial);
        object.set("resources"sv, move(resources));
    }
    object.set("pressure"sv, nerd_pressure_description(snapshot.pressure));

    if (snapshot.navigation.has_value()) {
        auto const& navigation = *snapshot.navigation;
        JsonObject network;
        if (navigation.http_status_code.has_value())
            network.set("status"sv, *navigation.http_status_code);
        if (!navigation.http_protocol.is_empty())
            network.set("protocol"sv, navigation.http_protocol);
        if (navigation.cache_state.has_value())
            network.set("cache"sv, nerd_cache_state_label(*navigation.cache_state));
        if (navigation.tls_version.has_value())
            network.set("tlsVersion"sv, *navigation.tls_version);
        if (navigation.tls_cipher_suite.has_value())
            network.set("tlsCipherSuite"sv, *navigation.tls_cipher_suite);
        if (navigation.document_timing.has_value()) {
            JsonObject timing;
            for (auto const& segment : nerd_waterfall_segments(*navigation.document_timing))
                timing.set(nerd_waterfall_phase_label(segment.phase), segment.duration_microseconds);
            network.set("timingMicroseconds"sv, move(timing));
        }
        if (navigation.dom_content_loaded_ms.has_value())
            network.set("domContentLoadedMs"sv, *navigation.dom_content_loaded_ms);
        if (navigation.load_event_ms.has_value())
            network.set("loadEventMs"sv, *navigation.load_event_ms);
        network.set("totalRequests"sv, navigation.total_requests);
        network.set("failedRequests"sv, navigation.failed_requests);
        network.set("cachedRequests"sv, navigation.cached_requests);
        network.set("encodedBodyBytes"sv, navigation.encoded_body_bytes);
        if (navigation.decoded_bytes.has_value())
            network.set("decodedBytes"sv, *navigation.decoded_bytes);
        if (!navigation.dns_mode.is_empty())
            network.set("dnsMode"sv, navigation.dns_mode);
        network.set("partial"sv, navigation.is_partial);
        object.set("network"sv, move(network));
    }
    if (snapshot.blocked_request_count.has_value())
        object.set("blockedRequests"sv, *snapshot.blocked_request_count);

    if (snapshot.renderer.has_value()) {
        auto const& renderer = *snapshot.renderer;
        JsonObject engine;
        engine.set("domNodes"sv, renderer.dom_node_count);
        engine.set("domElements"sv, renderer.dom_element_count);
        engine.set("stylesheets"sv, renderer.stylesheet_count);
        engine.set("iframes"sv, renderer.iframe_count);
        // NB: The DOM counts cover the top-level document alone, never the documents inside its frames.
        engine.set("domCountCoverage"sv, "topLevelDocument"sv);
        engine.set("activeAnimations"sv, renderer.active_animations_count);
        engine.set("lastStyleRecalcMicroseconds"sv, renderer.last_style_recalc_microseconds);
        engine.set("lastLayoutMicroseconds"sv, renderer.last_layout_microseconds);
        engine.set("lastPaintRecordMicroseconds"sv, renderer.last_paint_record_microseconds);
        if (!renderer.quirks_mode.is_empty())
            engine.set("quirksMode"sv, renderer.quirks_mode);
        if (!renderer.character_encoding.is_empty())
            engine.set("characterEncoding"sv, renderer.character_encoding);
        if (!renderer.content_type.is_empty())
            engine.set("contentType"sv, renderer.content_type);
        engine.set("partial"sv, renderer.is_partial);
        JsonObject gc;
        gc.set("liveCellBytes"sv, renderer.gc_live_cell_bytes);
        gc.set("externalBytes"sv, renderer.gc_external_bytes);
        gc.set("allocatedSinceLastCollection"sv, renderer.gc_allocated_since_last_gc);
        gc.set("thresholdBytes"sv, renderer.gc_threshold_bytes);
        gc.set("collections"sv, renderer.gc_total_collections);
        gc.set("lastPauseMicroseconds"sv, renderer.gc_last_pause_microseconds);
        gc.set("sharedHeap"sv, true);
        engine.set("gc"sv, move(gc));
        object.set("engine"sv, move(engine));
    }
    if (snapshot.compositor.has_value()) {
        auto const& compositor = *snapshot.compositor;
        JsonObject frames;
        frames.set("layers"sv, compositor.layer_count);
        frames.set("lastFrameMicroseconds"sv, compositor.last_frame_time_microseconds);
        frames.set("p95FrameMicroseconds"sv, compositor.p95_frame_time_microseconds);
        frames.set("gpuRasterization"sv, compositor.uses_gpu_rasterization);
        frames.set("hdr"sv, compositor.hdr_active);
        if (compositor.display_refresh_rate_millihertz.has_value())
            frames.set("displayRefreshRateHz"sv, *compositor.display_refresh_rate_millihertz / 1000.0);
        object.set("compositor"sv, move(frames));
    }
    return object.serialized();
}

Optional<String> nerd_browser_summary_text(WebView::BrowserTelemetrySnapshot const& snapshot, NerdScopeKind kind)
{
    if (!nerd_scope_policy(kind).browser_totals || snapshot.total_process_count == 0)
        return {};
    auto memory = snapshot.total_memory_bytes >= 999'500'000
        ? MUST(String::formatted("{:.2f} GB", static_cast<double>(snapshot.total_memory_bytes) / 1'000'000'000.0))
        : nerd_compact_memory_text(snapshot.total_memory_bytes);
    return MUST(String::formatted("ALL {}{}{}{} procs{}{:.0f}%", snapshot.is_partial ? "≥"sv : ""sv, memory, separator, snapshot.total_process_count, separator, snapshot.total_cpu_percent));
}

Optional<String> nerd_process_type_breakdown_text(WebView::BrowserTelemetrySnapshot const& snapshot, NerdScopeKind kind)
{
    if (!nerd_scope_policy(kind).process_type_breakdown || snapshot.by_process_type.is_empty())
        return {};
    Vector<String> parts;
    for (auto const& type : snapshot.by_process_type)
        parts.append(MUST(String::formatted("{} {}", type.count, WebView::process_name_from_type(type.type))));
    return join(parts, ", "sv);
}

Vector<String> nerd_process_type_breakdown_lines(WebView::BrowserTelemetrySnapshot const& snapshot, NerdScopeKind kind)
{
    Vector<String> lines;
    if (!nerd_scope_policy(kind).process_type_breakdown)
        return lines;
    for (auto const& type : snapshot.by_process_type) {
        lines.append(MUST(String::formatted("{} {}{}{}{}{:.1f}% CPU", type.count, WebView::process_name_from_type(type.type), separator,
            WebView::format_performance_bytes(type.memory_bytes), separator, type.cpu_percent)));
    }
    return lines;
}

bool nerd_tab_sample_is_current(bool statistics_are_collected, Optional<pid_t> live_pid, pid_t sample_pid)
{
    return statistics_are_collected && live_pid.has_value() && *live_pid > 0 && *live_pid == sample_pid;
}

String nerd_dom_count_coverage_text(WebView::RendererNerdStats const& renderer)
{
    // NB: The renderer counts the connected nodes of the document it samples, shadow trees included. A frame's element
    //     is one of them, but the nodes of the document inside it are not, in this process or another.
    if (renderer.iframe_count == 0)
        return "Top-level document only"_string;
    return MUST(String::formatted("Top-level document only (excludes {} frame document{})", renderer.iframe_count, renderer.iframe_count == 1 ? ""sv : "s"sv));
}

Vector<NerdHoverTag> nerd_hover_link_tags(URL::URL const& link, Optional<URL::URL> const& page, size_t stripped_tracking_parameters)
{
    Vector<NerdHoverTag> tags;
    auto scheme = link.scheme();
    if (scheme == "javascript"sv) {
        tags.append({ "[js]"_string, false });
        return tags;
    }
    if (scheme == "mailto"sv) {
        tags.append({ "[mailto]"_string, false });
        return tags;
    }
    if (page.has_value() && (page->scheme() == "http"sv || page->scheme() == "https"sv) && (scheme == "http"sv || scheme == "https"sv)) {
        if (!link.origin().is_same_origin(page->origin()))
            tags.append({ "[ext]"_string, false });
        if (page->scheme() == "https"sv && scheme == "http"sv)
            tags.append({ "[http]"_string, true });
    }
    if (stripped_tracking_parameters > 0)
        tags.append({ MUST(String::formatted("[-{} tracking parameter{}]", stripped_tracking_parameters, stripped_tracking_parameters == 1 ? ""sv : "s"sv)), false });
    return tags;
}

static constexpr auto browser_demand_kinds = NerdStatsDemand::TabStats | NerdStatsDemand::BrowserSummary;
static constexpr auto view_demand_kinds = NerdStatsDemand::Navigation | NerdStatsDemand::Renderer | NerdStatsDemand::Compositor;

NerdStatsDemand nerd_browser_demand(NerdStatsDemand requested, NerdDemandSettings const& settings)
{
    if (!settings.nerd_mode)
        return NerdStatsDemand::None;
    return requested & browser_demand_kinds;
}

NerdStatsDemand nerd_view_demand(NerdStatsDemand requested, bool view_is_visible, NerdDemandSettings const& settings)
{
    if (!settings.nerd_mode)
        return NerdStatsDemand::None;
    auto demand = requested & view_demand_kinds;
    // NB: Only the renderer's and compositor's figures (Tier 3) cost work while the page runs, so only they wait for the
    //     view to show. Navigation (Tier 2) is sent once a response or load event happens.
    if (!view_is_visible)
        demand &= NerdStatsDemand::Navigation;
    if (!settings.collect_renderer_stats)
        demand &= ~NerdStatsDemand::Renderer;
    return demand;
}

NerdMergedDemand nerd_merge_demand(ReadonlySpan<NerdInterestInput> interests, ReadonlySpan<NerdViewInput> views, NerdDemandSettings const& settings)
{
    auto view_is_visible = [&](u64 view_id) {
        for (auto const& view : views) {
            if (view.view_id == view_id)
                return view.is_visible;
        }
        return false;
    };
    auto window_shows_pages = [&](u64 window_key) {
        for (auto const& view : views) {
            if (view.window_key == window_key && view.is_visible)
                return true;
        }
        return false;
    };

    auto browser = NerdStatsDemand::None;
    HashMap<u64, NerdStatsDemand> requested_by_view;
    auto add_view_demand = [&](u64 view_id, NerdStatsDemand demand) {
        requested_by_view.set(view_id, requested_by_view.get(view_id).value_or(NerdStatsDemand::None) | demand);
    };

    for (auto const& interest : interests) {
        if (!interest.is_active)
            continue;
        switch (interest.target) {
        case NerdInterestTarget::Global:
            browser |= interest.demand;
            break;
        case NerdInterestTarget::Window:
            if (!window_shows_pages(interest.window_key))
                break;
            browser |= interest.demand;
            // NB: The window's hidden tabs keep their navigation figures, for their tooltips and diagnostics.
            for (auto const& view : views) {
                if (view.window_key == interest.window_key)
                    add_view_demand(view.view_id, view.is_visible ? interest.demand : interest.demand & NerdStatsDemand::Navigation);
            }
            break;
        case NerdInterestTarget::Tab:
            // NB: A surface showing one tab, such as a built-in page in a background tab, wants nothing while it is hidden.
            if (!interest.view_id.has_value() || !view_is_visible(*interest.view_id))
                break;
            browser |= interest.demand;
            add_view_demand(*interest.view_id, interest.demand);
            break;
        }
    }

    NerdMergedDemand merged;
    merged.browser = nerd_browser_demand(browser, settings);
    for (auto const& it : requested_by_view) {
        if (auto demand = nerd_view_demand(it.value, view_is_visible(it.key), settings); demand != NerdStatsDemand::None)
            merged.views.set(it.key, demand);
    }
    return merged;
}

u32 nerd_emission_delay_ms(Optional<u64> milliseconds_since_last_emission, u32 sample_interval_ms)
{
    if (!milliseconds_since_last_emission.has_value() || *milliseconds_since_last_emission >= sample_interval_ms)
        return nerd_burst_coalescing_ms;
    return max(nerd_burst_coalescing_ms, static_cast<u32>(sample_interval_ms - *milliseconds_since_last_emission));
}

static constexpr float text_contrast = 4.5f;
static constexpr float mark_contrast = 3.0f;

Optional<QColor> nerd_pressure_color(PressureLevel level, QColor const& background, NerdInk ink)
{
    Optional<QColor> base;
    switch (level) {
    case PressureLevel::Normal:
        return {};
    case PressureLevel::Warm:
        base = Theme::color_theme_base_color(WebView::ColorTheme::Saffron);
        break;
    case PressureLevel::High:
        base = Theme::color_theme_base_color(WebView::ColorTheme::Cherry);
        break;
    }
    VERIFY(base.has_value());
    return Theme::with_minimum_contrast(*base, background, ink == NerdInk::Text ? text_contrast : mark_contrast);
}

QColor nerd_status_color(NerdStatusTone tone, QColor const& muted_text, QColor const& background)
{
    switch (tone) {
    case NerdStatusTone::Neutral:
        return muted_text;
    case NerdStatusTone::RedirectOrCached:
        return Theme::with_minimum_contrast(QColor(BrandColors::SlateBlue900), background, text_contrast);
    case NerdStatusTone::ClientError:
        return *nerd_pressure_color(PressureLevel::Warm, background, NerdInk::Text);
    case NerdStatusTone::ServerError:
        return *nerd_pressure_color(PressureLevel::High, background, NerdInk::Text);
    }
    VERIFY_NOT_REACHED();
}

QColor nerd_muted_text_color(QColor const& text, QColor const& background)
{
    static constexpr float text_weight = 0.75f;
    auto blend = [&](float a, float b) { return (a * text_weight) + (b * (1 - text_weight)); };
    auto muted = QColor::fromRgbF(blend(text.redF(), background.redF()), blend(text.greenF(), background.greenF()), blend(text.blueF(), background.blueF()));
    return Theme::with_minimum_contrast(muted, background, text_contrast);
}

}
