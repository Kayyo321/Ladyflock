/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/kmalloc.h>
#include <LibCore/Timer.h>
#include <LibWebView/Settings.h>
#include <LibWebView/TabPerformanceStats.h>
#include <LibWebView/TelemetrySampling.h>

namespace WebView {

// Samples what each tab and the whole browser use (NerdMode.md §4.1 and §8). It has two independent demands: the legacy
// debug monitor (ShowTabPerformanceMonitor), which wants the tab statistics at 500 ms for as long as it is on, and Nerd
// Mode, which wants the tab statistics at its configured interval and the 1 Hz browser summary only while the UI has a
// surface showing them (BrowserNerdStats::demand()). When both ask for the tab statistics, they are taken at the faster
// of the two intervals (TelemetrySchedule::tab_interval_for()). With neither, it runs no timer, holds no tab state and has every
// RequestServer stop reporting network use.
class WEBVIEW_API TabPerformanceMonitor final : public SettingsObserver {
public:
    AK_ALLOC_WITH_KMALLOC;

    static TabPerformanceMonitor& the();

    // Whether the tab statistics are sampled, for either demand.
    bool enabled() const { return m_samples_tabs; }
    bool samples_browser_summary() const { return m_schedule.runs_browser_summary(); }

    static void did_present(u64 view_id);
    static void forget_view(u64 view_id);
    // Every RequestServer reports its clients' network use to the monitor while it samples the tabs. This also tells a
    // RequestServer that was launched or relaunched what it missed.
    static void configure(Requests::RequestControlClient&);

    // The monotonic clock that every deadline and sample is taken from.
    void set_clock(Function<MonotonicTime()>);

private:
    TabPerformanceMonitor();

    virtual void config_variable_changed(ConfigVariableID) override;
    virtual void nerd_mode_changed() override;

    struct Tab {
        TabPerformanceAccumulator accumulator;
        Optional<u64> navigation_listener_id;
        // NB: Only a tab's top-level view gets a listener, so an owned view is looked up once.
        bool looked_up_view { false };
    };

    MonotonicTime now() const { return m_clock(); }
    void update_demand();
    void schedule_next_sample();
    void sample();
    Vector<ProcessUsageReading> read_processes();
    void sample_tabs(MonotonicTime, ReadonlySpan<ProcessUsageReading>);
    void sample_browser_summary(MonotonicTime, ReadonlySpan<ProcessUsageReading>);
    Tab& tab(u64 view_id);
    void forget_all_tabs();
    void open_attribution_epoch();
    void configure_request_servers();

    Function<MonotonicTime()> m_clock;
    bool m_samples_tabs { false };
    TelemetrySchedule m_schedule;
    RefPtr<Core::Timer> m_timer;
    HashMap<u64, Tab> m_tabs;
    BrowserTelemetryAccumulator m_browser_summary;
    NetworkUsageReporting m_network_usage_reporting;
    u64 m_attribution_epoch { 0 };
};

}
