/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Vector.h>
#include <LibWebView/TelemetrySampling.h>

namespace WebView {

// NB: Timers fire on whole milliseconds, so a deadline this close counts as reached.
static constexpr auto deadline_tolerance = AK::Duration::from_milliseconds(1);

// The first instant at or after the earliest that is a whole number of periods away from the reference.
static MonotonicTime aligned_deadline(MonotonicTime earliest, MonotonicTime reference, AK::Duration period)
{
    auto period_microseconds = period.to_microseconds();
    if (period_microseconds <= 0)
        return earliest;
    auto difference = (reference - earliest).to_microseconds();
    auto offset = ((difference % period_microseconds) + period_microseconds) % period_microseconds;
    return earliest + AK::Duration::from_microseconds(offset);
}

void TelemetrySchedule::set_tab_interval(MonotonicTime now, Optional<AK::Duration> interval)
{
    if (!interval.has_value() || *interval <= AK::Duration::zero()) {
        m_tab.clear();
        return;
    }
    if (m_tab.has_value()) {
        if (m_tab->interval == *interval)
            return;
        m_tab->interval = *interval;
        m_tab->deadline = m_tab->last_taken.has_value() ? max(now, *m_tab->last_taken + *interval) : now;
        m_tab->aligns_with_other = true;
        return;
    }
    m_tab = Stream { .interval = *interval, .deadline = now, .last_taken = {}, .aligns_with_other = true };
}

void TelemetrySchedule::set_browser_summary(MonotonicTime now, bool enabled)
{
    if (!enabled) {
        m_summary.clear();
        return;
    }
    if (m_summary.has_value())
        return;
    m_summary = Stream { .interval = browser_summary_interval, .deadline = now, .last_taken = {}, .aligns_with_other = true };
}

Optional<AK::Duration> TelemetrySchedule::tab_interval_for(bool legacy, Optional<AK::Duration> nerd_mode)
{
    if (!nerd_mode.has_value())
        return legacy ? legacy_tab_interval : Optional<AK::Duration> {};
    if (!legacy)
        return nerd_mode;
    return min(*nerd_mode, legacy_tab_interval);
}

Optional<AK::Duration> TelemetrySchedule::tab_interval() const
{
    if (!m_tab.has_value())
        return {};
    return m_tab->interval;
}

Optional<MonotonicTime> TelemetrySchedule::next_deadline() const
{
    if (m_tab.has_value() && m_summary.has_value())
        return min(m_tab->deadline, m_summary->deadline);
    if (m_tab.has_value())
        return m_tab->deadline;
    if (m_summary.has_value())
        return m_summary->deadline;
    return {};
}

void TelemetrySchedule::advance(Stream& stream, MonotonicTime now, Optional<Stream> const& other)
{
    stream.last_taken = now;
    auto next = stream.deadline + stream.interval;
    if (stream.aligns_with_other && other.has_value()) {
        next = aligned_deadline(next, other->deadline, min(stream.interval, other->interval));
        stream.aligns_with_other = false;
    }
    // NB: A sampling that fell behind keeps its phase but skips the deadlines it missed, rather than running them all
    //     at once.
    if (next + deadline_tolerance <= now) {
        auto behind = (now - next).to_microseconds();
        auto interval = stream.interval.to_microseconds();
        next = next + AK::Duration::from_microseconds((behind / interval + 1) * interval);
    }
    stream.deadline = next;
}

TelemetrySchedule::Due TelemetrySchedule::take_due(MonotonicTime now)
{
    Due due;
    due.tab_statistics = m_tab.has_value() && m_tab->deadline <= now + deadline_tolerance;
    due.browser_summary = m_summary.has_value() && m_summary->deadline <= now + deadline_tolerance;
    if (due.tab_statistics)
        advance(*m_tab, now, m_summary);
    if (due.browser_summary)
        advance(*m_summary, now, m_tab);
    return due;
}

Optional<BrowserTelemetrySnapshot> BrowserTelemetryAccumulator::sample(MonotonicTime now, ReadonlySpan<ProcessUsageReading> readings)
{
    auto previous_sample = m_previous_sample;
    auto elapsed_microseconds = previous_sample.has_value() ? (now - *previous_sample).to_microseconds() : 0;

    HashMap<u64, u64> cpu_time_by_child;
    Vector<ProcessTelemetryReading> telemetry;
    telemetry.ensure_capacity(readings.size());
    for (auto const& reading : readings) {
        ProcessTelemetryReading entry { .pid = reading.pid, .type = reading.type, .memory_bytes = {}, .cpu_percent = {} };
        if (reading.usage.has_value()) {
            entry.memory_bytes = reading.usage->attributed_memory_bytes;
            cpu_time_by_child.set(reading.child_id, reading.usage->cpu_time_microseconds);
            if (auto previous = m_cpu_time_microseconds_by_child.get(reading.child_id); previous.has_value() && elapsed_microseconds > 0
                && reading.usage->cpu_time_microseconds >= *previous)
                entry.cpu_percent = 100.0 * static_cast<double>(reading.usage->cpu_time_microseconds - *previous) / static_cast<double>(elapsed_microseconds);
        }
        telemetry.append(entry);
    }
    // NB: Only processes that are still alive keep a baseline, so the table does not grow with every helper that came
    //     and went.
    m_cpu_time_microseconds_by_child = move(cpu_time_by_child);
    m_previous_sample = now;

    if (!previous_sample.has_value())
        return {};
    return summarize_browser_telemetry(telemetry);
}

void BrowserTelemetryAccumulator::reset()
{
    m_cpu_time_microseconds_by_child.clear();
    m_previous_sample.clear();
}

bool NetworkUsageReporting::set_enabled(bool enabled)
{
    if (m_enabled == enabled)
        return false;
    m_enabled = enabled;
    if (enabled)
        ++m_generation;
    return true;
}

}
