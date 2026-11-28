/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Checked.h>
#include <LibCore/Timer.h>
#include <LibRequests/ALPNHttpVersion.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/Fetch/Engine/NetworkActivity.h>
#include <LibWeb/Fetch/Infrastructure/NavigationNetworkDetails.h>
#include <LibWeb/HTML/EventLoop/EventLoop.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/HTML/Scripting/Environments.h>
#include <LibWeb/Page/Page.h>
#include <WebContent/NavigationStatsCollector.h>
#include <WebContent/PageClient.h>

namespace WebContent {

static constexpr auto streaming_sample_interval = AK::Duration::from_seconds(1);

static u32 saturating_add(u32 left, u64 right)
{
    Checked<u32> sum = left;
    sum += static_cast<u32>(min<u64>(right, NumericLimits<u32>::max()));
    return sum.has_overflow() ? NumericLimits<u32>::max() : sum.value();
}

static u64 saturating_add(u64 left, u64 right)
{
    Checked<u64> sum = left;
    sum += right;
    return sum.has_overflow() ? NumericLimits<u64>::max() : sum.value();
}

static Optional<u32> milliseconds_since_time_origin(double milliseconds)
{
    // NB: A time of 0 is one the document has not reached.
    if (!(milliseconds > 0))
        return {};
    return static_cast<u32>(min(milliseconds + 0.5, static_cast<double>(NumericLimits<u32>::max())));
}

static GC::Ptr<Web::DOM::Document> active_top_level_document(Web::Page& page)
{
    if (!page.has_local_traversable())
        return {};
    auto traversable = page.local_traversable();
    if (!traversable->is_top_level_traversable())
        return {};
    return traversable->active_document();
}

NavigationStatsCollector::NavigationStatsCollector(Web::Page& page, u64 generation, SampleCallback on_sample)
    : m_on_sample(move(on_sample))
    , m_generation(generation)
{
    if (auto document = active_top_level_document(page)) {
        bind(*document, true);
        send_after_current_task();
    }
}

NavigationStatsCollector::~NavigationStatsCollector()
{
    unbind();
}

void NavigationStatsCollector::set_generation(u64 generation)
{
    if (m_generation == generation)
        return;
    m_generation = generation;
    send_after_current_task();
}

void NavigationStatsCollector::bind(Web::DOM::Document& document, bool is_partial)
{
    unbind();

    auto navigable = document.navigable();
    if (!navigable || !navigable->is_top_level_traversable())
        return;

    m_navigable_id = navigable->id();
    m_document_id = document.id();
    m_document = document;
    m_is_partial = is_partial;

    m_main_response = document.navigation_network_details();
    if (m_main_response) {
        m_main_response->on_change = [weak_collector = make_weak_ptr()] {
            if (weak_collector)
                weak_collector->did_change_main_response();
        };
    }
}

void NavigationStatsCollector::unbind()
{
    if (m_main_response)
        m_main_response->on_change = nullptr;
    m_main_response = nullptr;
    m_navigable_id.clear();
    m_document_id.clear();
    m_document = {};

    // NB: A request still in flight belongs to the document that started it. When it ends, it is no longer followed,
    //     so nothing of it reaches the next document.
    m_tracked_requests.clear();
    m_subresource_requests = 0;
    m_failed_subresource_requests = 0;
    m_cached_subresource_requests = 0;
    m_subresource_encoded_body_bytes = 0;
    m_subresource_decoded_body_bytes = 0;
    m_saw_decoded_body_size = false;
    m_is_partial = false;

    if (m_throttle_timer)
        m_throttle_timer->stop();
}

bool NavigationStatsCollector::is_bound_to(Web::HTML::CrossProcessId navigable_id, Web::HTML::CrossProcessId document_id) const
{
    return m_navigable_id == navigable_id && m_document_id == document_id && m_document;
}

void NavigationStatsCollector::did_change_top_level_document(Web::DOM::Document& document)
{
    // A document that became active after the collector started has every request counted from its response on,
    // unless it had already loaded some of its resources before it became active.
    bind(document, document.readiness() != Web::HTML::DocumentReadyState::Loading);
    send_after_current_task();
}

void NavigationStatsCollector::did_change_main_response()
{
    if (!m_document)
        return;
    // NB: RequestServer reports the connection along with the headers it sends again to this process. Those are the
    //     main response's headers; its end comes as the body streams in, like a subresource's.
    if (m_main_response && m_main_response->has_finished())
        send_soon();
    else
        send_now();
}

void NavigationStatsCollector::did_observe_network_activity(Web::Fetch::Engine::Event::NetworkActivity const& network_activity)
{
    if (!m_document_id.has_value())
        return;

    using Activity = Web::Fetch::Engine::Event::NetworkActivity;
    auto request_id = network_activity.request_id.value();

    network_activity.activity.visit(
        [&](Activity::RequestStarted const& started) {
            if (started.is_top_level_navigation_request || started.top_level_document_id != m_document_id)
                return;
            m_subresource_requests = saturating_add(m_subresource_requests, 1);
            if (m_tracked_requests.size() < maximum_tracked_requests)
                m_tracked_requests.set(request_id, {});
            send_soon();
        },
        [&](Activity::ResponseHeaders const& headers) {
            auto tracked = m_tracked_requests.get(request_id);
            // NB: RequestServer sends a response's trailers as a second set of headers, which is not another response.
            if (!tracked.has_value() || tracked->saw_response)
                return;
            tracked->saw_response = true;
            if (headers.cache_state != Requests::CacheState::NotCached)
                m_cached_subresource_requests = saturating_add(m_cached_subresource_requests, 1);
            if (headers.status_code >= 400) {
                tracked->counted_as_failed = true;
                m_failed_subresource_requests = saturating_add(m_failed_subresource_requests, 1);
            }
            m_tracked_requests.set(request_id, *tracked);
            send_soon();
        },
        [&](Activity::ResponseBodyBytes const&) {},
        [&](Activity::RequestFinished const& finished) {
            auto tracked = m_tracked_requests.take(request_id);
            if (!tracked.has_value())
                return;
            if (finished.network_error.has_value() && !tracked->counted_as_failed)
                m_failed_subresource_requests = saturating_add(m_failed_subresource_requests, 1);
            if (finished.timing_info.encoded_body_size > 0)
                m_subresource_encoded_body_bytes = saturating_add(m_subresource_encoded_body_bytes, static_cast<u64>(finished.timing_info.encoded_body_size));
            // NB: RequestServer counts the body bytes it delivered, after it removed any content coding.
            m_subresource_decoded_body_bytes = saturating_add(m_subresource_decoded_body_bytes, finished.total_size);
            m_saw_decoded_body_size = true;
            send_soon();
        });
}

void NavigationStatsCollector::did_reach_dom_content_loaded(Web::HTML::CrossProcessId navigable_id, Web::HTML::CrossProcessId document_id)
{
    if (is_bound_to(navigable_id, document_id))
        send_now();
}

void NavigationStatsCollector::did_finish_loading(Web::HTML::CrossProcessId navigable_id, Web::HTML::CrossProcessId document_id)
{
    // NB: The document is complete before its load event fires, and the event's start time is recorded after this, in
    //     the same task.
    if (is_bound_to(navigable_id, document_id))
        send_after_current_task();
}

WebView::TabNavigationStats NavigationStatsCollector::current_stats() const
{
    WebView::TabNavigationStats stats;
    stats.is_partial = m_is_partial;

    auto document = m_document.ptr();
    if (!document)
        return stats;

    u64 decoded_bytes = m_subresource_decoded_body_bytes;
    bool has_decoded_bytes = m_saw_decoded_body_size;

    if (auto const& main = m_main_response) {
        auto const& url = document->url();
        if (url.scheme() == "http"sv || url.scheme() == "https"sv)
            stats.http_status_code = main->status();

        stats.cache_state = main->cache_state();

        auto http_version = Requests::ALPNHttpVersion::None;
        if (auto const& connection = main->connection_info(); connection.has_value()) {
            http_version = connection->http_version;
            stats.tls_version = connection->tls_version;
            stats.tls_cipher_suite = connection->tls_cipher_suite;
        }
        if (auto const& timing = main->timing_info(); timing.has_value()) {
            if (http_version == Requests::ALPNHttpVersion::None)
                http_version = timing->http_version_alpn_identifier;
            stats.document_timing = *timing;
            if (timing->encoded_body_size > 0)
                stats.encoded_body_bytes = static_cast<u64>(timing->encoded_body_size);
        }
        stats.http_protocol = MUST(String::from_byte_string(Requests::alpn_http_version_to_byte_string(http_version)));

        stats.total_requests = main->hop_count();
        if (main->cache_state() != Requests::CacheState::NotCached)
            stats.cached_requests = 1;
        if (main->status() >= 400 || main->failed())
            stats.failed_requests = 1;
        if (auto const& delivered = main->delivered_body_size(); delivered.has_value()) {
            decoded_bytes = saturating_add(decoded_bytes, *delivered);
            has_decoded_bytes = true;
        }
    }

    stats.total_requests = saturating_add(stats.total_requests, m_subresource_requests);
    stats.failed_requests = saturating_add(stats.failed_requests, m_failed_subresource_requests);
    stats.cached_requests = saturating_add(stats.cached_requests, m_cached_subresource_requests);
    stats.encoded_body_bytes = saturating_add(stats.encoded_body_bytes, m_subresource_encoded_body_bytes);
    if (has_decoded_bytes)
        stats.decoded_bytes = decoded_bytes;

    auto const& load_timing = document->load_timing_info();
    stats.dom_content_loaded_ms = milliseconds_since_time_origin(load_timing.dom_content_loaded_event_start_time);
    stats.load_event_ms = milliseconds_since_time_origin(load_timing.load_event_start_time);
    if (stats.dom_content_loaded_ms.has_value() && stats.load_event_ms.has_value() && *stats.dom_content_loaded_ms > *stats.load_event_ms)
        stats.dom_content_loaded_ms = stats.load_event_ms;

    // NB: The browser states its own DNS mode (see WebView::WebContentPage::did_update_navigation_stats()).
    return stats;
}

void NavigationStatsCollector::send_after_current_task()
{
    auto document = m_document.ptr();
    if (!document)
        return;

    // NB: The task finds the collector through the page, so it acts only if the page still collects for the document.
    Web::HTML::queue_global_task(Web::HTML::Task::Source::NavigationAndTraversal, Web::HTML::relevant_global_object(*document), GC::create_function(document->heap(), GC::captures(GC::Ref { *document }), [](auto& document) {
        auto navigable = document->navigable();
        if (!navigable || !navigable->is_top_level_traversable() || !document->is_active())
            return;
        auto* page_client = as_if<PageClient>(document->page().client());
        if (!page_client)
            return;
        if (auto* collector = page_client->navigation_stats_collector(); collector && collector->is_bound_to(navigable->id(), document->id()))
            collector->send_now();
    }));
}

void NavigationStatsCollector::send_now()
{
    if (m_throttle_timer)
        m_throttle_timer->stop();
    if (!m_navigable_id.has_value() || !m_document_id.has_value() || !m_document || m_generation == 0)
        return;

    WebView::NerdStatsSource source {
        .navigable_id = *m_navigable_id,
        .document_id = *m_document_id,
        .generation = m_generation,
    };
    m_on_sample(source, current_stats());
}

void NavigationStatsCollector::send_soon()
{
    if (!m_throttle_timer)
        m_throttle_timer = Core::Timer::create_single_shot(streaming_sample_interval, [this] { send_now(); });
    if (!m_throttle_timer->is_active())
        m_throttle_timer->start();
}

}
