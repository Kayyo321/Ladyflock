/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/Time.h>
#include <AK/Types.h>
#include <AK/Vector.h>
#include <LibGfx/Size.h>
#include <UI/Qt/NerdPresentation.h>

#include <QColor>

class QFontMetrics;

// What the window's own Nerd Mode surfaces show (NerdMode.md §5.2, §5.3, §5.7): the toolbar's telemetry strip, the pane
// bars of a split view, the find bar's latency, the viewport readout while the window resizes and the pill over a
// picture-in-picture video. All of it is pure, so it can be tested without a browser; the widgets only lay it out.

namespace Ladybird {

// The segments of the telemetry strip, in the order they show. The browser-wide summary sits apart at the strip's end.
enum class NerdStripSegmentID : u8 {
    CPU,
    Memory,
    GC,
    Network,
    FPS,
    DOM,
    Layers,
    PID,
    Navigation,
    All,
};
inline constexpr size_t nerd_strip_segment_count = 10;
ReadonlySpan<NerdStripSegmentID> nerd_strip_segment_ids();

// What a segment is called in its menu, its accessible name and its tooltip: "CPU", "Memory", "Renderer heap", …
StringView nerd_strip_segment_name(NerdStripSegmentID);

// The segments the person chose to show, from the strip's menu. All of them by default.
class NerdStripSegmentSet {
public:
    static NerdStripSegmentSet all();

    bool contains(NerdStripSegmentID id) const { return (m_bits & bit(id)) != 0; }
    void set(NerdStripSegmentID, bool);

    bool operator==(NerdStripSegmentSet const&) const = default;

private:
    static u16 bit(NerdStripSegmentID id) { return static_cast<u16>(1u << to_underlying(id)); }

    u16 m_bits { 0 };
};

// What the strip asks the Hub for while it shows. It follows only the segments chosen, never which of them fit, as each
// change of demand starts a new collection and drops what the view held.
WebView::NerdStatsDemand nerd_strip_demand(NerdStripSegmentSet);

// Whether the strip's row shows, and in which layout (NerdMode.md §3.3). The Nerd Mode strip shows while Nerd Mode and
// its strip setting are on; otherwise the legacy debug monitor's row shows its six columns unchanged.
struct NerdStripVisibility {
    bool row_is_visible { false };
    bool uses_nerd_layout { false };

    bool operator==(NerdStripVisibility const&) const = default;
};
NerdStripVisibility nerd_strip_visibility(bool nerd_mode, bool show_toolbar_strip, bool show_tab_performance_monitor, bool toolbar_is_visible);

// What a segment's click does (NerdMode.md §5.2).
enum class NerdStripAction : u8 {
    None,
    // The process, by its child ID, or the whole browser.
    OpenTaskManager,
    ToggleCompositorLayers,
    OpenInspector,
    OpenSiteTechnicalDetails,
};

// The ink a run of a segment's text is drawn in. The widget picks the color against the strip's actual background.
enum class NerdStripInk : u8 {
    Text,
    Muted,
    Warm,
    High,
    Download,
    Upload,
    RedirectOrCached,
    ClientError,
    ServerError,
};

// The color of a run on the strip's background, which meets WCAG AA there (4.5:1) in every theme, private ones too.
QColor nerd_strip_ink_color(NerdStripInk, QColor const& text, QColor const& background);

struct NerdStripRun {
    String text;
    NerdStripInk ink { NerdStripInk::Text };

    bool operator==(NerdStripRun const&) const = default;
};

struct NerdStripSegment {
    NerdStripSegmentID id { NerdStripSegmentID::CPU };
    // "CPU", "MEM", "GC", "FPS", "DOM", "LYR", "PID" or "ALL", drawn muted. The network and navigation segments have
    // none, as their arrows and protocol say what they are.
    StringView label;
    // The reading, or nothing while the segment has none yet. Its slot keeps its width either way.
    Vector<NerdStripRun> runs;
    String tooltip;
    String accessible_name;
    NerdStripAction action { NerdStripAction::None };
    // Whether the action may run here: a private or named-identity window has no Task Manager links.
    bool action_is_available { false };

    // The segment's text as one line, the label included.
    String text() const;
};

// What the strip shows of the window: its current tab, which may have no renderer, and the browser as a whole.
struct NerdStripInput {
    Optional<TabNerdSnapshot> tab;
    // The window's scope, or nothing while it cannot be established, as for a restored tab whose identity is not known
    // yet. A strip of unknown scope shows no browser-wide figures and no links (NerdMode.md §4.1).
    Optional<NerdScopeKind> scope { NerdScopeKind::Default };
    // Already scoped for the window (scoped_browser_telemetry()), or nothing while none was collected.
    Optional<WebView::BrowserTelemetrySnapshot> browser;
    NerdTabInventory inventory;
    // The renderer's figures are collected, as nerd_mode.collect_renderer_stats says.
    bool collects_renderer_stats { true };
    Optional<double> display_refresh_rate;
    Optional<bool> display_shows_high_dynamic_range;
    NerdStripSegmentSet enabled { NerdStripSegmentSet::all() };
    // The segments that have had a reading for the strip's tab since it was first shown (nerd_strip_segments_with_readings()).
    NerdStripSegmentSet ever_available { NerdStripSegmentSet::all() };
};

// The segments the strip has slots for, in order. A segment is left out when it cannot apply, such as the tab's segments
// for a tab without a renderer, or the browser-wide summary in a scope that may not see it.
//
// A segment without a reading is also left out until the tab first has one, rather than showing "FPS —" for a figure
// that may never come, such as the frame rate of a page that presents no frames. Once a reading came, the segment keeps
// its slot while the reading is missing, as when a background tab's renderer figures were let go, so that nothing moves
// when it returns. CPU and memory always keep theirs: they never hide, and the strip is laid out from them.
Vector<NerdStripSegment> nerd_strip_segments(NerdStripInput const&);
// The segments that show a reading for the input, whatever its ever_available.
NerdStripSegmentSet nerd_strip_segments_with_readings(NerdStripInput const&);

// The widest forms of a segment, which its slot is reserved for so that nothing moves as values change.
ReadonlySpan<StringView> nerd_strip_segment_width_templates(NerdStripSegmentID);
int nerd_strip_segment_reserved_width(NerdStripSegmentID, QFontMetrics const&);

// Which segments hide first on a narrow window: the navigation chip, then layers, DOM, the renderer heap and the browser
// summary, then the process ID, frame rate and network. CPU and memory never hide.
ReadonlySpan<NerdStripSegmentID> nerd_strip_hiding_order();

struct NerdStripSlot {
    NerdStripSegmentID id { NerdStripSegmentID::CPU };
    int width { 0 };
};
struct NerdStripPlacement {
    NerdStripSegmentID id { NerdStripSegmentID::CPU };
    int x { 0 };
    int width { 0 };

    bool operator==(NerdStripPlacement const&) const = default;
};
// Places the slots, given in the strip's order, between the start and the end: the tab's segments from the start with a
// separator between each two, and the browser summary against the end, at least the zone gap from them. Segments hide in
// the hiding order until the rest fit.
Vector<NerdStripPlacement> nerd_strip_layout(ReadonlySpan<NerdStripSlot>, int start, int end, int separator_width, int zone_gap);

// What Copy Snapshot puts on the clipboard: the tab's diagnostics and the browser summary the window may see.
String nerd_strip_snapshot_text(NerdStripInput const&);

// The telemetry of a split view's pane bar (NerdMode.md §5.3): "PID 41202 · 64 MB · 60 fps", or "64 MB · 60 fps" where
// the bar is narrower.
enum class NerdPaneLabelForm : u8 {
    Full,
    WithoutPID,
};
Optional<String> nerd_pane_bar_label(TabNerdSnapshot const&, NerdPaneLabelForm);
ReadonlySpan<StringView> nerd_pane_bar_label_width_templates(NerdPaneLabelForm);
int nerd_pane_bar_label_reserved_width(NerdPaneLabelForm, QFontMetrics const&);
// "720×840 CSS px · @2.0x", then the pane's PID, memory, CPU, frame rate and protocol, one a line.
String nerd_pane_bar_tooltip(TabNerdSnapshot const&, Gfx::IntSize css_size);

// "1.8 ms", "42 ms" or "1.2 s": how long a reply took.
String nerd_latency_text(AK::Duration);

// The find bar's count, with how long the page took to answer in Nerd Mode: "3 of 42 · 1.8 ms" or "No matches".
Optional<String> nerd_find_result_text(size_t current_match_index, Optional<size_t> total_match_count, Optional<AK::Duration> latency);
// The widest the latency makes the count, which the label reserves so that the field does not shrink and grow.
StringView nerd_find_latency_width_template();

// Times requests whose replies come back in the order they were sent and carry nothing to match them by, as the find
// bar's do: each reply takes the oldest request still waiting.
class NerdReplyLatency {
public:
    void did_send(MonotonicTime);
    // How long the oldest waiting request took, or nothing when no request waits. A request that waited longer than
    // maximum_wait is taken to have gone unanswered, as one sent to a page the renderer no longer knows is, and is
    // dropped first, so that the reply is timed from the request it answers.
    Optional<AK::Duration> did_reply(MonotonicTime);
    void clear() { m_sent.clear(); }
    size_t waiting_count() const { return m_sent.size(); }

    static constexpr AK::Duration maximum_wait = AK::Duration::from_seconds(5);

private:
    // NB: A process that crashed never replies to what waits, so beyond this many the queue is no longer trusted.
    static constexpr size_t maximum_waiting = 64;

    Vector<MonotonicTime> m_sent;
};

// "@2.0x" or "@1.25x".
String nerd_device_pixel_ratio_text(double);

// The readout while the window resizes (NerdMode.md §5.7): "1440 × 900 CSS px  (2880 × 1800 dev · @2.0x · 120 Hz · HDR)".
struct NerdViewportReadout {
    Gfx::IntSize css_size;
    Gfx::IntSize device_size;
    double device_pixel_ratio { 1 };
    Optional<double> refresh_rate;
    Optional<bool> shows_high_dynamic_range;
};
String nerd_viewport_readout_text(NerdViewportReadout const&);
// The page's size in CSS pixels, from its size in the window's logical pixels and its zoom.
Gfx::IntSize nerd_css_size(Gfx::IntSize logical_size, double zoom_level);

// The pill over a picture-in-picture video: "640×360 · 60 fps", or the size alone until the rate is known.
String nerd_picture_in_picture_text(Gfx::IntSize video_size, Optional<double> frames_per_second);

// Counts the frames a view presents, over the last second.
class NerdFrameRateMeter {
public:
    void start(MonotonicTime);
    void stop();
    void did_present(MonotonicTime);
    // Only once a whole second has been watched.
    Optional<double> frames_per_second(MonotonicTime now) const;
    bool is_running() const { return m_started_at.has_value(); }

private:
    Optional<MonotonicTime> m_started_at;
    Vector<MonotonicTime> m_presents;
};

}
