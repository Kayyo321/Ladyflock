/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/MemoryStream.h>
#include <AK/Queue.h>
#include <Hub/HubClientEndpoint.h>
#include <LibCompositing/TypesCodecs.h>
#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibIPC/File.h>
#include <LibIPC/Message.h>
#include <LibTest/TestCase.h>
#include <LibWebCommon/WebView/NerdStatsCodecs.h>

// NerdMode.md §9 Phase 2.5: every Nerd Mode struct crosses at least one IPC hop (WebContent, Compositor or the Hub to
// the UI). The IPC compiler cannot check that a struct's .ipc definition lists every field of its C++ type, so each
// round trip below sets every field to a value other than its default.

template<typename T>
static ErrorOr<T> round_trip(T const& value)
{
    IPC::MessageBuffer buffer;
    IPC::Encoder encoder { buffer };
    TRY(encoder.encode(value));
    auto bytes = buffer.take_data();
    FixedMemoryStream stream { bytes.span() };
    Queue<IPC::Attachment> attachments;
    for (auto& attachment : buffer.take_attachments())
        attachments.enqueue(move(attachment));
    IPC::Decoder decoder { stream, attachments };
    return decoder.decode<T>();
}

TEST_CASE(nerd_stats_source_round_trips)
{
    WebView::NerdStatsSource source {
        .navigable_id = { .namespace_id = 3, .local_id = 11 },
        .document_id = { .namespace_id = 3, .local_id = 12 },
        .generation = 0x1234'5678'9abc,
    };
    EXPECT(MUST(round_trip(source)) == source);
}

TEST_CASE(navigation_stats_round_trip)
{
    WebView::TabNavigationStats stats;
    stats.http_status_code = 203;
    stats.http_protocol = "h2"_string;
    stats.cache_state = Requests::CacheState::Validated;
    stats.tls_version = "TLSv1.3"_string;
    stats.tls_cipher_suite = "TLS_AES_128_GCM_SHA256"_string;
    stats.document_timing = Requests::RequestTimingInfo {
        .domain_lookup_start_microseconds = 1,
        .domain_lookup_end_microseconds = 2,
        .connect_start_microseconds = 3,
        .connect_end_microseconds = 4,
        .secure_connect_start_microseconds = 5,
        .request_start_microseconds = 6,
        .response_start_microseconds = 7,
        .response_end_microseconds = 8,
        .encoded_body_size = 9,
        .http_version_alpn_identifier = Requests::ALPNHttpVersion::Http2_TLS,
    };
    stats.dom_content_loaded_ms = 120;
    stats.load_event_ms = 340;
    stats.total_requests = 41;
    stats.failed_requests = 2;
    stats.cached_requests = 17;
    stats.encoded_body_bytes = 5'000'000'000;
    stats.decoded_bytes = 7'000'000'000;
    stats.dns_mode = "TLS"_string;
    stats.is_partial = true;

    auto decoded = MUST(round_trip(stats));
    EXPECT_EQ(decoded.http_status_code, stats.http_status_code);
    EXPECT_EQ(decoded.http_protocol, stats.http_protocol);
    EXPECT(decoded.cache_state == stats.cache_state);
    EXPECT_EQ(decoded.tls_version, stats.tls_version);
    EXPECT_EQ(decoded.tls_cipher_suite, stats.tls_cipher_suite);
    VERIFY(decoded.document_timing.has_value());
    EXPECT_EQ(decoded.document_timing->domain_lookup_start_microseconds, 1);
    EXPECT_EQ(decoded.document_timing->secure_connect_start_microseconds, 5);
    EXPECT_EQ(decoded.document_timing->response_end_microseconds, 8);
    EXPECT_EQ(decoded.document_timing->encoded_body_size, 9);
    EXPECT(decoded.document_timing->http_version_alpn_identifier == Requests::ALPNHttpVersion::Http2_TLS);
    EXPECT_EQ(decoded.dom_content_loaded_ms, stats.dom_content_loaded_ms);
    EXPECT_EQ(decoded.load_event_ms, stats.load_event_ms);
    EXPECT_EQ(decoded.total_requests, stats.total_requests);
    EXPECT_EQ(decoded.failed_requests, stats.failed_requests);
    EXPECT_EQ(decoded.cached_requests, stats.cached_requests);
    EXPECT_EQ(decoded.encoded_body_bytes, stats.encoded_body_bytes);
    EXPECT_EQ(decoded.decoded_bytes, stats.decoded_bytes);
    EXPECT_EQ(decoded.dns_mode, stats.dns_mode);
    EXPECT_EQ(decoded.is_partial, stats.is_partial);

    // What was not observed stays absent rather than turning into zero.
    auto empty = MUST(round_trip(WebView::TabNavigationStats {}));
    EXPECT(!empty.http_status_code.has_value());
    EXPECT(!empty.cache_state.has_value());
    EXPECT(!empty.tls_version.has_value());
    EXPECT(!empty.tls_cipher_suite.has_value());
    EXPECT(!empty.document_timing.has_value());
    EXPECT(!empty.decoded_bytes.has_value());
}

TEST_CASE(navigation_stats_refuse_oversized_names)
{
    // A renderer is not trusted to bound the strings it sends.
    WebView::TabNavigationStats stats;
    stats.http_protocol = MUST(String::repeated('h', 65));
    EXPECT(round_trip(stats).is_error());

    stats.http_protocol = "h3"_string;
    stats.dns_mode = MUST(String::repeated('x', 65));
    EXPECT(round_trip(stats).is_error());
}

TEST_CASE(renderer_stats_round_trip)
{
    WebView::RendererNerdStats stats;
    stats.gc_live_cell_bytes = 1'000'000'001;
    stats.gc_external_bytes = 1'000'000'002;
    stats.gc_allocated_since_last_gc = 1'000'000'003;
    stats.gc_threshold_bytes = 1'000'000'004;
    stats.gc_total_collections = 5;
    stats.gc_last_pause_microseconds = 6;
    stats.gc_allocation_bytes_per_second = 7;
    stats.dom_node_count = 8;
    stats.dom_element_count = 9;
    stats.stylesheet_count = 10;
    stats.iframe_count = 11;
    stats.active_animations_count = 12;
    stats.last_style_recalc_microseconds = 13;
    stats.last_layout_microseconds = 14;
    stats.last_paint_record_microseconds = 15;
    stats.quirks_mode = "Limited Quirks"_string;
    stats.character_encoding = "windows-1252"_string;
    stats.content_type = "application/xhtml+xml"_string;
    stats.viewport_css_size = { 1280, 720 };
    stats.is_partial = true;

    auto decoded = MUST(round_trip(stats));
    EXPECT_EQ(decoded.gc_live_cell_bytes, stats.gc_live_cell_bytes);
    EXPECT_EQ(decoded.gc_external_bytes, stats.gc_external_bytes);
    EXPECT_EQ(decoded.gc_allocated_since_last_gc, stats.gc_allocated_since_last_gc);
    EXPECT_EQ(decoded.gc_threshold_bytes, stats.gc_threshold_bytes);
    EXPECT_EQ(decoded.gc_total_collections, stats.gc_total_collections);
    EXPECT_EQ(decoded.gc_last_pause_microseconds, stats.gc_last_pause_microseconds);
    EXPECT_EQ(decoded.gc_allocation_bytes_per_second, stats.gc_allocation_bytes_per_second);
    EXPECT_EQ(decoded.dom_node_count, stats.dom_node_count);
    EXPECT_EQ(decoded.dom_element_count, stats.dom_element_count);
    EXPECT_EQ(decoded.stylesheet_count, stats.stylesheet_count);
    EXPECT_EQ(decoded.iframe_count, stats.iframe_count);
    EXPECT_EQ(decoded.active_animations_count, stats.active_animations_count);
    EXPECT_EQ(decoded.last_style_recalc_microseconds, stats.last_style_recalc_microseconds);
    EXPECT_EQ(decoded.last_layout_microseconds, stats.last_layout_microseconds);
    EXPECT_EQ(decoded.last_paint_record_microseconds, stats.last_paint_record_microseconds);
    EXPECT_EQ(decoded.quirks_mode, stats.quirks_mode);
    EXPECT_EQ(decoded.character_encoding, stats.character_encoding);
    EXPECT_EQ(decoded.content_type, stats.content_type);
    EXPECT_EQ(decoded.viewport_css_size, stats.viewport_css_size);
    EXPECT_EQ(decoded.is_partial, stats.is_partial);

    stats.quirks_mode = MUST(String::repeated('q', 65));
    EXPECT(round_trip(stats).is_error());
}

TEST_CASE(compositor_frame_stats_round_trip)
{
    Compositing::CompositorFrameStats stats {
        .layer_count = 1,
        .tiles_rastered_last_frame = 2,
        .tiles_rastered_total = 5'000'000'003,
        .last_frame_time_microseconds = 4,
        .p95_frame_time_microseconds = 5,
        .uses_gpu_rasterization = true,
        .uses_remote_layer = true,
        .hdr_active = true,
        .display_refresh_rate_millihertz = 119'880,
    };
    EXPECT(MUST(round_trip(stats)) == stats);

    Compositing::CompositorFrameStats without_rate;
    EXPECT(!MUST(round_trip(without_rate)).display_refresh_rate_millihertz.has_value());
}

TEST_CASE(tab_performance_stats_round_trip)
{
    WebView::TabPerformanceStats stats;
    stats.cpu_percent = 12.5;
    stats.memory_bytes = 5'000'000'001;
    stats.peak_memory_bytes = 5'000'000'002;
    stats.download_bytes_per_second = 3;
    stats.upload_bytes_per_second = 4;
    stats.frames_per_second = 59.5;
    stats.cpu_history = { 1.0, 2.5, 4.0 };
    stats.other_tabs_sharing_processes = 2;
    stats.top_level_child_id = 77;
    stats.process_count = 3;
    stats.subframe_count = 2;
    stats.total_download_bytes = 5;
    stats.total_upload_bytes = 6;
    stats.seconds_until_discarded = -7;
    stats.discard_blockers = WebView::DiscardBlockers::PlayingAudio | WebView::DiscardBlockers::Pinned;
    stats.observed_download_bytes = 8;
    stats.observed_upload_bytes = 9;
    stats.most_constrained_process_memory_bytes = 10;
    stats.is_partial = true;

    auto decoded = MUST(round_trip(stats));
    EXPECT_EQ(decoded.cpu_percent, stats.cpu_percent);
    EXPECT_EQ(decoded.memory_bytes, stats.memory_bytes);
    EXPECT_EQ(decoded.peak_memory_bytes, stats.peak_memory_bytes);
    EXPECT_EQ(decoded.download_bytes_per_second, stats.download_bytes_per_second);
    EXPECT_EQ(decoded.upload_bytes_per_second, stats.upload_bytes_per_second);
    EXPECT_EQ(decoded.frames_per_second, stats.frames_per_second);
    EXPECT_EQ(decoded.cpu_history, stats.cpu_history);
    EXPECT_EQ(decoded.other_tabs_sharing_processes, stats.other_tabs_sharing_processes);
    EXPECT_EQ(decoded.top_level_child_id, stats.top_level_child_id);
    EXPECT_EQ(decoded.process_count, stats.process_count);
    EXPECT_EQ(decoded.subframe_count, stats.subframe_count);
    EXPECT_EQ(decoded.total_download_bytes, stats.total_download_bytes);
    EXPECT_EQ(decoded.total_upload_bytes, stats.total_upload_bytes);
    EXPECT_EQ(decoded.seconds_until_discarded, stats.seconds_until_discarded);
    EXPECT(decoded.discard_blockers == stats.discard_blockers);
    EXPECT_EQ(decoded.observed_download_bytes, stats.observed_download_bytes);
    EXPECT_EQ(decoded.observed_upload_bytes, stats.observed_upload_bytes);
    EXPECT_EQ(decoded.most_constrained_process_memory_bytes, stats.most_constrained_process_memory_bytes);
    EXPECT_EQ(decoded.is_partial, stats.is_partial);
}

TEST_CASE(browser_telemetry_snapshot_round_trips)
{
    WebView::BrowserTelemetrySnapshot snapshot;
    snapshot.total_memory_bytes = 6'000'000'001;
    snapshot.total_cpu_percent = 33.25;
    snapshot.total_process_count = 9;
    snapshot.gpu_painting_enabled = true;
    snapshot.http_disk_cache_bytes = 123'456'789;
    snapshot.http_disk_cache_limit_bytes = 1'000'000'000;
    snapshot.by_process_type = {
        { .type = WebView::ProcessType::WebContent, .count = 4, .memory_bytes = 400, .cpu_percent = 20.5 },
        { .type = WebView::ProcessType::RequestServer, .count = 1, .memory_bytes = 50, .cpu_percent = 1.25 },
    };
    snapshot.is_partial = true;

    auto decoded = MUST(round_trip(snapshot));
    EXPECT_EQ(decoded.total_memory_bytes, snapshot.total_memory_bytes);
    EXPECT_EQ(decoded.total_cpu_percent, snapshot.total_cpu_percent);
    EXPECT_EQ(decoded.total_process_count, snapshot.total_process_count);
    EXPECT_EQ(decoded.gpu_painting_enabled, snapshot.gpu_painting_enabled);
    EXPECT_EQ(decoded.http_disk_cache_bytes, snapshot.http_disk_cache_bytes);
    EXPECT_EQ(decoded.http_disk_cache_limit_bytes, snapshot.http_disk_cache_limit_bytes);
    VERIFY(decoded.by_process_type.size() == 2);
    for (size_t i = 0; i < 2; ++i) {
        EXPECT(decoded.by_process_type[i].type == snapshot.by_process_type[i].type);
        EXPECT_EQ(decoded.by_process_type[i].count, snapshot.by_process_type[i].count);
        EXPECT_EQ(decoded.by_process_type[i].memory_bytes, snapshot.by_process_type[i].memory_bytes);
        EXPECT_EQ(decoded.by_process_type[i].cpu_percent, snapshot.by_process_type[i].cpu_percent);
    }
    EXPECT_EQ(decoded.is_partial, snapshot.is_partial);

    // A private or named-identity scope gets the snapshot without a disk cache figure, which must stay absent.
    snapshot.http_disk_cache_bytes = {};
    EXPECT(!MUST(round_trip(snapshot)).http_disk_cache_bytes.has_value());
}
