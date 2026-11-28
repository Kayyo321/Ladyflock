/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/Noncopyable.h>
#include <AK/RefPtr.h>
#include <AK/Weakable.h>
#include <LibCore/Forward.h>
#include <LibGC/Weak.h>
#include <LibWeb/Forward.h>
#include <LibWebCommon/HTML/CrossProcessId.h>
#include <LibWebCommon/WebView/NerdStats.h>

namespace WebContent {

// Nerd Mode's navigation statistics of a page's top-level document (NerdMode.md §4.2). A page has one only while the
// browser asks it for them, so nothing is counted, kept or sent while Nerd Mode is off; turning them off and on again
// starts a new collector, which counts nothing from before.
//
// What is counted, for the active document of the page's top-level traversable:
// - The document's own response: one request per URL of its response's URL list, which is one more than the number of
//   redirects, with the final response's status and cache state. Its connection and timing come from the RequestServer
//   request whose body this process adopted (see Fetch::Infrastructure::NavigationNetworkDetails).
// - Every RequestServer request that the document itself started while it was the tab's active top-level document.
//   Each redirect hop is a request of its own. A navigation request for a top-level document belongs to the next
//   document and is not counted. The requests of frames are never counted, whichever process hosts them, so the
//   figures do not depend on where site isolation puts a frame: they are the top-level document's own.
// - A request is cached when RequestServer answered it from its disk cache (local or validated), and failed when it
//   ended with a network error or its response had a status of 400 or more. Each request counts at most once for
//   either.
// Not seen here, so not counted: responses that WebContent's own memory cache answered, data: and file: loads, and the
// requests of workers. Requests started before the collector began,
// or before the document became active, make it partial.
// NB: Requests are followed by their RequestServer request id, which is unique per RequestServer client only. Two
//     clients of one page that happen to use the same id can have one's response or end taken for the other's, which
//     can misstate the failed and cached requests and the bytes, but never the number of requests.
class NavigationStatsCollector final : public Weakable<NavigationStatsCollector> {
    AK_MAKE_NONCOPYABLE(NavigationStatsCollector);
    AK_MAKE_NONMOVABLE(NavigationStatsCollector);

public:
    AK_ALLOC_WITH_KMALLOC;

    using SampleCallback = Function<void(WebView::NerdStatsSource const&, WebView::TabNavigationStats const&)>;

    // Starts counting for the page's active top-level document, if this process hosts it. That document was already
    // loading or loaded, so what it requested so far is missing and its statistics are partial.
    NavigationStatsCollector(Web::Page&, u64 generation, SampleCallback);
    ~NavigationStatsCollector();

    // The browser started a new collection that still asks for navigation statistics. What was counted is still true.
    void set_generation(u64);

    void did_change_top_level_document(Web::DOM::Document&);
    void did_observe_network_activity(Web::Fetch::Engine::Event::NetworkActivity const&);
    void did_reach_dom_content_loaded(Web::HTML::CrossProcessId navigable_id, Web::HTML::CrossProcessId document_id);
    void did_finish_loading(Web::HTML::CrossProcessId navigable_id, Web::HTML::CrossProcessId document_id);

    // The statistics as they stand, for tests and for each sample.
    WebView::TabNavigationStats current_stats() const;

    bool is_bound_to(Web::HTML::CrossProcessId navigable_id, Web::HTML::CrossProcessId document_id) const;
    // Sends a sample now.
    void send_now();

    // NB: A page sends little at a time, and its subresources may stream in for long. At most this many requests are
    //     followed at once; any more are counted when they start, but not when they get a response or end.
    static constexpr size_t maximum_tracked_requests = 4096;

private:
    struct TrackedRequest {
        bool saw_response { false };
        bool counted_as_failed { false };
    };

    void bind(Web::DOM::Document&, bool is_partial);
    void unbind();
    void did_change_main_response();

    // Sends a sample once the browser knows the document is active: in a task queued after the current one, as a
    // document's title is reported.
    void send_after_current_task();
    // Sends a sample within a second, at most one a second, while requests keep arriving.
    void send_soon();

    SampleCallback m_on_sample;
    u64 m_generation { 0 };

    Optional<Web::HTML::CrossProcessId> m_navigable_id;
    Optional<Web::HTML::CrossProcessId> m_document_id;
    GC::Weak<Web::DOM::Document> m_document;
    RefPtr<Web::Fetch::Infrastructure::NavigationNetworkDetails> m_main_response;

    HashMap<u64, TrackedRequest> m_tracked_requests;
    u32 m_subresource_requests { 0 };
    u32 m_failed_subresource_requests { 0 };
    u32 m_cached_subresource_requests { 0 };
    u64 m_subresource_encoded_body_bytes { 0 };
    u64 m_subresource_decoded_body_bytes { 0 };
    bool m_saw_decoded_body_size { false };
    bool m_is_partial { false };

    RefPtr<Core::Timer> m_throttle_timer;
};

}
