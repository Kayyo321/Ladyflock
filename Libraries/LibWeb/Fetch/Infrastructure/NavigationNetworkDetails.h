/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/NonnullRefPtr.h>
#include <AK/Optional.h>
#include <AK/RefCounted.h>
#include <LibGC/Forward.h>
#include <LibRequests/CacheState.h>
#include <LibRequests/RequestTimingInfo.h>
#include <LibRequests/ResponseConnectionInfo.h>

namespace Web::Fetch::Infrastructure {

// What the process that creates a navigation's Document learns of the RequestServer request whose body it adopted:
// the final response's status and cache state from the navigation params, the connection RequestServer reports before
// the headers it sends the adopter, and the request's end. The Document it creates holds this, so it describes that
// Document's response only. Nerd Mode reads it; nothing else does, so only a top-level traversable's Document gets one.
// It gets one whatever Nerd Mode asks for, so that a document that loaded while Nerd Mode was off still shows its
// response once it is turned on (NerdMode.md §1, rule 1).
class NavigationNetworkDetails final : public RefCounted<NavigationNetworkDetails> {
    AK_MAKE_NONCOPYABLE(NavigationNetworkDetails);
    AK_MAKE_NONMOVABLE(NavigationNetworkDetails);

public:
    AK_ALLOC_WITH_KMALLOC;
    // NB: on_change only ever captures weak references.
    GC_HOLDS_NO_CELL_EDGES;

    // hop_count is the number of requests the navigation made for its response: one, and one more per redirect.
    static NonnullRefPtr<NavigationNetworkDetails> create(u16 status, Requests::CacheState cache_state, u32 hop_count)
    {
        return adopt_ref(*new NavigationNetworkDetails(status, cache_state, hop_count));
    }

    u16 status() const { return m_status; }
    Requests::CacheState cache_state() const { return m_cache_state; }
    u32 hop_count() const { return m_hop_count; }

    Optional<Requests::ResponseConnectionInfo> const& connection_info() const { return m_connection_info; }
    // Present once the request has finished, unless it failed.
    Optional<Requests::RequestTimingInfo> const& timing_info() const { return m_timing_info; }
    // The body bytes RequestServer delivered, after any content coding was removed. Present once the request finished.
    Optional<u64> const& delivered_body_size() const { return m_delivered_body_size; }
    bool has_finished() const { return m_has_finished; }
    bool failed() const { return m_failed; }

    void did_receive_connection_info(Requests::ResponseConnectionInfo info)
    {
        if (m_connection_info == info)
            return;
        m_connection_info = move(info);
        notify();
    }

    void did_finish(u64 delivered_body_size, Optional<Requests::RequestTimingInfo> timing_info, bool failed)
    {
        if (m_has_finished)
            return;
        m_has_finished = true;
        m_failed = failed;
        m_delivered_body_size = delivered_body_size;
        m_timing_info = move(timing_info);
        notify();
    }

    // Called when the connection or the end of the request becomes known.
    Function<void()> on_change;

private:
    NavigationNetworkDetails(u16 status, Requests::CacheState cache_state, u32 hop_count)
        : m_status(status)
        , m_cache_state(cache_state)
        , m_hop_count(hop_count)
    {
    }

    void notify()
    {
        if (on_change)
            on_change();
    }

    u16 m_status { 0 };
    Requests::CacheState m_cache_state { Requests::CacheState::NotCached };
    u32 m_hop_count { 1 };
    Optional<Requests::ResponseConnectionInfo> m_connection_info;
    Optional<Requests::RequestTimingInfo> m_timing_info;
    Optional<u64> m_delivered_body_size;
    bool m_has_finished { false };
    bool m_failed { false };
};

}
