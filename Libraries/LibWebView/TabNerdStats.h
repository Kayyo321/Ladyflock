/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/Time.h>
#include <AK/Types.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibCompositing/Types.h>
#include <LibWebCommon/WebView/NerdStats.h>
#include <LibWebView/DiscardBlockers.h>
#include <LibWebView/Export.h>
#include <LibWebView/ProcessType.h>

// The browser-side types of Nerd Mode (NerdMode.md §4), and the pure calculations that every producer and surface
// shares, so that they count, compare and word things the same way. The per-document samples, NerdStatsSource and
// NerdStatsDemand come from LibWebCommon/WebView/NerdStats.h.

namespace WebView {

// The processes of one type, each counted once.
struct ProcessTypeTelemetry {
    ProcessType type { ProcessType::Browser };
    u32 count { 0 };
    u64 memory_bytes { 0 };
    double cpu_percent { 0 };
};

// The whole browser, sampled once a second. Every live process counts once, however many tabs share it. The UI adds
// the counts of loaded and discarded tabs from the tab inventory that the consuming surface may see.
struct BrowserTelemetrySnapshot {
    u64 total_memory_bytes { 0 };
    double total_cpu_percent { 0 };
    u32 total_process_count { 0 };
    bool gpu_painting_enabled { false };
    // Absent until it was measured for the scope the snapshot is shown in.
    Optional<u64> http_disk_cache_bytes;
    u64 http_disk_cache_limit_bytes { 0 };
    // In the order of ProcessType, with only the types that have a process.
    Vector<ProcessTypeTelemetry> by_process_type;
    // Some process had no reading, so the totals leave it out.
    bool is_partial { false };
};

// The browser-wide side of Nerd Mode in the Hub. It holds what the UI reported it wants (the tab statistics and the
// browser summary), which the tab monitor reads, and carries the browser summary the monitor takes to the UI. The legacy
// debug monitor's setting is a demand of its own, which this leaves alone.
class WEBVIEW_API BrowserNerdStats {
public:
    AK_ALLOC_WITH_KMALLOC;

    static BrowserNerdStats& the();

    NerdStatsDemand demand() const { return m_demand; }
    bool wants(NerdStatsDemand kind) const { return has_flag(m_demand, kind); }
    void set_demand(NerdStatsDemand);
    // Called once the demand changed. The tab monitor starts and stops its sampling from here.
    Function<void()> on_demand_change;

    // Sends the summary to the UI, if the UI still wants one.
    void publish_browser_telemetry(BrowserTelemetrySnapshot const&);
    // How the summary reaches the UI, which the Hub's connection to the UI sets.
    Function<void(BrowserTelemetrySnapshot const&)> on_browser_telemetry;

private:
    BrowserNerdStats() = default;

    NerdStatsDemand m_demand { NerdStatsDemand::None };
};

// One process's reading, as a producer gathers them. Readings that name the same PID count once.
struct ProcessTelemetryReading {
    pid_t pid { 0 };
    ProcessType type { ProcessType::Browser };
    Optional<u64> memory_bytes;
    Optional<double> cpu_percent;
};

// Totals the readings, each PID once, so that two tabs sharing one 100 MB process make 100 MB. A combined Browser
// process, the UI and Hub in one, is one PID too. The fields other than the process figures are left at their defaults.
WEBVIEW_API BrowserTelemetrySnapshot summarize_browser_telemetry(ReadonlySpan<ProcessTelemetryReading>);

// Adds the UI process's own reading to the Hub's snapshot. Only a UI in a process apart from the Hub may do this, as
// the Hub's snapshot then has no reading of it.
WEBVIEW_API void add_ui_process_reading(BrowserTelemetrySnapshot&, ProcessTelemetryReading const&);

// How hard a tab presses on the machine, which the surfaces tint by (NerdMode.md §7).
enum class PressureLevel : u8 {
    Normal,
    Warm,
    High,
};

// NB: The memory thresholds are in decimal MB, as every readout of memory is, so a tab whose pill reads "256 MB" is warm.
//     The share of a memory limit is taken of the limit as it is set, in MiB.
inline constexpr u64 nerd_mode_warm_memory_bytes = 256'000'000;
inline constexpr u64 nerd_mode_high_memory_bytes_without_limit = 768'000'000;
inline constexpr double nerd_mode_warm_cpu_percent = 50;
inline constexpr double nerd_mode_high_cpu_percent = 100;
inline constexpr double nerd_mode_warm_animation_frames_per_second = 30;

struct PressureInputs {
    // What the tab is charged for, shared processes in full.
    Optional<u64> memory_bytes;
    // What each WebContent process that hosts the tab's documents uses. The memory limit applies to each process on
    // its own, so a tab is near the limit only when one of them is.
    ReadonlySpan<u64> contributing_process_memory_bytes;
    // The effective limit for each WebContent process, or 0 for no limit.
    u64 web_content_memory_limit_bytes { 0 };
    Optional<double> cpu_percent;
    Optional<double> frames_per_second;
    // The page runs an animation, which a low frame rate then shows to be janky. An idle page presents few frames.
    bool is_animating { false };
};

// High when a contributing process uses at least 75% of its limit (or 768 MB with no limit), or CPU is at least 100%.
// Warm when the tab uses at least 256 MB, CPU is at least 50%, or an animation runs at under 30 FPS. Network errors and
// navigation latency have their own indicators.
WEBVIEW_API PressureLevel pressure_level(PressureInputs const&);

// The process that is closest to the limit, which is the one a tab reports against it.
WEBVIEW_API Optional<u64> most_constrained_process_memory_bytes(ReadonlySpan<u64>);

// How much of the limit the bytes are, in percent, or nothing when there is no limit.
WEBVIEW_API Optional<double> percent_of_memory_limit(u64 bytes, u64 limit_bytes);

// How long until a hidden tab is eligible to be discarded for inactivity, or nothing when it is not counting down: the
// policy is off, something keeps the tab, it is not hidden, or it was asked to be discarded already and the user has yet
// to see it. This only describes inactivity, not memory pressure.
WEBVIEW_API Optional<i64> seconds_until_discard_eligible(Optional<AK::Duration> minimum_time_hidden, DiscardBlockers blockers_after_inactivity, Optional<MonotonicTime> hidden_since, bool discard_requested, MonotonicTime now);

// "412 ms", "1.4 s", "42 s", "4m 05s", "1h 42m" or "3d 4h".
WEBVIEW_API String format_duration_ms(u64 milliseconds);

// "1,842" up to 99,999, then "184K", "18.4M" or "1.2G".
WEBVIEW_API String format_compact_count(u64);

// Every digit, grouped by thousands: "125,829,120".
WEBVIEW_API String format_grouped_count(u64);

}
