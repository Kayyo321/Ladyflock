/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashMap.h>
#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/Time.h>
#include <AK/Vector.h>
#include <LibCore/Platform/ProcessResourceUsage.h>
#include <LibWebView/DiscardBlockers.h>
#include <LibWebView/Export.h>

namespace WebView {

WEBVIEW_API String format_performance_bytes(u64);

struct TabPerformanceStats {
    Optional<double> cpu_percent;
    Optional<u64> memory_bytes;
    Optional<u64> peak_memory_bytes;
    u64 download_bytes_per_second { 0 };
    u64 upload_bytes_per_second { 0 };
    Optional<double> frames_per_second;
    Vector<double> cpu_history;
    // CPU and memory include whole processes that this many other tabs also use.
    u32 other_tabs_sharing_processes { 0 };

    // Nerd Mode (NerdMode.md §4.1):
    // The stable ID of the process hosting the top-level document, which is cleared when that process exits. A link to
    // the process goes by this rather than by the PID, which the system can reuse.
    Optional<u64> top_level_child_id;
    // The top-level process and every process hosting an out-of-process frame of the tab.
    u32 process_count { 0 };
    // The tab's frames that other processes host.
    u32 subframe_count { 0 };
    // What the tab's documents transferred, only when the count covers them from the start. Bytes counted since a
    // sampling that began midway are not reported here.
    Optional<u64> total_download_bytes;
    Optional<u64> total_upload_bytes;
    // How long until the tab is eligible to be discarded for inactivity, and what keeps it loaded, when the inactivity
    // policy is on. See seconds_until_discard_eligible() in TabNerdStats.h.
    Optional<i64> seconds_until_discarded;
    Optional<DiscardBlockers> discard_blockers;
    // What the tab's current top-level document was seen to transfer, when the totals above cannot claim to cover it
    // from its start. These count the bytes of requests that started once its load began (or once sampling began, if
    // that was later), and leave out those of requests its predecessor started. The navigation request itself can
    // still be counted for the predecessor, as it reaches RequestServer apart from the browser's notice of the load.
    Optional<u64> observed_download_bytes;
    Optional<u64> observed_upload_bytes;
    // The memory of the one WebContent process charged to the tab that uses the most, which is what the per-process
    // memory limit is compared with. A tab is near the limit only when one of its processes is.
    Optional<u64> most_constrained_process_memory_bytes;
    // A process that hosts the tab's documents had no reading, so the memory and CPU figures leave it out.
    bool is_partial { false };
};

// Pure accounting state: callers supply monotonic timestamps and cumulative process counters. Processes are named by
// their child ID, which stays with one process for its lifetime, so a PID the system reuses never continues another
// process's counters.
class WEBVIEW_API TabPerformanceAccumulator {
public:
    // Bytes the tab's pages transferred in a RequestServer report covering the interval, under the attribution epoch
    // that their requests started in. Every report counts toward the rates, but only bytes of requests that the
    // current top-level document's load started count toward its totals.
    void add_network_bytes(MonotonicTime, u64 interval_microseconds, u64 download, u64 upload, u64 attribution_epoch = 0);
    void did_present(MonotonicTime);

    // A top-level load started, and the requests that start from now on report under this epoch. A load that was
    // still pending ended without replacing the document.
    void did_start_top_level_load(u64 attribution_epoch);
    // The top-level traversable's active document was replaced. The bytes of requests that started since its load
    // began become the new document's. When no load was seen to begin, as for a traversal, only requests from the
    // given epoch on are. A same-document navigation does not replace the document, and keeps the totals.
    void did_replace_top_level_document(u64 attribution_epoch);
    // A load ended without replacing the document, as when it was cancelled or became a download. What its requests
    // transferred stays with the current document.
    void did_end_top_level_load_without_commit();

    // The processes charged to the tab that had a reading, the one hosting its top-level document, and how many others
    // it is charged for that had none.
    TabPerformanceStats sample(MonotonicTime, HashMap<u64, Core::Platform::ProcessResourceUsage> const& processes, Optional<u64> top_level_process = {}, u32 processes_without_reading = 0);

private:
    struct DocumentTraffic {
        // Bytes of requests that started in this epoch or later belong to the document.
        u64 first_attribution_epoch { 0 };
        u64 download { 0 };
        u64 upload { 0 };
    };
    struct NetworkSample {
        MonotonicTime time;
        u64 interval_microseconds;
        u64 download;
        u64 upload;
    };
    struct CPUSample {
        MonotonicTime time;
        double percent;
    };
    HashMap<u64, Core::Platform::ProcessResourceUsage> m_previous_processes;
    Optional<MonotonicTime> m_previous_sample;
    Optional<MonotonicTime> m_started_at;
    Vector<NetworkSample> m_network;
    Vector<MonotonicTime> m_presentations;
    Vector<CPUSample> m_cpu_history;
    Optional<u64> m_peak_memory_bytes;
    Optional<u64> m_top_level_process;
    Vector<u64> m_replaced_top_level_processes;
    // NB: What was counted since sampling began, which is all the monitor can tell of a document that was already
    //     loading then.
    DocumentTraffic m_document_traffic;
    Optional<DocumentTraffic> m_pending_load_traffic;
};

}
