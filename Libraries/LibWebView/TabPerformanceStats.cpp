/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Checked.h>
#include <LibWebView/TabPerformanceStats.h>

namespace WebView {

String format_performance_bytes(u64 bytes)
{
    if (bytes >= 1'000'000'000)
        return MUST(String::formatted("{:.1f} GB", bytes / 1'000'000'000.0));
    if (bytes >= 1'000'000)
        return MUST(String::formatted("{:.1f} MB", bytes / 1'000'000.0));
    if (bytes >= 1'000)
        return MUST(String::formatted("{:.0f} KB", bytes / 1'000.0));
    return MUST(String::formatted("{} B", bytes));
}

static u64 saturating_add(u64 a, u64 b)
{
    Checked<u64> sum = a;
    sum += b;
    return sum.has_overflow() ? NumericLimits<u64>::max() : sum.value();
}

void TabPerformanceAccumulator::add_network_bytes(MonotonicTime now, u64 interval_microseconds, u64 download, u64 upload, u64 attribution_epoch)
{
    if (interval_microseconds > 0)
        m_network.append({ now, interval_microseconds, download, upload });

    // NB: A report can carry bytes of requests that a replaced document started, which the rate counts but the totals
    //     of its successor do not.
    DocumentTraffic* traffic = nullptr;
    if (m_pending_load_traffic.has_value() && attribution_epoch >= m_pending_load_traffic->first_attribution_epoch)
        traffic = &*m_pending_load_traffic;
    else if (attribution_epoch >= m_document_traffic.first_attribution_epoch)
        traffic = &m_document_traffic;
    if (!traffic)
        return;
    traffic->download = saturating_add(traffic->download, download);
    traffic->upload = saturating_add(traffic->upload, upload);
}

void TabPerformanceAccumulator::did_start_top_level_load(u64 attribution_epoch)
{
    did_end_top_level_load_without_commit();
    m_pending_load_traffic = DocumentTraffic { .first_attribution_epoch = attribution_epoch, .download = 0, .upload = 0 };
}

void TabPerformanceAccumulator::did_replace_top_level_document(u64 attribution_epoch)
{
    if (m_pending_load_traffic.has_value())
        m_document_traffic = m_pending_load_traffic.release_value();
    else
        m_document_traffic = { .first_attribution_epoch = attribution_epoch, .download = 0, .upload = 0 };
}

void TabPerformanceAccumulator::did_end_top_level_load_without_commit()
{
    if (!m_pending_load_traffic.has_value())
        return;
    auto pending = m_pending_load_traffic.release_value();
    m_document_traffic.download = saturating_add(m_document_traffic.download, pending.download);
    m_document_traffic.upload = saturating_add(m_document_traffic.upload, pending.upload);
}

void TabPerformanceAccumulator::did_present(MonotonicTime now)
{
    if (!m_started_at.has_value())
        m_started_at = now;
    m_presentations.append(now);
    m_presentations.remove_all_matching([&](auto time) { return now - time > AK::Duration::from_seconds(1); });
}

TabPerformanceStats TabPerformanceAccumulator::sample(MonotonicTime now, HashMap<u64, Core::Platform::ProcessResourceUsage> const& processes, Optional<u64> top_level_process, u32 processes_without_reading)
{
    TabPerformanceStats stats;
    stats.is_partial = processes_without_reading > 0;
    if (!m_started_at.has_value())
        m_started_at = now;
    auto elapsed = m_previous_sample.has_value() ? (now - *m_previous_sample).to_microseconds() : 0;
    Checked<u64> memory = 0;
    double cpu = 0;
    bool has_baseline = false;
    for (auto const& process : processes) {
        memory += process.value.attributed_memory_bytes;
        stats.most_constrained_process_memory_bytes = max(stats.most_constrained_process_memory_bytes.value_or(0), process.value.attributed_memory_bytes);
        if (auto previous = m_previous_processes.get(process.key); previous.has_value() && elapsed > 0
            && process.value.cpu_time_microseconds >= previous->cpu_time_microseconds) {
            cpu += 100.0 * static_cast<double>(process.value.cpu_time_microseconds - previous->cpu_time_microseconds) / elapsed;
            has_baseline = true;
        }
    }
    // NB: Peak memory belongs to the tab's top-level process. When that process is replaced, start a new peak once
    //     no replaced process counts toward the tab any more, so their memory does not carry over.
    if (top_level_process.has_value() && m_top_level_process.has_value() && *top_level_process != *m_top_level_process
        && !m_replaced_top_level_processes.contains_slow(*m_top_level_process))
        m_replaced_top_level_processes.append(*m_top_level_process);
    if (top_level_process.has_value()) {
        m_top_level_process = top_level_process;
        m_replaced_top_level_processes.remove_all_matching([&](u64 child_id) { return child_id == *top_level_process; });
    }
    if (!m_replaced_top_level_processes.is_empty()) {
        m_replaced_top_level_processes.remove_all_matching([&](u64 child_id) { return !processes.contains(child_id); });
        if (m_replaced_top_level_processes.is_empty())
            m_peak_memory_bytes.clear();
    }
    if (!processes.is_empty() && !memory.has_overflow()) {
        stats.memory_bytes = memory.value();
        m_peak_memory_bytes = max(m_peak_memory_bytes.value_or(0), memory.value());
    }
    stats.peak_memory_bytes = m_peak_memory_bytes;
    if (has_baseline) {
        stats.cpu_percent = cpu;
        m_cpu_history.append({ now, cpu });
    }
    m_cpu_history.remove_all_matching([&](auto const& sample) { return now - sample.time >= AK::Duration::from_seconds(10); });
    for (auto const& sample : m_cpu_history)
        stats.cpu_history.append(sample.percent);

    m_network.remove_all_matching([&](auto const& sample) { return now - sample.time >= AK::Duration::from_seconds(1); });
    Checked<u64> download = 0;
    Checked<u64> upload = 0;
    for (auto const& sample : m_network) {
        auto age = max<i64>(0, (now - sample.time).to_microseconds());
        auto overlap = min<u64>(sample.interval_microseconds, 1'000'000 - age);
        auto scale = [&](u64 bytes) -> u64 {
            Checked<u64> product = bytes;
            product *= overlap;
            if (!product.has_overflow())
                return product.value() / sample.interval_microseconds;
            // NB: Avoid overflow even for malformed counters, at the cost of fractional-byte precision.
            return (bytes / sample.interval_microseconds) * overlap;
        };
        download += scale(sample.download);
        upload += scale(sample.upload);
    }
    if (!download.has_overflow())
        stats.download_bytes_per_second = download.value();
    if (!upload.has_overflow())
        stats.upload_bytes_per_second = upload.value();
    // NB: The totals only describe the document as far as it was observed, so they are never offered as complete.
    stats.observed_download_bytes = m_document_traffic.download;
    stats.observed_upload_bytes = m_document_traffic.upload;

    m_presentations.remove_all_matching([&](auto time) { return now - time >= AK::Duration::from_seconds(1); });
    auto window_microseconds = min<i64>(1'000'000, (now - *m_started_at).to_microseconds());
    if (!m_presentations.is_empty() && window_microseconds > 0)
        stats.frames_per_second = static_cast<double>(m_presentations.size()) * 1'000'000 / window_microseconds;
    m_previous_sample = now;
    m_previous_processes = processes;
    return stats;
}

}
