/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Checked.h>
#include <AK/HashTable.h>
#include <AK/QuickSort.h>
#include <AK/StringBuilder.h>
#include <LibWebView/TabNerdStats.h>

namespace WebView {

static u64 saturating_add(u64 a, u64 b)
{
    Checked<u64> sum = a;
    sum += b;
    return sum.has_overflow() ? NumericLimits<u64>::max() : sum.value();
}

static void add_reading_to_type(Vector<ProcessTypeTelemetry>& by_process_type, ProcessTelemetryReading const& reading)
{
    auto index = by_process_type.find_first_index_if([&](auto const& entry) { return entry.type == reading.type; });
    if (!index.has_value()) {
        by_process_type.append({ .type = reading.type, .count = 0, .memory_bytes = 0, .cpu_percent = 0 });
        index = by_process_type.size() - 1;
    }
    auto& entry = by_process_type[*index];
    ++entry.count;
    if (reading.memory_bytes.has_value())
        entry.memory_bytes = saturating_add(entry.memory_bytes, *reading.memory_bytes);
    if (reading.cpu_percent.has_value())
        entry.cpu_percent += *reading.cpu_percent;
}

static void add_reading(BrowserTelemetrySnapshot& snapshot, ProcessTelemetryReading const& reading)
{
    ++snapshot.total_process_count;
    if (reading.memory_bytes.has_value())
        snapshot.total_memory_bytes = saturating_add(snapshot.total_memory_bytes, *reading.memory_bytes);
    if (reading.cpu_percent.has_value())
        snapshot.total_cpu_percent += *reading.cpu_percent;
    if (!reading.memory_bytes.has_value() || !reading.cpu_percent.has_value())
        snapshot.is_partial = true;
    add_reading_to_type(snapshot.by_process_type, reading);
}

static void sort_by_process_type(Vector<ProcessTypeTelemetry>& by_process_type)
{
    quick_sort(by_process_type, [](auto const& a, auto const& b) { return to_underlying(a.type) < to_underlying(b.type); });
}

BrowserNerdStats& BrowserNerdStats::the()
{
    static auto* stats = new BrowserNerdStats;
    return *stats;
}

void BrowserNerdStats::set_demand(NerdStatsDemand demand)
{
    if (m_demand == demand)
        return;
    m_demand = demand;
    if (on_demand_change)
        on_demand_change();
}

void BrowserNerdStats::publish_browser_telemetry(BrowserTelemetrySnapshot const& snapshot)
{
    // NB: A summary taken just before the UI stopped asking is not sent after it.
    if (!wants(NerdStatsDemand::BrowserSummary) || !on_browser_telemetry)
        return;
    on_browser_telemetry(snapshot);
}

BrowserTelemetrySnapshot summarize_browser_telemetry(ReadonlySpan<ProcessTelemetryReading> readings)
{
    BrowserTelemetrySnapshot snapshot;
    HashTable<pid_t> counted_pids;
    for (auto const& reading : readings) {
        if (counted_pids.set(reading.pid) != HashSetResult::InsertedNewEntry)
            continue;
        add_reading(snapshot, reading);
    }
    sort_by_process_type(snapshot.by_process_type);
    return snapshot;
}

void add_ui_process_reading(BrowserTelemetrySnapshot& snapshot, ProcessTelemetryReading const& reading)
{
    add_reading(snapshot, reading);
    sort_by_process_type(snapshot.by_process_type);
}

Optional<u64> most_constrained_process_memory_bytes(ReadonlySpan<u64> process_memory_bytes)
{
    Optional<u64> most_constrained;
    for (auto bytes : process_memory_bytes)
        most_constrained = max(most_constrained.value_or(0), bytes);
    return most_constrained;
}

Optional<double> percent_of_memory_limit(u64 bytes, u64 limit_bytes)
{
    if (limit_bytes == 0)
        return {};
    return 100.0 * static_cast<double>(bytes) / static_cast<double>(limit_bytes);
}

PressureLevel pressure_level(PressureInputs const& inputs)
{
    if (auto most_constrained = most_constrained_process_memory_bytes(inputs.contributing_process_memory_bytes); most_constrained.has_value()) {
        if (inputs.web_content_memory_limit_bytes == 0) {
            if (*most_constrained >= nerd_mode_high_memory_bytes_without_limit)
                return PressureLevel::High;
        } else {
            // NB: Three quarters of the limit, as ProcessManager warns at, compared without rounding the limit down.
            Checked<u64> scaled_bytes = *most_constrained;
            scaled_bytes *= 4;
            Checked<u64> scaled_limit = inputs.web_content_memory_limit_bytes;
            scaled_limit *= 3;
            if (scaled_bytes.has_overflow() || scaled_limit.has_overflow()) {
                if (*most_constrained / 3 >= inputs.web_content_memory_limit_bytes / 4)
                    return PressureLevel::High;
            } else if (scaled_bytes.value() >= scaled_limit.value()) {
                return PressureLevel::High;
            }
        }
    }
    if (inputs.cpu_percent.has_value() && *inputs.cpu_percent >= nerd_mode_high_cpu_percent)
        return PressureLevel::High;

    if (inputs.memory_bytes.has_value() && *inputs.memory_bytes >= nerd_mode_warm_memory_bytes)
        return PressureLevel::Warm;
    if (inputs.cpu_percent.has_value() && *inputs.cpu_percent >= nerd_mode_warm_cpu_percent)
        return PressureLevel::Warm;
    if (inputs.is_animating && inputs.frames_per_second.has_value() && *inputs.frames_per_second < nerd_mode_warm_animation_frames_per_second)
        return PressureLevel::Warm;
    return PressureLevel::Normal;
}

Optional<i64> seconds_until_discard_eligible(Optional<AK::Duration> minimum_time_hidden, DiscardBlockers blockers_after_inactivity, Optional<MonotonicTime> hidden_since, bool discard_requested, MonotonicTime now)
{
    // NB: A tab that the UI was asked to discard already isn't counted down again until the user has seen it.
    if (!minimum_time_hidden.has_value() || blockers_after_inactivity != DiscardBlockers::None || !hidden_since.has_value() || discard_requested)
        return {};
    auto remaining = *minimum_time_hidden - (now - *hidden_since);
    return max<i64>(0, remaining.to_seconds());
}

String format_duration_ms(u64 milliseconds)
{
    if (milliseconds < 1'000)
        return MUST(String::formatted("{} ms", milliseconds));
    if (milliseconds < 10'000)
        return MUST(String::formatted("{:.1f} s", static_cast<double>(milliseconds) / 1'000.0));
    auto seconds = milliseconds / 1'000;
    if (seconds < 60)
        return MUST(String::formatted("{} s", seconds));
    auto minutes = seconds / 60;
    if (minutes < 60)
        return MUST(String::formatted("{}m {:02}s", minutes, seconds % 60));
    auto hours = minutes / 60;
    if (hours < 24)
        return MUST(String::formatted("{}h {:02}m", hours, minutes % 60));
    return MUST(String::formatted("{}d {}h", hours / 24, hours % 24));
}

String format_grouped_count(u64 value)
{
    auto digits = String::number(value);
    auto bytes = digits.bytes_as_string_view();
    StringBuilder builder;
    for (size_t i = 0; i < bytes.length(); ++i) {
        if (i > 0 && (bytes.length() - i) % 3 == 0)
            builder.append(',');
        builder.append(bytes[i]);
    }
    return MUST(builder.to_string());
}

String format_compact_count(u64 value)
{
    if (value < 100'000)
        return format_grouped_count(value);
    if (value < 1'000'000)
        return MUST(String::formatted("{}K", value / 1'000));
    if (value < 1'000'000'000)
        return MUST(String::formatted("{:.1f}M", static_cast<double>(value) / 1'000'000.0));
    return MUST(String::formatted("{:.1f}G", static_cast<double>(value) / 1'000'000'000.0));
}

}
