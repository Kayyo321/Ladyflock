/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashMap.h>
#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Time.h>
#include <AK/Types.h>
#include <AK/Vector.h>
#include <LibCompositing/Types.h>
#include <LibURL/URL.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/TabNerdStats.h>
#include <LibWebView/TabPerformanceStats.h>

#include <QColor>

class QFontMetrics;

// What every Nerd Mode surface shares (NerdMode.md §5, §7): a tab's figures joined into one view model, the words each
// surface shows them in, the rule for what a browsing scope may see of the browser, how demand is merged and how often
// a window repaints, and the colors of pressure and status. All of it is pure, so it is the same on every surface and
// can be tested without a browser. NerdTelemetry.h feeds it from the live tabs.

namespace Ladybird {

// The browsing session a surface shows, or that a tab belongs to (NerdMode.md rule 5, §4.1).
enum class NerdScopeKind : u8 {
    Default,
    NamedIdentity,
    Private,
};

struct NerdScope {
    NerdScopeKind kind { NerdScopeKind::Default };
    // The named identity, empty for the others.
    String identity_id;

    // A private window is private whatever its identity. An empty identity is the default one.
    static NerdScope from(WebView::IsPrivate, StringView identity_id);

    bool operator==(NerdScope const&) const = default;
};

// "default", "private" or the identity's ID, as "Identity: …" shows it.
String nerd_scope_label(NerdScope const&);
// "default", "private" or the name the user gave the named identity, which a surface shows to the user. The ID stands in
// for a name that is not known, as for an identity none of whose tabs is loaded.
String nerd_scope_display_label(NerdScope const&, StringView identity_name);

// Whether a surface in the consumer's scope may count or show a tab. A tab whose scope is unknown, like one restored
// from an earlier run that has not loaded, is never shown: its scope cannot be established. The scopes must match
// completely, so an empty identity on either side matches only the default identity.
bool nerd_scope_includes(NerdScope const& consumer, Optional<NerdScope> const& tab);

// What a surface in a scope may see of the browser as a whole. Every surface asks this one table, so the toolbar strip,
// the Task Manager, the version page and the Dashboard agree.
struct NerdScopePolicy {
    // ALL memory, CPU and process count, which count every process once and name none of them.
    bool browser_totals { false };
    // How many processes of each type there are, and their memory and CPU.
    bool process_type_breakdown { false };
    // The HTTP disk cache size. RequestServer measures it across every identity's cache at once, so no figure for a
    // single identity or a private session exists.
    bool disk_cache { false };
    // Rows for individual processes, which name the tabs and sites of other sessions.
    bool process_list { false };
    // Links into the Task Manager, which shows every session's processes.
    bool task_manager_links { false };
};
NerdScopePolicy nerd_scope_policy(NerdScopeKind);

// The browser summary with what the scope may not see removed, which is what a surface in that scope shows.
WebView::BrowserTelemetrySnapshot scoped_browser_telemetry(WebView::BrowserTelemetrySnapshot, NerdScopeKind);

// The tabs a surface in a scope may count (NerdMode.md §5.6), from the inventory the UI keeps. The browser summary has
// no tab counts of its own. A tab's memory counts shared processes in full, so a sum over tabs would count them more
// than once; deduplicated WebContent memory comes from the browser summary's WebContent row instead.
struct NerdTabInventory {
    u32 total { 0 };
    u32 loaded { 0 };
    // Restored and not yet loaded.
    u32 deferred { 0 };
    u32 discarded { 0 };
};

// In a browser whose Hub runs in a process of its own, the Hub reports itself as the Browser process, as it cannot tell
// that the UI is apart. This names it the Hub, which the UI's own reading then joins as the UI.
void relabel_browser_process_as_hub(WebView::BrowserTelemetrySnapshot&);

enum class NerdTabLifecycle : u8 {
    Loaded,
    // Restored from an earlier run, and not selected since.
    Deferred,
    Discarded,
};

// Everything the surfaces show of one tab, joined from the tab, its view and the browser. Figures that were not measured
// are absent, and the surfaces leave them out.
struct TabNerdSnapshot {
    String title;
    // The URL the tab shows, without credentials.
    String url;
    Optional<NerdScope> scope;
    NerdTabLifecycle lifecycle { NerdTabLifecycle::Loaded };
    bool is_visible { false };
    bool is_pinned { false };
    bool is_loading { false };
    bool renderer_crashed { false };

    // The process hosting the top-level document. The child ID stays with that process for its life, so a link to it
    // goes by the ID rather than by the PID, which the system can reuse.
    Optional<u64> child_id;
    Optional<pid_t> pid;

    // Only while the tab statistics are collected.
    Optional<WebView::TabPerformanceStats> performance;
    // The limit each WebContent process is held to, or 0 for none.
    u64 memory_limit_bytes { 0 };
    WebView::PressureLevel pressure { WebView::PressureLevel::Normal };

    Optional<WebView::TabNavigationStats> navigation;
    // Only while it is current: a page that is hidden stops sampling, and its last sample is dropped.
    Optional<WebView::RendererNerdStats> renderer;
    Optional<Compositing::CompositorFrameStats> compositor;
    // Every request content blocking stopped, before it de-duplicates them by host and kind.
    Optional<u32> blocked_request_count;

    double device_pixel_ratio { 1 };
    double zoom_level { 1 };

    // The tab's memory and CPU include whole processes other tabs use too, and are marked with "*".
    bool shares_processes() const { return performance.has_value() && performance->other_tabs_sharing_processes > 0; }
    bool is_live() const { return lifecycle == NerdTabLifecycle::Loaded && !renderer_crashed; }
};

// A renderer sample older than this is no longer shown, as its page stopped sampling.
inline constexpr AK::Duration nerd_renderer_stats_max_age = AK::Duration::from_seconds(3);

// The pressure of a tab (NerdMode.md §7). The most constrained process stands for the tab against the per-process
// limit, and a running animation makes a low frame rate count.
WebView::PressureLevel nerd_pressure_level(WebView::TabPerformanceStats const&, Optional<WebView::RendererNerdStats> const&, u64 memory_limit_bytes);

// What each pressure level means, for those who cannot tell the colors apart (NerdMode.md §7).
StringView nerd_pressure_description(WebView::PressureLevel);

// Memory as the compact readouts show it: "4.2 MB", "48 MB", "1.2 GB", "12 GB". It counts in the same decimal units as
// format_performance_bytes(), so a pill and the tooltip under it agree.
String nerd_compact_memory_text(u64 bytes);

// The tab's memory pill (NerdMode.md §5.1A): "48 MB", "48 MB*" for a shared process, "Zz" for a tab without a renderer,
// or nothing while there is no reading.
Optional<String> nerd_memory_pill_text(TabNerdSnapshot const&);
// The widest forms a pill shows, which its width is reserved for so that the pill never resizes between samples. Which
// is widest depends on the font, so the reserved width is the widest of them in the pill's own tabular font.
ReadonlySpan<StringView> nerd_memory_pill_width_templates();
int nerd_memory_pill_reserved_width(QFontMetrics const&);

// The trailing stat of a vertical tab: "48 MB · 2%" with CPU, "48 MB" at rest, or "Zz".
Optional<String> nerd_vertical_tab_stat_text(TabNerdSnapshot const&, bool with_cpu);
ReadonlySpan<StringView> nerd_vertical_tab_stat_width_templates();
int nerd_vertical_tab_stat_reserved_width(QFontMetrics const&);
// The micro-label of a pinned tile: "48M" or "1.2G".
Optional<String> nerd_pinned_micro_label(TabNerdSnapshot const&);

// "412ms", "1.4s", "12s" or "2m 05s", for the chips, which have no room for spaces.
String nerd_compact_duration_ms(u64 milliseconds);

// "TLS 1.3" from OpenSSL's "TLSv1.3".
String nerd_tls_version_display(StringView);
// "H3", "H2" or "H1" from the ALPN identifier, or nothing when it is unknown.
Optional<StringView> nerd_protocol_chip_label(StringView alpn);
// "HTTP/2 (ALPN h2)".
Optional<String> nerd_protocol_description(StringView alpn);
// "Miss", "Hit" or "Revalidated".
StringView nerd_cache_state_label(Requests::CacheState);

// The address bar's status chip (NerdMode.md §5.4A): "H3 200", "H2 304" or "H1 404". Only for an HTTP response.
Optional<String> nerd_status_chip_text(WebView::TabNavigationStats const&);

// How the status chip is tinted: neutral for success, slate for a redirect or a response from the cache, saffron for a
// client error and cherry for a server error.
enum class NerdStatusTone : u8 {
    Neutral,
    RedirectOrCached,
    ClientError,
    ServerError,
};
NerdStatusTone nerd_status_tone(WebView::TabNavigationStats const&);

// The load time chip: "412ms" or "1.4s", once the load event has fired.
Optional<String> nerd_load_time_chip_text(WebView::TabNavigationStats const&);

// The phases of the document's response (NerdMode.md §4.2), in order. A phase that was not measured, as on a reused
// connection or a response from the cache, is left out rather than shown as 0.
enum class NerdWaterfallPhase : u8 {
    DNS,
    TCP,
    TLS,
    Waiting,
    Download,
};
struct NerdWaterfallSegment {
    NerdWaterfallPhase phase { NerdWaterfallPhase::DNS };
    // From the start of the first phase.
    i64 start_microseconds { 0 };
    i64 duration_microseconds { 0 };

    bool operator==(NerdWaterfallSegment const&) const = default;
};
Vector<NerdWaterfallSegment> nerd_waterfall_segments(Requests::RequestTimingInfo const&);
// "DNS", "TCP", "TLS", "TTFB" or "Body".
StringView nerd_waterfall_phase_label(NerdWaterfallPhase);
// What the waterfall shows, in words, for its accessible name: "DNS 12 ms, TCP 24 ms, time to first byte 185 ms,
// body 160 ms; 381 ms in all".
String nerd_waterfall_text_equivalent(ReadonlySpan<NerdWaterfallSegment>);

// The load time chip's tooltip: "DNS 12ms · TCP 24ms · TLS 31ms · TTFB 185ms · Body 160ms · 1.2 MB".
Optional<String> nerd_timing_breakdown_text(WebView::TabNavigationStats const&);

// One row of the tab tooltip (NerdMode.md §5.1B). The label and value are apart so that a surface can lay them out in
// columns rather than line them up with spaces.
struct NerdTooltipRow {
    String label;
    String value;

    bool operator==(NerdTooltipRow const&) const = default;
};
struct NerdTabTooltip {
    // The title and the URL, then for a tab without a renderer one line saying so.
    Vector<String> header;
    Vector<NerdTooltipRow> rows;
};
NerdTabTooltip nerd_tab_tooltip(TabNerdSnapshot const&);
// The tooltip as plain text: the header, a blank line, then one row a line.
String nerd_tab_tooltip_text(TabNerdSnapshot const&);

// Copy Tab Diagnostics (NerdMode.md §5.1C): a summary to paste, and the same as JSON.
String nerd_tab_diagnostics_text(TabNerdSnapshot const&);
String nerd_tab_diagnostics_json(TabNerdSnapshot const&);

// The browser-wide summary of the toolbar strip: "ALL 1.12 GB · 14 procs · 12%", from a snapshot already scoped for
// the surface. Nothing when the scope may not show totals.
Optional<String> nerd_browser_summary_text(WebView::BrowserTelemetrySnapshot const&, NerdScopeKind);
// "6 WebContent, 2 RequestServer, 1 Compositor".
Optional<String> nerd_process_type_breakdown_text(WebView::BrowserTelemetrySnapshot const&, NerdScopeKind);
// One line for each process type, with its memory and CPU, for the ALL tooltip: "6 WebContent · 612.0 MB · 8.0% CPU".
// Empty when the scope may not show them.
Vector<String> nerd_process_type_breakdown_lines(WebView::BrowserTelemetrySnapshot const&, NerdScopeKind);

// Whether a tab's last statistics sample may be shown as its current figures, its child ID included (NerdMode.md §4,
// §5.1C): only while the samples are collected, and only if it is of the process that hosts the tab now, which a
// crashed tab has none of. A sample of a process the tab left would pair the old child ID with the new PID.
bool nerd_tab_sample_is_current(bool statistics_are_collected, Optional<pid_t> live_pid, pid_t sample_pid);

// Which documents the renderer's DOM counts cover (NerdMode.md §4.3): the top-level document with its shadow trees, but
// none of the documents inside its frames, whichever process hosts them. "Top-level document only (excludes 2 frame
// documents)".
String nerd_dom_count_coverage_text(WebView::RendererNerdStats const&);

// The muted tags of the hovered link (NerdMode.md §5.7): "[ext]" for another origin, "[http]" from a secure page,
// "[js]", "[mailto]", and "[-N tracking parameters]" for what URL sanitization would strip, which the caller counts.
struct NerdHoverTag {
    String text;
    // Tinted as a warning, as "[http]" is.
    bool is_warning { false };

    bool operator==(NerdHoverTag const&) const = default;
};
Vector<NerdHoverTag> nerd_hover_link_tags(URL::URL const& link, Optional<URL::URL> const& page, size_t stripped_tracking_parameters);

// What surfaces want of the Hub, with Nerd Mode and its settings applied. The browser-wide kinds are TabStats and
// BrowserSummary; a view's kinds are Navigation, Renderer and Compositor. Only a visible view gets the renderer's and
// compositor's (Tier 3); a hidden one keeps Navigation (Tier 2), which is event-driven and costs nothing while the page
// is idle, so a background tab's tooltip and diagnostics still have its response (NerdMode.md §4.2, §5.1B).
struct NerdDemandSettings {
    bool nerd_mode { false };
    bool collect_renderer_stats { true };
};
WebView::NerdStatsDemand nerd_browser_demand(WebView::NerdStatsDemand requested, NerdDemandSettings const&);
WebView::NerdStatsDemand nerd_view_demand(WebView::NerdStatsDemand requested, bool view_is_visible, NerdDemandSettings const&);

// What one surface's interest asks for (see NerdTelemetry::Interest), and what it is about.
enum class NerdInterestTarget : u8 {
    // What a window's surfaces show of its displayed tabs.
    Window,
    // What a surface shows of one tab.
    Tab,
    // A surface of no window, which says itself whether it is shown.
    Global,
};
struct NerdInterestInput {
    NerdInterestTarget target { NerdInterestTarget::Global };
    // The window of a Window interest.
    u64 window_key { 0 };
    // The view of a Tab interest, or nothing for a tab that has not loaded.
    Optional<u64> view_id;
    WebView::NerdStatsDemand demand { WebView::NerdStatsDemand::None };
    bool is_active { true };
};
// Each live view, the window it is in, and whether that window published it as visible.
struct NerdViewInput {
    u64 view_id { 0 };
    u64 window_key { 0 };
    bool is_visible { false };
};
struct NerdMergedDemand {
    WebView::NerdStatsDemand browser { WebView::NerdStatsDemand::None };
    // Only the views that are asked for something. Every other view is asked for nothing.
    HashMap<u64, WebView::NerdStatsDemand> views;
};
// Merges the interests. A window shows pages while one of its views is visible, as hidden and minimized windows have none;
// only then do its Window interests count, for its visible views and, for Navigation alone, its hidden ones. A Tab
// interest counts while its view is visible, and a Global one while it is active.
NerdMergedDemand nerd_merge_demand(ReadonlySpan<NerdInterestInput>, ReadonlySpan<NerdViewInput>, NerdDemandSettings const&);

// How long a window waits before telling its surfaces that figures changed. The Hub sends every tab's figures in one
// burst a tick, so the first change waits a moment for the rest of the burst, and a window repaints at most once an
// interval.
inline constexpr u32 nerd_burst_coalescing_ms = 20;
u32 nerd_emission_delay_ms(Optional<u64> milliseconds_since_last_emission, u32 sample_interval_ms);

// The colors of pressure and status (NerdMode.md §7), made from the Saffron and Cherry color themes' hues and adjusted
// against the background they sit on until they meet WCAG AA there: 4.5:1 for text, 3:1 for a bar or dot. Pass the
// background of the surface, the private chrome's included. Normal pressure has no color of its own.
enum class NerdInk : u8 {
    Text,
    Mark,
};
Optional<QColor> nerd_pressure_color(WebView::PressureLevel, QColor const& background, NerdInk);
// The color of the status chip's text. A neutral chip takes the muted text color given.
QColor nerd_status_color(NerdStatusTone, QColor const& muted_text, QColor const& background);
// The muted text of a readout: the text color at 75% over the background, kept at 4.5:1.
QColor nerd_muted_text_color(QColor const& text, QColor const& background);

}
