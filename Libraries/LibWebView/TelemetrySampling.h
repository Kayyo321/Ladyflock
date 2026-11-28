/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashMap.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/Time.h>
#include <AK/Types.h>
#include <LibCore/Platform/ProcessResourceUsage.h>
#include <LibWebView/Export.h>
#include <LibWebView/ProcessType.h>
#include <LibWebView/TabNerdStats.h>

// The timing and accounting that TabPerformanceMonitor runs on (NerdMode.md §4.1 and §8). These take the time from
// their callers and know nothing of processes or views, so the monitor's behaviour can be tested with any clock.

namespace WebView {

// When the monitor's two samplings are due: the tab statistics at their configured interval, and the browser summary
// once a second. Each keeps an absolute deadline that advances from the previous deadline rather than from when it ran,
// so neither drifts. A sampling that starts while the other runs is aligned to it, so both fall due together whenever
// their intervals allow, as a 500 ms tab interval does with the summary every other time, and then share one reading of
// the processes. A sampling that fell more than an interval behind, as after the machine slept, skips what it missed.
class WEBVIEW_API TelemetrySchedule {
public:
    static constexpr AK::Duration browser_summary_interval = AK::Duration::from_seconds(1);
    // The legacy debug monitor (ShowTabPerformanceMonitor) always sampled the tabs at this interval.
    static constexpr AK::Duration legacy_tab_interval = AK::Duration::from_milliseconds(500);

    // The interval the tab statistics are taken at for the two demands, or nothing when neither asks. Each demand is
    // independent, so when both ask the faster interval serves both: the legacy monitor keeps its 500 ms cadence
    // whatever Nerd Mode's interval is, and a faster Nerd Mode interval still has its way.
    static Optional<AK::Duration> tab_interval_for(bool legacy, Optional<AK::Duration> nerd_mode);

    struct Due {
        bool tab_statistics { false };
        bool browser_summary { false };

        bool any() const { return tab_statistics || browser_summary; }
    };

    // Starts, retimes or stops (with nothing) the tab statistics. They are due at once when they start, and a new
    // interval counts from the last time they were taken.
    void set_tab_interval(MonotonicTime now, Optional<AK::Duration>);
    // Starts or stops the browser summary, which is due at once when it starts.
    void set_browser_summary(MonotonicTime now, bool enabled);

    bool is_idle() const { return !m_tab.has_value() && !m_summary.has_value(); }
    Optional<AK::Duration> tab_interval() const;
    bool runs_browser_summary() const { return m_summary.has_value(); }

    // The earliest deadline, which is when the caller should call take_due() next.
    Optional<MonotonicTime> next_deadline() const;

    // Which samplings are due by now, and moves their deadlines on.
    Due take_due(MonotonicTime now);

private:
    struct Stream {
        AK::Duration interval;
        MonotonicTime deadline;
        Optional<MonotonicTime> last_taken;
        // Its next deadline is moved onto the other sampling's grid once it was first taken.
        bool aligns_with_other { false };
    };

    static void advance(Stream&, MonotonicTime now, Optional<Stream> const& other);

    Optional<Stream> m_tab;
    Optional<Stream> m_summary;
};

// One process as the monitor read it, or did not manage to read it.
struct ProcessUsageReading {
    // Stays with one process for its lifetime. The browser itself is child 0.
    u64 child_id { 0 };
    pid_t pid { 0 };
    ProcessType type { ProcessType::Browser };
    Optional<Core::Platform::ProcessResourceUsage> usage;
};

// Turns successive readings of every process into the browser summary. CPU comes from how much CPU time each process
// used since its previous reading, which is tracked by child ID, so a process that exited and one that reuses its PID
// are never compared. A process without a reading, or one seen for the first time, has no CPU figure, which makes the
// snapshot partial.
class WEBVIEW_API BrowserTelemetryAccumulator {
public:
    // The snapshot for the readings, or nothing for the first readings after construction or reset(), which only set
    // the baseline. The readings may name a PID more than once, as a combined Browser process can be; it counts once.
    Optional<BrowserTelemetrySnapshot> sample(MonotonicTime, ReadonlySpan<ProcessUsageReading>);

    // Forgets every baseline, as when the summary stops, so that it starts over when it resumes.
    void reset();

private:
    HashMap<u64, u64> m_cpu_time_microseconds_by_child;
    Optional<MonotonicTime> m_previous_sample;
};

// The browser's side of RequestServer's network use reports. Each time reporting is turned on it gets a new
// generation, which every report echoes, so a report that was already queued when reporting was turned off and on
// again is dropped rather than counted twice or against documents that were not being observed.
class WEBVIEW_API NetworkUsageReporting {
public:
    bool is_enabled() const { return m_enabled; }
    u64 generation() const { return m_generation; }

    // Returns whether this changed anything that RequestServer has to hear of.
    bool set_enabled(bool);

    bool accepts(u64 report_generation) const { return m_enabled && report_generation == m_generation; }

private:
    bool m_enabled { false };
    u64 m_generation { 0 };
};

}
