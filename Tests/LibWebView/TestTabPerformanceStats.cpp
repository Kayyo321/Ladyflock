/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibTest/TestCase.h>
#include <LibWebView/TabNerdStats.h>
#include <LibWebView/TabPerformanceStats.h>
#include <LibWebView/TelemetrySampling.h>

using Core::Platform::ProcessResourceUsage;
using WebView::TabPerformanceAccumulator;
using WebView::TabPerformanceStats;

TEST_CASE(cpu_uses_elapsed_time_and_can_exceed_one_hundred_percent)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    HashMap<u64, ProcessResourceUsage> processes;
    processes.set(1, { 10'000'000, 100 });
    processes.set(2, { 20'000'000, 200 });
    auto first = accumulator.sample(now, processes);
    EXPECT(!first.cpu_percent.has_value());
    EXPECT_EQ(*first.memory_bytes, 300u);
    processes.set(1, { 12'000'000, 100 });
    processes.set(2, { 21'400'000, 200 });
    auto second = accumulator.sample(now + AK::Duration::from_milliseconds(500), processes);
    EXPECT_EQ(*second.cpu_percent, 680.0);
    EXPECT_EQ(second.cpu_history.size(), 1u);
}

TEST_CASE(new_removed_and_reset_processes_do_not_create_cpu_spikes)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    HashMap<u64, ProcessResourceUsage> processes;
    processes.set(1, { 10'000'000, 100 });
    accumulator.sample(now, processes);
    processes.remove(1);
    processes.set(2, { 200'000'000, 200 });
    auto second = accumulator.sample(now + AK::Duration::from_seconds(1), processes);
    EXPECT(!second.cpu_percent.has_value());
    EXPECT_EQ(*second.memory_bytes, 200u);
    processes.set(2, { 100, 200 });
    auto reset = accumulator.sample(now + AK::Duration::from_seconds(2), processes);
    EXPECT(!reset.cpu_percent.has_value());
    auto missing = accumulator.sample(now + AK::Duration::from_seconds(3), {});
    EXPECT(!missing.cpu_percent.has_value());
    EXPECT(!missing.memory_bytes.has_value());
}

TEST_CASE(network_rates_use_a_rolling_second_and_actual_push_intervals)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    accumulator.add_network_bytes(now, 500'000, 1000, 100);
    auto first = accumulator.sample(now, {});
    EXPECT_EQ(first.download_bytes_per_second, 1000u);
    accumulator.add_network_bytes(now + AK::Duration::from_milliseconds(500), 500'000, 1000, 100);
    auto second = accumulator.sample(now + AK::Duration::from_milliseconds(500), {});
    EXPECT_EQ(second.download_bytes_per_second, 2000u);
    EXPECT_EQ(second.upload_bytes_per_second, 200u);
    auto idle = accumulator.sample(now + AK::Duration::from_seconds(2), {});
    EXPECT_EQ(idle.download_bytes_per_second, 0u);
    accumulator.add_network_bytes(now + AK::Duration::from_seconds(7), 5'000'000, 10'000, 1000);
    auto delayed = accumulator.sample(now + AK::Duration::from_seconds(7), {});
    EXPECT_EQ(delayed.download_bytes_per_second, 2000u);
    EXPECT_EQ(delayed.upload_bytes_per_second, 200u);
}

TEST_CASE(fps_counts_presentations_and_becomes_unavailable_when_idle)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    EXPECT(!accumulator.sample(now, {}).frames_per_second.has_value());
    for (int i = 1; i <= 60; ++i)
        accumulator.did_present(now + AK::Duration::from_microseconds(i * 1'000'000 / 60));
    auto active = accumulator.sample(now + AK::Duration::from_seconds(1), {});
    EXPECT_EQ(*active.frames_per_second, 60.0);
    EXPECT(!accumulator.sample(now + AK::Duration::from_seconds(2), {}).frames_per_second.has_value());
}

TEST_CASE(cpu_history_expires_after_ten_seconds)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    HashMap<u64, ProcessResourceUsage> processes;
    for (u64 i = 0; i <= 30; ++i) {
        processes.set(1, { i * 500'000, 100 });
        auto stats = accumulator.sample(now + AK::Duration::from_milliseconds(i * 500), processes);
        EXPECT(stats.cpu_history.size() <= 20);
    }
    auto expired = accumulator.sample(now + AK::Duration::from_seconds(30), {});
    EXPECT(expired.cpu_history.is_empty());
}

TEST_CASE(peak_memory_is_the_highest_sample)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    HashMap<u64, ProcessResourceUsage> processes;
    processes.set(1, { 0, 300 });
    EXPECT_EQ(*accumulator.sample(now, processes, 1).peak_memory_bytes, 300u);
    processes.set(1, { 0, 500 });
    EXPECT_EQ(*accumulator.sample(now + AK::Duration::from_seconds(1), processes, 1).peak_memory_bytes, 500u);
    processes.set(1, { 0, 200 });
    auto lower = accumulator.sample(now + AK::Duration::from_seconds(2), processes, 1);
    EXPECT_EQ(*lower.memory_bytes, 200u);
    EXPECT_EQ(*lower.peak_memory_bytes, 500u);
    auto missing = accumulator.sample(now + AK::Duration::from_seconds(3), {}, 1);
    EXPECT(!missing.memory_bytes.has_value());
    EXPECT_EQ(*missing.peak_memory_bytes, 500u);
}

TEST_CASE(peak_memory_restarts_once_the_replaced_top_level_process_is_gone)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    HashMap<u64, ProcessResourceUsage> processes;
    processes.set(1, { 0, 500 });
    accumulator.sample(now, processes, 1);
    processes.set(1, { 0, 400 });
    processes.set(2, { 0, 100 });
    auto overlapping = accumulator.sample(now + AK::Duration::from_seconds(1), processes, 2);
    EXPECT_EQ(*overlapping.peak_memory_bytes, 500u);
    processes.remove(1);
    auto replaced = accumulator.sample(now + AK::Duration::from_seconds(2), processes, 2);
    EXPECT_EQ(*replaced.peak_memory_bytes, 100u);
    processes.set(3, { 0, 50 });
    auto subframe = accumulator.sample(now + AK::Duration::from_seconds(3), processes, 2);
    processes.remove(3);
    EXPECT_EQ(*accumulator.sample(now + AK::Duration::from_seconds(4), processes, 2).peak_memory_bytes, 150u);
    EXPECT_EQ(*subframe.peak_memory_bytes, 150u);
}

TEST_CASE(peak_memory_restarts_once_every_replaced_top_level_process_is_gone)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    HashMap<u64, ProcessResourceUsage> processes;
    processes.set(1, { 0, 500 });
    accumulator.sample(now, processes, 1);
    processes.set(1, { 0, 400 });
    processes.set(2, { 0, 100 });
    accumulator.sample(now + AK::Duration::from_seconds(1), processes, 2);
    processes.set(3, { 0, 50 });
    EXPECT_EQ(*accumulator.sample(now + AK::Duration::from_seconds(2), processes, 3).peak_memory_bytes, 550u);
    processes.remove(2);
    EXPECT_EQ(*accumulator.sample(now + AK::Duration::from_seconds(3), processes, 3).peak_memory_bytes, 550u);
    processes.remove(1);
    EXPECT_EQ(*accumulator.sample(now + AK::Duration::from_seconds(4), processes, 3).peak_memory_bytes, 50u);
}

TEST_CASE(memory_overflow_is_unavailable)
{
    TabPerformanceAccumulator accumulator;
    HashMap<u64, ProcessResourceUsage> processes;
    processes.set(1, { 0, NumericLimits<u64>::max() });
    processes.set(2, { 0, 1 });
    EXPECT(!accumulator.sample(MonotonicTime::now(), processes).memory_bytes.has_value());
}

TEST_CASE(automatic_byte_units)
{
    EXPECT_EQ(WebView::format_performance_bytes(12), "12 B"sv);
    EXPECT_EQ(WebView::format_performance_bytes(12'000), "12 KB"sv);
    EXPECT_EQ(WebView::format_performance_bytes(1'800'000), "1.8 MB"sv);
    EXPECT_EQ(WebView::format_performance_bytes(1'800'000'000), "1.8 GB"sv);
}

TEST_CASE(fps_window_starts_with_presentations_before_the_first_sample)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    accumulator.did_present(now);
    accumulator.did_present(now + AK::Duration::from_milliseconds(250));
    auto first = accumulator.sample(now + AK::Duration::from_milliseconds(500), {});
    EXPECT(first.frames_per_second.has_value());
    EXPECT_EQ(first.frames_per_second.value_or(0), 4.0);
    auto second = accumulator.sample(now + AK::Duration::from_milliseconds(750), {});
    EXPECT_EQ(second.frames_per_second.value_or(0), 2.0 / 0.75);
}

using WebView::PressureLevel;
using WebView::ProcessTelemetryReading;
using WebView::ProcessType;

static PressureLevel pressure(Optional<u64> memory_bytes, ReadonlySpan<u64> processes, u64 limit_bytes, Optional<double> cpu_percent = {}, Optional<double> frames_per_second = {}, bool is_animating = false)
{
    return WebView::pressure_level({
        .memory_bytes = memory_bytes,
        .contributing_process_memory_bytes = processes,
        .web_content_memory_limit_bytes = limit_bytes,
        .cpu_percent = cpu_percent,
        .frames_per_second = frames_per_second,
        .is_animating = is_animating,
    });
}

TEST_CASE(renderers_below_three_quarters_of_their_own_limit_are_not_high_pressure)
{
    // NB: The limit holds each process on its own, so two renderers of 60 MiB under 100 MiB are each at 60%.
    Array<u64, 2> processes { 60 * MiB, 60 * MiB };
    EXPECT_EQ(pressure(120 * MiB, processes.span(), 100 * MiB), PressureLevel::Normal);
    EXPECT_EQ(*WebView::most_constrained_process_memory_bytes(processes.span()), 60 * MiB);
    EXPECT_EQ(*WebView::percent_of_memory_limit(60 * MiB, 100 * MiB), 60.0);
}

TEST_CASE(an_overridden_limit_makes_the_same_renderers_high_pressure)
{
    // As with --web-content-memory-limit=64.
    Array<u64, 2> processes { 60 * MiB, 60 * MiB };
    EXPECT_EQ(pressure(120 * MiB, processes.span(), 64 * MiB), PressureLevel::High);

    Array<u64, 1> at_three_quarters { 75 * MiB };
    EXPECT_EQ(pressure({}, at_three_quarters.span(), 100 * MiB), PressureLevel::High);
    Array<u64, 1> below_three_quarters { 75 * MiB - 1 };
    EXPECT_EQ(pressure({}, below_three_quarters.span(), 100 * MiB), PressureLevel::Normal);
}

TEST_CASE(a_zero_limit_is_unlimited)
{
    EXPECT(!WebView::percent_of_memory_limit(600 * MiB, 0).has_value());
    Array<u64, 1> large { 600 * MiB };
    EXPECT_EQ(pressure(600 * MiB, large.span(), 0), PressureLevel::Warm);
    // NB: The thresholds are in decimal MB, as the readouts are.
    Array<u64, 1> huge { 768'000'000 };
    EXPECT_EQ(pressure(768'000'000, huge.span(), 0), PressureLevel::High);
    Array<u64, 1> below_huge { 768'000'000 - 1 };
    EXPECT_EQ(pressure(768'000'000 - 1, below_huge.span(), 0), PressureLevel::Warm);
}

TEST_CASE(a_shared_process_near_its_limit_is_high_pressure_for_every_tab_it_hosts)
{
    // NB: Each tab is charged the whole shared process, and the process is what the limit ends.
    Array<u64, 1> shared { 80 * MiB };
    for (int tab = 0; tab < 2; ++tab)
        EXPECT_EQ(pressure(80 * MiB, shared.span(), 100 * MiB), PressureLevel::High);
    Array<u64, 1> shared_below { 70 * MiB };
    for (int tab = 0; tab < 2; ++tab)
        EXPECT_EQ(pressure(70 * MiB, shared_below.span(), 100 * MiB), PressureLevel::Normal);
}

TEST_CASE(warm_pressure_thresholds)
{
    EXPECT_EQ(pressure({}, {}, 0), PressureLevel::Normal);
    // NB: A pill that reads "256.0 MB" is warm, as the spec's 256 MB is decimal, like every readout.
    EXPECT_EQ(pressure(256'000'000, {}, 0), PressureLevel::Warm);
    EXPECT_EQ(pressure(256'000'000 - 1, {}, 0), PressureLevel::Normal);
    EXPECT_EQ(pressure(260'000'000, {}, 0), PressureLevel::Warm);
    EXPECT_EQ(pressure({}, {}, 0, 50.0), PressureLevel::Warm);
    EXPECT_EQ(pressure({}, {}, 0, 100.0), PressureLevel::High);
    EXPECT_EQ(pressure({}, {}, 0, {}, 20.0, true), PressureLevel::Warm);
    EXPECT_EQ(pressure({}, {}, 0, {}, 20.0, false), PressureLevel::Normal);
}

TEST_CASE(browser_telemetry_counts_a_shared_process_once)
{
    Array<ProcessTelemetryReading, 4> readings {
        ProcessTelemetryReading { .pid = 10, .type = ProcessType::WebContent, .memory_bytes = 100'000'000, .cpu_percent = 5.0 },
        // The same process again, as a second tab that shares it reports it.
        ProcessTelemetryReading { .pid = 10, .type = ProcessType::WebContent, .memory_bytes = 100'000'000, .cpu_percent = 5.0 },
        ProcessTelemetryReading { .pid = 1, .type = ProcessType::Browser, .memory_bytes = 50'000'000, .cpu_percent = 1.0 },
        ProcessTelemetryReading { .pid = 20, .type = ProcessType::RequestServer, .memory_bytes = 10'000'000, .cpu_percent = 0.5 },
    };
    auto snapshot = WebView::summarize_browser_telemetry(readings.span());
    EXPECT_EQ(snapshot.total_memory_bytes, 160'000'000u);
    EXPECT_EQ(snapshot.total_process_count, 3u);
    EXPECT_EQ(snapshot.total_cpu_percent, 6.5);
    EXPECT(!snapshot.is_partial);
    EXPECT_EQ(snapshot.by_process_type.size(), 3u);
    EXPECT_EQ(snapshot.by_process_type[0].type, ProcessType::Browser);
    EXPECT_EQ(snapshot.by_process_type[1].type, ProcessType::WebContent);
    EXPECT_EQ(snapshot.by_process_type[1].count, 1u);
    EXPECT_EQ(snapshot.by_process_type[1].memory_bytes, 100'000'000u);

    Array<ProcessTelemetryReading, 2> two_tabs_one_process {
        ProcessTelemetryReading { .pid = 10, .type = ProcessType::WebContent, .memory_bytes = 100'000'000, .cpu_percent = 0.0 },
        ProcessTelemetryReading { .pid = 10, .type = ProcessType::WebContent, .memory_bytes = 100'000'000, .cpu_percent = 0.0 },
    };
    EXPECT_EQ(WebView::summarize_browser_telemetry(two_tabs_one_process.span()).total_memory_bytes, 100'000'000u);
}

TEST_CASE(browser_telemetry_marks_missing_readings_as_partial_and_adds_the_ui)
{
    Array<ProcessTelemetryReading, 2> readings {
        ProcessTelemetryReading { .pid = 2, .type = ProcessType::Hub, .memory_bytes = 40'000'000, .cpu_percent = 1.0 },
        ProcessTelemetryReading { .pid = 30, .type = ProcessType::WebContent, .memory_bytes = {}, .cpu_percent = {} },
    };
    auto snapshot = WebView::summarize_browser_telemetry(readings.span());
    EXPECT(snapshot.is_partial);
    EXPECT_EQ(snapshot.total_memory_bytes, 40'000'000u);
    EXPECT_EQ(snapshot.total_process_count, 2u);

    WebView::add_ui_process_reading(snapshot, { .pid = 3, .type = ProcessType::UI, .memory_bytes = 60'000'000, .cpu_percent = 2.0 });
    EXPECT_EQ(snapshot.total_memory_bytes, 100'000'000u);
    EXPECT_EQ(snapshot.total_process_count, 3u);
    EXPECT_EQ(snapshot.by_process_type[0].type, ProcessType::UI);
    EXPECT_EQ(snapshot.by_process_type[1].type, ProcessType::Hub);
}

TEST_CASE(discard_countdown_runs_only_for_an_unblocked_hidden_tab)
{
    auto now = MonotonicTime::now();
    auto hour = AK::Duration::from_seconds(3600);
    auto hidden_since = now - AK::Duration::from_seconds(600);
    EXPECT_EQ(*WebView::seconds_until_discard_eligible(hour, WebView::DiscardBlockers::None, hidden_since, false, now), 3000);
    EXPECT_EQ(*WebView::seconds_until_discard_eligible(hour, WebView::DiscardBlockers::None, now - AK::Duration::from_seconds(7200), false, now), 0);
    EXPECT(!WebView::seconds_until_discard_eligible({}, WebView::DiscardBlockers::None, hidden_since, false, now).has_value());
    EXPECT(!WebView::seconds_until_discard_eligible(hour, WebView::DiscardBlockers::PlayingAudio, hidden_since, false, now).has_value());
    EXPECT(!WebView::seconds_until_discard_eligible(hour, WebView::DiscardBlockers::None, {}, false, now).has_value());
    EXPECT(!WebView::seconds_until_discard_eligible(hour, WebView::DiscardBlockers::None, hidden_since, true, now).has_value());
}

TEST_CASE(late_nerd_stats_samples_are_rejected)
{
    Web::HTML::CrossProcessId navigable { .namespace_id = 1, .local_id = 1 };
    Web::HTML::CrossProcessId document_a { .namespace_id = 1, .local_id = 2 };
    Web::HTML::CrossProcessId document_b { .namespace_id = 1, .local_id = 3 };
    WebView::NerdStatsSource from_a { .navigable_id = navigable, .document_id = document_a, .generation = 7 };
    WebView::NerdStatsSource from_b { .navigable_id = navigable, .document_id = document_b, .generation = 7 };

    EXPECT(WebView::nerd_stats_sample_is_current(from_a, 7, document_a));
    // A batch from document A that arrives after B committed in the same view.
    EXPECT(!WebView::nerd_stats_sample_is_current(from_a, 7, document_b));
    EXPECT(WebView::nerd_stats_sample_is_current(from_b, 7, document_b));
    // A sample queued before Nerd Mode was turned off and on again, which started collection 8.
    EXPECT(!WebView::nerd_stats_sample_is_current(from_b, 8, document_b));
    // Nothing is accepted while no collection runs.
    WebView::NerdStatsSource uncollected { .navigable_id = navigable, .document_id = document_b, .generation = 0 };
    EXPECT(!WebView::nerd_stats_sample_is_current(uncollected, 0, document_b));
    // A receiver that cannot tell documents apart still checks the generation.
    EXPECT(WebView::nerd_stats_sample_is_current(from_a, 7, {}));
    EXPECT(!WebView::nerd_stats_sample_is_current(from_a, 8, {}));
}

TEST_CASE(nerd_mode_number_formatting)
{
    EXPECT_EQ(WebView::format_duration_ms(0), "0 ms"sv);
    EXPECT_EQ(WebView::format_duration_ms(412), "412 ms"sv);
    EXPECT_EQ(WebView::format_duration_ms(1'400), "1.4 s"sv);
    EXPECT_EQ(WebView::format_duration_ms(42'000), "42 s"sv);
    EXPECT_EQ(WebView::format_duration_ms(245'000), "4m 05s"sv);
    EXPECT_EQ(WebView::format_duration_ms((60 + 42) * 60'000), "1h 42m"sv);
    EXPECT_EQ(WebView::format_duration_ms(76ull * 3'600'000), "3d 4h"sv);

    EXPECT_EQ(WebView::format_grouped_count(0), "0"sv);
    EXPECT_EQ(WebView::format_grouped_count(999), "999"sv);
    EXPECT_EQ(WebView::format_grouped_count(1'842), "1,842"sv);
    EXPECT_EQ(WebView::format_grouped_count(125'829'120), "125,829,120"sv);

    EXPECT_EQ(WebView::format_compact_count(1'842), "1,842"sv);
    EXPECT_EQ(WebView::format_compact_count(99'999), "99,999"sv);
    EXPECT_EQ(WebView::format_compact_count(184'000), "184K"sv);
    EXPECT_EQ(WebView::format_compact_count(18'400'000), "18.4M"sv);
    EXPECT_EQ(WebView::format_compact_count(1'200'000'000), "1.2G"sv);
}

// What the tab monitor runs on (NerdMode.md §10): document byte totals, the deadlines of its two samplings, and the
// browser summary.

static auto const half_second = AK::Duration::from_milliseconds(500);

TEST_CASE(cumulative_bytes_count_for_the_current_document_and_restart_on_top_level_navigation)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    accumulator.add_network_bytes(now, 500'000, 1000, 100, 0);
    accumulator.add_network_bytes(now + half_second, 500'000, 2000, 200, 0);
    auto first = accumulator.sample(now + half_second, {});
    EXPECT_EQ(*first.observed_download_bytes, 3000u);
    EXPECT_EQ(*first.observed_upload_bytes, 300u);
    // NB: A total that began with sampling is never offered as covering the whole document.
    EXPECT(!first.total_download_bytes.has_value());
    EXPECT(!first.total_upload_bytes.has_value());

    accumulator.did_start_top_level_load(1);
    accumulator.add_network_bytes(now + AK::Duration::from_seconds(1), 500'000, 5000, 0, 1);
    accumulator.did_replace_top_level_document(2);
    accumulator.add_network_bytes(now + AK::Duration::from_milliseconds(1500), 500'000, 700, 70, 2);
    auto second = accumulator.sample(now + AK::Duration::from_milliseconds(1500), {});
    // The navigation's bytes and its document's own, without those of the document before.
    EXPECT_EQ(*second.observed_download_bytes, 5700u);
    EXPECT_EQ(*second.observed_upload_bytes, 70u);
}

TEST_CASE(a_late_batch_from_the_replaced_document_is_not_counted_for_its_successor)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    // Document A's requests started in epoch 3.
    accumulator.did_replace_top_level_document(3);
    accumulator.add_network_bytes(now, 500'000, 1000, 0, 3);
    accumulator.did_start_top_level_load(4);
    accumulator.did_replace_top_level_document(5);
    // One batch that arrives after B committed, carrying bytes of both.
    accumulator.add_network_bytes(now + half_second, 500'000, 4000, 40, 3);
    accumulator.add_network_bytes(now + half_second, 500'000, 600, 6, 5);
    auto stats = accumulator.sample(now + half_second, {});
    EXPECT_EQ(*stats.observed_download_bytes, 600u);
    EXPECT_EQ(*stats.observed_upload_bytes, 6u);
    // The rate still describes everything the tab transferred.
    EXPECT_EQ(stats.download_bytes_per_second, 5600u);
}

TEST_CASE(a_same_document_navigation_keeps_the_totals)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    accumulator.did_replace_top_level_document(1);
    accumulator.add_network_bytes(now, 500'000, 1000, 10, 1);
    // NB: A fragment or history.pushState() navigation commits without replacing the document, so the monitor hears
    //     of no new document, and a load it started ends without one.
    accumulator.did_start_top_level_load(2);
    accumulator.add_network_bytes(now + half_second, 500'000, 500, 5, 2);
    accumulator.did_end_top_level_load_without_commit();
    accumulator.add_network_bytes(now + AK::Duration::from_seconds(1), 500'000, 250, 0, 2);
    auto stats = accumulator.sample(now + AK::Duration::from_seconds(1), {});
    EXPECT_EQ(*stats.observed_download_bytes, 1750u);
    EXPECT_EQ(*stats.observed_upload_bytes, 15u);
}

TEST_CASE(enabling_mid_load_counts_only_what_was_observed)
{
    // The monitor starts a new accumulator when sampling begins, while the document may be loading already.
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    auto empty = accumulator.sample(now, {});
    EXPECT_EQ(*empty.observed_download_bytes, 0u);
    EXPECT(!empty.total_download_bytes.has_value());
    accumulator.add_network_bytes(now + half_second, 500'000, 1234, 0, 9);
    auto stats = accumulator.sample(now + half_second, {});
    EXPECT_EQ(*stats.observed_download_bytes, 1234u);
    EXPECT(!stats.total_download_bytes.has_value());
}

TEST_CASE(a_network_report_queued_before_reporting_was_turned_off_and_on_is_rejected)
{
    WebView::NetworkUsageReporting reporting;
    EXPECT(!reporting.accepts(0));
    EXPECT(reporting.set_enabled(true));
    auto first_generation = reporting.generation();
    EXPECT(reporting.accepts(first_generation));
    EXPECT(!reporting.set_enabled(true));
    EXPECT(reporting.set_enabled(false));
    EXPECT(!reporting.accepts(first_generation));
    EXPECT(reporting.set_enabled(true));
    EXPECT(!reporting.accepts(first_generation));
    EXPECT(reporting.accepts(reporting.generation()));
}

TEST_CASE(tab_statistics_report_the_most_constrained_process_and_missing_readings)
{
    TabPerformanceAccumulator accumulator;
    auto now = MonotonicTime::now();
    HashMap<u64, ProcessResourceUsage> processes;
    processes.set(1, { 0, 60 * MiB });
    processes.set(2, { 0, 60 * MiB });
    auto stats = accumulator.sample(now, processes, 1);
    EXPECT_EQ(*stats.memory_bytes, 120 * MiB);
    EXPECT_EQ(*stats.most_constrained_process_memory_bytes, 60 * MiB);
    EXPECT(!stats.is_partial);
    // NB: Two renderers of 60 MiB each are well within a 100 MiB limit for each process.
    Array<u64, 1> most_constrained { *stats.most_constrained_process_memory_bytes };
    EXPECT_NE(WebView::pressure_level({ .memory_bytes = stats.memory_bytes, .contributing_process_memory_bytes = most_constrained.span(), .web_content_memory_limit_bytes = 100 * MiB, .cpu_percent = {}, .frames_per_second = {}, .is_animating = false }),
        WebView::PressureLevel::High);

    auto partial = accumulator.sample(now + half_second, processes, 1, 1);
    EXPECT(partial.is_partial);
}

TEST_CASE(two_tabs_sharing_one_process_count_it_once_browser_wide)
{
    TabPerformanceAccumulator first_tab;
    TabPerformanceAccumulator second_tab;
    auto now = MonotonicTime::now();
    HashMap<u64, ProcessResourceUsage> shared;
    shared.set(5, { 0, 100'000'000 });
    EXPECT_EQ(*first_tab.sample(now, shared, 5).memory_bytes, 100'000'000u);
    EXPECT_EQ(*second_tab.sample(now, shared, 5).memory_bytes, 100'000'000u);

    WebView::BrowserTelemetryAccumulator browser;
    Array<WebView::ProcessUsageReading, 2> readings {
        WebView::ProcessUsageReading { .child_id = 0, .pid = 1, .type = ProcessType::Browser, .usage = ProcessResourceUsage { 0, 50'000'000 } },
        WebView::ProcessUsageReading { .child_id = 5, .pid = 50, .type = ProcessType::WebContent, .usage = ProcessResourceUsage { 0, 100'000'000 } },
    };
    EXPECT(!browser.sample(now, readings.span()).has_value());
    auto snapshot = browser.sample(now + AK::Duration::from_seconds(1), readings.span());
    EXPECT_EQ(snapshot->total_memory_bytes, 150'000'000u);
    EXPECT_EQ(snapshot->total_process_count, 2u);
}

TEST_CASE(browser_summary_tracks_cpu_by_process_lifetime)
{
    WebView::BrowserTelemetryAccumulator browser;
    auto now = MonotonicTime::now();
    Array<WebView::ProcessUsageReading, 2> first {
        WebView::ProcessUsageReading { .child_id = 0, .pid = 1, .type = ProcessType::Browser, .usage = ProcessResourceUsage { 1'000'000, 10 } },
        WebView::ProcessUsageReading { .child_id = 7, .pid = 70, .type = ProcessType::WebContent, .usage = ProcessResourceUsage { 2'000'000, 20 } },
    };
    EXPECT(!browser.sample(now, first.span()).has_value());

    Array<WebView::ProcessUsageReading, 2> second {
        WebView::ProcessUsageReading { .child_id = 0, .pid = 1, .type = ProcessType::Browser, .usage = ProcessResourceUsage { 1'100'000, 10 } },
        WebView::ProcessUsageReading { .child_id = 7, .pid = 70, .type = ProcessType::WebContent, .usage = ProcessResourceUsage { 2'500'000, 20 } },
    };
    auto snapshot = browser.sample(now + AK::Duration::from_seconds(1), second.span());
    EXPECT_EQ(snapshot->total_cpu_percent, 60.0);
    EXPECT(!snapshot->is_partial);

    // NB: A process that reuses the PID of one that exited is a new process, with no CPU baseline of its own.
    Array<WebView::ProcessUsageReading, 2> reused {
        WebView::ProcessUsageReading { .child_id = 0, .pid = 1, .type = ProcessType::Browser, .usage = ProcessResourceUsage { 1'200'000, 10 } },
        WebView::ProcessUsageReading { .child_id = 8, .pid = 70, .type = ProcessType::WebContent, .usage = ProcessResourceUsage { 9'000'000, 20 } },
    };
    auto after_reuse = browser.sample(now + AK::Duration::from_seconds(2), reused.span());
    EXPECT_EQ(after_reuse->total_cpu_percent, 10.0);
    EXPECT(after_reuse->is_partial);

    Array<WebView::ProcessUsageReading, 1> unread {
        WebView::ProcessUsageReading { .child_id = 0, .pid = 1, .type = ProcessType::Browser, .usage = {} },
    };
    auto missing = browser.sample(now + AK::Duration::from_seconds(3), unread.span());
    EXPECT(missing->is_partial);
    EXPECT_EQ(missing->total_process_count, 1u);

    // A summary that resumes starts from a fresh baseline.
    browser.reset();
    EXPECT(!browser.sample(now + AK::Duration::from_seconds(60), second.span()).has_value());
}

static void run_schedule_for_ten_seconds(u32 interval_milliseconds)
{
    auto const interval = AK::Duration::from_milliseconds(interval_milliseconds);
    auto const start = MonotonicTime::now();
    auto const end = start + AK::Duration::from_seconds(10);

    WebView::TelemetrySchedule schedule;
    schedule.set_tab_interval(start, interval);
    schedule.set_browser_summary(start, true);

    TabPerformanceAccumulator accumulator;
    WebView::BrowserTelemetryAccumulator browser;
    u64 cpu_time = 0;
    u32 tab_samples = 0;
    u32 summaries = 0;
    u32 shared_readings = 0;
    Optional<MonotonicTime> previous_summary;
    TabPerformanceStats last_stats;
    for (;;) {
        auto now = *schedule.next_deadline();
        if (now > end)
            break;
        auto due = schedule.take_due(now);
        EXPECT(due.any());
        // A process that uses a quarter of a core.
        cpu_time = (now - start).to_microseconds() / 4;
        HashMap<u64, ProcessResourceUsage> processes;
        processes.set(1, { cpu_time, 100 });
        if (due.tab_statistics) {
            ++tab_samples;
            last_stats = accumulator.sample(now, processes, 1);
        }
        if (due.browser_summary) {
            Array<WebView::ProcessUsageReading, 1> readings {
                WebView::ProcessUsageReading { .child_id = 1, .pid = 10, .type = ProcessType::WebContent, .usage = ProcessResourceUsage { cpu_time, 100 } },
            };
            if (auto snapshot = browser.sample(now, readings.span()); snapshot.has_value()) {
                ++summaries;
                EXPECT_EQ(snapshot->total_cpu_percent, 25.0);
                EXPECT_EQ((now - *previous_summary).to_milliseconds(), 1000);
            }
            previous_summary = now;
        }
        if (due.tab_statistics && due.browser_summary)
            ++shared_readings;
    }

    // The baseline at the start, then one summary a second.
    EXPECT_EQ(summaries, 10u);
    EXPECT_EQ(tab_samples, 10'000 / interval_milliseconds + 1);
    // Whenever the tab interval lines up with the second, both share one reading.
    EXPECT_EQ(shared_readings, interval_milliseconds <= 1000 ? 11u : 10u / (interval_milliseconds / 1000) + 1);
    // Ten seconds of CPU history: 40 samples at 250 ms, 20 at 500 ms and 2 at 5 s.
    EXPECT_EQ(last_stats.cpu_history.size(), static_cast<size_t>(10'000 / interval_milliseconds));
    EXPECT_EQ(*last_stats.cpu_percent, 25.0);
}

TEST_CASE(schedule_at_250_ms)
{
    run_schedule_for_ten_seconds(250);
}

TEST_CASE(schedule_at_500_ms)
{
    run_schedule_for_ten_seconds(500);
}

TEST_CASE(schedule_at_5000_ms)
{
    run_schedule_for_ten_seconds(5000);
}

TEST_CASE(legacy_monitor_keeps_its_cadence_whatever_nerd_mode_asks)
{
    using WebView::TelemetrySchedule;
    auto ms = [](i64 milliseconds) { return AK::Duration::from_milliseconds(milliseconds); };

    EXPECT(!TelemetrySchedule::tab_interval_for(false, {}).has_value());
    EXPECT_EQ(*TelemetrySchedule::tab_interval_for(true, {}), ms(500));
    EXPECT_EQ(*TelemetrySchedule::tab_interval_for(false, ms(5000)), ms(5000));
    EXPECT_EQ(*TelemetrySchedule::tab_interval_for(false, ms(250)), ms(250));
    // Both on: a slow Nerd Mode interval does not slow the legacy monitor, and a fast one is kept.
    EXPECT_EQ(*TelemetrySchedule::tab_interval_for(true, ms(5000)), ms(500));
    EXPECT_EQ(*TelemetrySchedule::tab_interval_for(true, ms(1000)), ms(500));
    EXPECT_EQ(*TelemetrySchedule::tab_interval_for(true, ms(250)), ms(250));
}

TEST_CASE(schedule_aligns_a_summary_that_starts_while_the_tabs_are_sampled)
{
    WebView::TelemetrySchedule schedule;
    auto start = MonotonicTime::now();
    schedule.set_tab_interval(start, half_second);
    EXPECT(schedule.take_due(start).tab_statistics);

    // The summary starts 130 ms after a tab sampling, and takes its baseline at once.
    auto summary_start = start + AK::Duration::from_milliseconds(130);
    schedule.set_browser_summary(summary_start, true);
    auto baseline = schedule.take_due(summary_start);
    EXPECT(baseline.browser_summary);
    EXPECT(!baseline.tab_statistics);

    // From then on, every summary falls on a tab sampling.
    u32 summaries = 0;
    for (int i = 0; i < 40; ++i) {
        auto now = *schedule.next_deadline();
        auto due = schedule.take_due(now);
        if (due.browser_summary) {
            EXPECT(due.tab_statistics);
            ++summaries;
        }
    }
    EXPECT(summaries >= 10u);
}

TEST_CASE(schedule_skips_missed_deadlines_and_starts_fresh_after_resuming)
{
    WebView::TelemetrySchedule schedule;
    auto start = MonotonicTime::now();
    schedule.set_tab_interval(start, half_second);
    EXPECT(schedule.take_due(start).tab_statistics);
    EXPECT_EQ(*schedule.next_deadline(), start + half_second);

    // As after the machine slept: one sampling, then the next deadline on the original phase.
    auto late = start + AK::Duration::from_milliseconds(3200);
    EXPECT(schedule.take_due(late).tab_statistics);
    EXPECT_EQ(*schedule.next_deadline(), start + AK::Duration::from_milliseconds(3500));
    EXPECT(!schedule.take_due(late).any());

    // Suspended while nothing shows the statistics, and due at once when they resume.
    schedule.set_tab_interval(late, {});
    EXPECT(schedule.is_idle());
    EXPECT(!schedule.next_deadline().has_value());
    auto resumed = late + AK::Duration::from_seconds(30);
    schedule.set_tab_interval(resumed, half_second);
    EXPECT_EQ(*schedule.next_deadline(), resumed);

    // A new interval counts from the last sampling.
    EXPECT(schedule.take_due(resumed).tab_statistics);
    schedule.set_tab_interval(resumed + AK::Duration::from_milliseconds(100), AK::Duration::from_milliseconds(250));
    EXPECT_EQ(*schedule.next_deadline(), resumed + AK::Duration::from_milliseconds(250));
}

TEST_CASE(navigation_stats_well_formedness)
{
    WebView::TabNavigationStats stats;
    stats.http_status_code = 200;
    stats.http_protocol = "h2"_string;
    stats.tls_version = "TLSv1.3"_string;
    stats.tls_cipher_suite = "TLS_AES_256_GCM_SHA384"_string;
    stats.total_requests = 3;
    stats.failed_requests = 1;
    stats.cached_requests = 2;
    stats.dom_content_loaded_ms = 120;
    stats.load_event_ms = 300;
    EXPECT(WebView::navigation_stats_are_well_formed(stats));

    // A page that is not HTTP has no status, and an unknown protocol is empty.
    auto non_http = stats;
    non_http.http_status_code = {};
    non_http.http_protocol = {};
    EXPECT(WebView::navigation_stats_are_well_formed(non_http));

    auto bad = stats;
    bad.http_status_code = 99;
    EXPECT(!WebView::navigation_stats_are_well_formed(bad));
    bad = stats;
    bad.http_status_code = 600;
    EXPECT(!WebView::navigation_stats_are_well_formed(bad));
    bad = stats;
    bad.http_protocol = "spdy/3"_string;
    EXPECT(!WebView::navigation_stats_are_well_formed(bad));
    bad = stats;
    bad.tls_version = String {};
    EXPECT(!WebView::navigation_stats_are_well_formed(bad));
    bad = stats;
    bad.tls_cipher_suite = MUST(String::repeated('A', 129));
    EXPECT(!WebView::navigation_stats_are_well_formed(bad));
    bad = stats;
    bad.failed_requests = 4;
    EXPECT(!WebView::navigation_stats_are_well_formed(bad));
    bad = stats;
    bad.cached_requests = 4;
    EXPECT(!WebView::navigation_stats_are_well_formed(bad));
    bad = stats;
    bad.dom_content_loaded_ms = 301;
    EXPECT(!WebView::navigation_stats_are_well_formed(bad));
}
