/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/AnyOf.h>
#include <AK/Array.h>
#include <LibWebCommon/WebView/NerdStats.h>

namespace WebView {

bool navigation_stats_are_well_formed(TabNavigationStats const& stats)
{
    if (stats.http_status_code.has_value() && (*stats.http_status_code < 100 || *stats.http_status_code > 599))
        return false;

    static constexpr Array known_protocols { ""sv, "http/1.0"sv, "http/1.1"sv, "h2"sv, "h2c"sv, "h3"sv };
    if (!any_of(known_protocols, [&](auto protocol) { return stats.http_protocol == protocol; }))
        return false;

    // NB: A TLS version or cipher suite name is far shorter than this. RequestServer passes on none longer.
    static constexpr size_t maximum_tls_name_bytes = 128;
    auto is_valid_name = [](Optional<String> const& name) {
        return !name.has_value() || (!name->is_empty() && name->bytes().size() <= maximum_tls_name_bytes);
    };
    if (!is_valid_name(stats.tls_version) || !is_valid_name(stats.tls_cipher_suite))
        return false;

    if (stats.failed_requests > stats.total_requests || stats.cached_requests > stats.total_requests)
        return false;

    if (stats.dom_content_loaded_ms.has_value() && stats.load_event_ms.has_value() && *stats.dom_content_loaded_ms > *stats.load_event_ms)
        return false;

    if (stats.document_timing.has_value() && stats.document_timing->encoded_body_size < 0)
        return false;

    return true;
}

bool nerd_stats_sample_is_current(NerdStatsSource const& sample, u64 current_generation, Optional<Web::HTML::CrossProcessId> current_document_id)
{
    if (current_generation == 0 || sample.generation != current_generation)
        return false;
    if (current_document_id.has_value() && sample.document_id != *current_document_id)
        return false;
    return true;
}

}
