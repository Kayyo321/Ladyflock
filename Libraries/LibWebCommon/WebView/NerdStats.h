/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/EnumBits.h>
#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/Types.h>
#include <LibGfx/Size.h>
#include <LibRequests/CacheState.h>
#include <LibRequests/RequestTimingInfo.h>
#include <LibWebCommon/Export.h>
#include <LibWebCommon/HTML/CrossProcessId.h>

// The Nerd Mode samples that cross from a WebContent process to the browser, and from the Hub to the UI. They live
// here rather than in LibWebView because the WebContent endpoints are generated from LibWebCommon types only.
// LibWebView/TabNerdStats.h includes this header and adds the browser-side types and helpers.

namespace WebView {

// What the UI's Nerd Mode surfaces want collected, which is all the Hub collects for them. Each kind has its own
// lifetime: the legacy debug monitor keeps its own demand for the tab statistics, and nothing here turns it off.
enum class NerdStatsDemand : u8 {
    None = 0,
    // The per-tab CPU, memory, network and frame rate statistics.
    TabStats = 1 << 0,
    // The 1 Hz browser-wide summary.
    BrowserSummary = 1 << 1,
    // The protocol, status, cache and timing of the top-level document.
    Navigation = 1 << 2,
    // DOM, style, layout and heap figures from the renderer of a visible page.
    Renderer = 1 << 3,
    // The compositor's frame summary for a visible page.
    Compositor = 1 << 4,
};

AK_ENUM_BITWISE_OPERATORS(NerdStatsDemand);

// Where a per-document sample comes from: the document it describes, and the collection it belongs to. The browser
// mints the generation when it starts a collection for a view and sends it down with the request, and every sample
// echoes it back. A receiver drops a sample whose generation or document is no longer current, so a sample queued
// before a disable and re-enable, or one from a document that was replaced, is never shown for its successor. The
// page or view a sample is about is the message's routing argument.
struct WEBCOMMON_API NerdStatsSource {
    Web::HTML::CrossProcessId navigable_id;
    Web::HTML::CrossProcessId document_id;
    u64 generation { 0 };

    bool operator==(NerdStatsSource const&) const = default;
};

// What the browser saw of a top-level document's navigation and its subresources.
struct WEBCOMMON_API TabNavigationStats {
    // Absent for a response other than HTTP(S), or one that was not observed.
    Optional<u32> http_status_code;
    // The ALPN identifier, e.g. "h3", "h2" or "http/1.1", or empty when unknown.
    String http_protocol;
    Optional<Requests::CacheState> cache_state;
    // The version and cipher of the connection the response came over, when the network backend reports them.
    Optional<String> tls_version;
    Optional<String> tls_cipher_suite;
    Optional<Requests::RequestTimingInfo> document_timing;
    // From the start of the navigation.
    Optional<u32> dom_content_loaded_ms;
    Optional<u32> load_event_ms;
    u32 total_requests { 0 };
    u32 failed_requests { 0 };
    u32 cached_requests { 0 };
    // Encoded response bodies, without protocol overhead.
    u64 encoded_body_bytes { 0 };
    // Only present with a measured source of decoded body sizes.
    Optional<u64> decoded_bytes;
    // The configured DNS mode: "System", "UDP" or "TLS". The browser sets it; what a renderer sends is replaced.
    String dns_mode;
    // The counts miss requests made before collection started, as when Nerd Mode is turned on while a page loads.
    bool is_partial { false };
};

// What a renderer measured of a visible page's document.
struct WEBCOMMON_API RendererNerdStats {
    // The heap of the renderer thread, which every page on that thread shares. A surface showing these under a tab
    // labels them as shared. The marked bytes describe the last collection.
    u64 gc_live_cell_bytes { 0 };
    u64 gc_external_bytes { 0 };
    u64 gc_allocated_since_last_gc { 0 };
    u64 gc_threshold_bytes { 0 };
    u64 gc_total_collections { 0 };
    u64 gc_last_pause_microseconds { 0 };
    u64 gc_allocation_bytes_per_second { 0 };

    // The connected nodes of the sampled document, shadow trees included.
    u32 dom_node_count { 0 };
    u32 dom_element_count { 0 };
    u32 stylesheet_count { 0 };
    u32 iframe_count { 0 };
    u32 active_animations_count { 0 };
    u32 last_style_recalc_microseconds { 0 };
    u32 last_layout_microseconds { 0 };
    u32 last_paint_record_microseconds { 0 };

    // "Standards", "Limited Quirks" or "Quirks".
    String quirks_mode;
    String character_encoding;
    String content_type;
    Gfx::IntSize viewport_css_size;

    // The counts are incomplete, as when counting a large document that was already loaded has not finished.
    bool is_partial { false };
};

// Whether a sample may replace what a receiver holds. It must carry the generation of the receiver's current
// collection, and a collection that was never started (generation 0) accepts nothing. A receiver that knows the
// current document also requires the sample to describe it; one that does not, like the UI, passes nothing.
// Whether a renderer's navigation sample is internally consistent: a status an HTTP response can have, a known ALPN
// identifier, bounded TLS names, no more failed or cached requests than requests, and DOMContentLoaded no later than load.
WEBCOMMON_API bool navigation_stats_are_well_formed(TabNavigationStats const&);

WEBCOMMON_API bool nerd_stats_sample_is_current(NerdStatsSource const& sample, u64 current_generation, Optional<Web::HTML::CrossProcessId> current_document_id);

}

#include <LibWebCommon/WebView/NerdStatsCodecs.h>
