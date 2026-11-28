/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibCore/EventLoop.h>
#include <LibHTTP/Cache/DiskCache.h>
#include <LibIPC/TransportHandle.h>
#include <LibPrivacy/Hooks/RequestServerHooks.h>
#include <RequestServer/AlternativeServices.h>
#include <RequestServer/CertificateExceptions.h>
#include <RequestServer/ControlConnectionFromClient.h>
#include <RequestServer/PrivacyPolicy.h>
#include <RequestServer/Request.h>
#include <RequestServer/Resolver.h>

namespace RequestServer {

static ControlConnectionFromClient* s_control_connection = nullptr;

static constexpr auto disk_cache_size_report_delay = AK::Duration::from_seconds(2);

ControlConnectionFromClient::ControlConnectionFromClient(NonnullOwnPtr<IPC::Transport> transport, RequestServer::ConnectionFromClient::ConnectionMap& connections, RequestServer::ConnectionFromClient::RequestTransferLeaseMap& request_transfer_leases, Optional<HTTP::DiskCache&> disk_cache)
    : IPC::ConnectionFromClient<RequestServerControlClientEndpoint, RequestServerControlEndpoint>(*this, move(transport), 0)
    , m_connections(connections)
    , m_request_transfer_leases(request_transfer_leases)
    , m_disk_cache(disk_cache)
    , m_resolver(Resolver::default_resolver())
{
    VERIFY(s_control_connection == nullptr);
    s_control_connection = this;
    reset_privacy_network_gate();
#if defined(AK_OS_LINUX)
    // The Linux sandbox denies RequestServer the files that the system resolver reads, like /etc/resolv.conf.
    Resolver::resolve_system_names_remotely();
#endif

    if (m_disk_cache.has_value()) {
        // Coalesce the size changes of a burst of cache writes into one report.
        m_disk_cache_size_report_timer = Core::Timer::create_single_shot(disk_cache_size_report_delay, [this] {
            async_disk_cache_size_changed(m_disk_cache->estimated_size());
        });
        m_disk_cache->set_on_estimated_size_change([this] {
            if (!m_disk_cache_size_report_timer->is_active())
                m_disk_cache_size_report_timer->start();
        });

        // The cache may have been on disk before this process started.
        m_disk_cache_size_report_timer->start();
    }
}

ControlConnectionFromClient::~ControlConnectionFromClient()
{
    if (m_disk_cache.has_value())
        m_disk_cache->set_on_estimated_size_change(nullptr);
    if (s_control_connection == this)
        s_control_connection = nullptr;
}

Optional<ControlConnectionFromClient&> ControlConnectionFromClient::the()
{
    if (s_control_connection)
        return *s_control_connection;
    return {};
}

void ControlConnectionFromClient::die()
{
    m_performance_timer = nullptr;
    Request::set_performance_monitor_enabled(false);
    Request::set_connection_details_enabled(false);

    if (m_disk_cache.has_value())
        m_disk_cache->set_on_estimated_size_change(nullptr);
    m_disk_cache_size_report_timer = nullptr;

    if (s_control_connection == this)
        s_control_connection = nullptr;

    privacy_network_gate().mark_coordinator_lost();
    quiesce_active_network_work();

    auto pending_web_request_checks = move(m_pending_web_request_checks);
    for (auto& [check_id, callback] : pending_web_request_checks)
        callback(false);

    if (m_connections.is_empty())
        Core::EventLoop::current().quit(0);
}

void ControlConnectionFromClient::quiesce_active_network_work()
{
    auto pending_system_resolutions = move(m_pending_system_resolutions);
    for (auto& [resolution_id, on_resolved] : pending_system_resolutions)
        on_resolved(Error::from_string_literal("Blocked by privacy policy"));

    Resolver::quiesce_for_privacy_policy();

    Vector<NonnullRefPtr<RequestServer::ConnectionFromClient>> connections;
    connections.ensure_capacity(m_connections.size());
    for (auto& entry : m_connections)
        connections.unchecked_append(entry.value);
    for (auto& connection : connections)
        connection->quiesce_for_policy_tightening({});
}

Messages::RequestServerControl::InstallPrivacyPolicyResponse ControlConnectionFromClient::install_privacy_policy(Privacy::PolicySnapshot snapshot)
{
    auto outcome = privacy_network_gate().install(snapshot);
    if (outcome.ack.accepted && outcome.requires_quiesce)
        quiesce_active_network_work();
    return outcome.ack;
}

ErrorOr<ControlConnectionFromClient::ClientSocket> ControlConnectionFromClient::create_client_socket(IsPrivate is_private, SiteBinding site_binding)
{
    auto paired = TRY(IPC::Transport::create_paired());
    auto handle = move(paired.remote_handle);
    auto disk_cache = is_private == IsPrivate::Yes ? Optional<HTTP::DiskCache&> {} : m_disk_cache;

    // Note: A ref is stored in the m_connections map
    auto client = adopt_ref(*new RequestServer::ConnectionFromClient(move(paired.local), is_private, site_binding, m_connections, m_request_transfer_leases, disk_cache));

    return ClientSocket { .handle = move(handle), .client_id = client->client_id() };
}

static bool is_valid_site_binding(SiteBinding site_binding)
{
    return site_binding == SiteBinding::Unrestricted || site_binding == SiteBinding::Bound;
}

Messages::RequestServerControl::ConnectNewClientResponse ControlConnectionFromClient::connect_new_client(IsPrivate is_private, SiteBinding site_binding)
{
    if (!is_valid_site_binding(site_binding)) {
        did_misbehave("connect_new_client: invalid site binding");
        return { IPC::TransportHandle {}, -1 };
    }

    auto client_socket = create_client_socket(is_private, site_binding);
    if (client_socket.is_error()) {
        dbgln("Failed to create client socket: {}", client_socket.error());
        return { IPC::TransportHandle {}, -1 };
    }

    return { move(client_socket.value().handle), client_socket.value().client_id };
}

Messages::RequestServerControl::ConnectNewClientsResponse ControlConnectionFromClient::connect_new_clients(size_t count, IsPrivate is_private, SiteBinding site_binding)
{
    if (!is_valid_site_binding(site_binding)) {
        did_misbehave("connect_new_clients: invalid site binding");
        return { Vector<IPC::TransportHandle> {}, Vector<int> {} };
    }

    Vector<IPC::TransportHandle> handles;
    Vector<int> client_ids;
    handles.ensure_capacity(count);
    client_ids.ensure_capacity(count);

    for (size_t i = 0; i < count; ++i) {
        auto client_socket = create_client_socket(is_private, site_binding);
        if (client_socket.is_error()) {
            dbgln("Failed to create client socket: {}", client_socket.error());
            return { Vector<IPC::TransportHandle> {}, Vector<int> {} };
        }

        handles.unchecked_append(move(client_socket.value().handle));
        client_ids.unchecked_append(client_socket.value().client_id);
    }

    return { move(handles), move(client_ids) };
}

void ControlConnectionFromClient::bind_client_to_site(int client_id, Utf16String top_level_site, Optional<Utf16String> frame_site)
{
    // A client that has disconnected meanwhile needs no binding.
    if (auto connection = m_connections.get(client_id); connection.has_value())
        connection.value()->bind_to_site({}, top_level_site, frame_site);
}

void ControlConnectionFromClient::designate_request_adopter(u64 designation_id, int source_client_id, u64 source_request_id, int adopter_client_id)
{
    auto lease_key = Requests::RequestTransferLeaseKey { source_client_id, source_request_id };
    if (auto lease = m_request_transfer_leases.get(lease_key); lease.has_value() && m_connections.contains(adopter_client_id))
        lease->adopter_client_id = adopter_client_id;
    async_request_adopter_designated(designation_id);
}

void ControlConnectionFromClient::set_disk_cache_settings(HTTP::DiskCacheSettings disk_cache_settings)
{
    if (m_disk_cache.has_value())
        m_disk_cache->set_maximum_disk_cache_size(disk_cache_settings.maximum_size);
}

void ControlConnectionFromClient::set_dns_server(ByteString host_or_address, u16 port, bool use_tls, bool validate_dnssec_locally)
{
    auto& dns_info = DNSInfo::the();

    if (host_or_address == dns_info.server_hostname && port == dns_info.port && use_tls == dns_info.use_dns_over_tls && validate_dnssec_locally == dns_info.validate_dnssec_locally)
        return;

    dns_info.server_hostname = host_or_address;
    dns_info.port = port;
    dns_info.use_dns_over_tls = use_tls;
    dns_info.validate_dnssec_locally = validate_dnssec_locally;

    Resolver::reset_connections();
}

void ControlConnectionFromClient::set_use_system_dns()
{
    auto& dns_info = DNSInfo::the();
    dns_info.server_hostname = {};

    Resolver::reset_connections();
}

void ControlConnectionFromClient::set_proxy_configuration(HTTP::ProxyConfiguration proxy_configuration)
{
    RequestServer::set_proxy_configuration(move(proxy_configuration));
}

void ControlConnectionFromClient::trust_certificate(ByteString host, u16 port, ByteString fingerprint)
{
    add_certificate_exception(host, port, move(fingerprint));
}

void ControlConnectionFromClient::set_performance_monitor_enabled(bool enabled, u64 generation)
{
    auto starts = enabled && (!m_performance_timer || generation != m_performance_generation);
    // NB: A new generation while reporting is on starts over, so that nothing counted for the old one is reported
    //     under the new one.
    if (starts && m_performance_timer)
        Request::set_performance_monitor_enabled(false);
    m_performance_generation = generation;
    Request::set_performance_monitor_enabled(enabled);
    if (!enabled) {
        m_performance_timer = nullptr;
        return;
    }
    if (!starts)
        return;
    // NB: Establish baselines for requests already in flight before reporting starts.
    for (auto& connection : m_connections) {
        for (auto& request : connection.value->m_active_requests)
            request.value->sample_network_usage();
    }
    m_last_performance_push = MonotonicTime::now();
    if (!m_performance_timer) {
        m_performance_timer = Core::Timer::create_repeating(AK::Duration::from_milliseconds(500), [this] { push_network_usage(); });
        m_performance_timer->start();
    } else {
        m_performance_timer->restart();
    }
}

void ControlConnectionFromClient::set_connection_details_enabled(bool enabled)
{
    Request::set_connection_details_enabled(enabled);
}

void ControlConnectionFromClient::set_network_attribution_epoch(u64 epoch)
{
    Request::set_network_attribution_epoch(epoch);
}

void ControlConnectionFromClient::push_network_usage()
{
    for (auto& connection : m_connections) {
        for (auto& request : connection.value->m_active_requests)
            request.value->sample_network_usage();
    }
    auto now = MonotonicTime::now();
    async_network_usage(Request::take_network_usage(), (now - *m_last_performance_push).to_microseconds(), m_performance_generation);
    m_last_performance_push = now;
}

void ControlConnectionFromClient::estimate_cache_size_accessed_since(u64 cache_size_estimation_id, UnixDateTime since)
{
    Requests::CacheSizes sizes;

    if (m_disk_cache.has_value())
        sizes = m_disk_cache->estimate_cache_size_accessed_since(since);

    async_estimated_cache_size(cache_size_estimation_id, sizes);
}

void ControlConnectionFromClient::remove_cache_entries_accessed_since(u64 clear_cache_request_id, UnixDateTime since)
{
    if (m_disk_cache.has_value())
        m_disk_cache->remove_entries_accessed_since(since);
    AlternativeServiceCache::the().remove_entries_received_since(since);

    async_removed_cache_entries(clear_cache_request_id);
}

void ControlConnectionFromClient::retrieve_cache_access_profile(u64 access_profile_request_id, AK::Duration granularity)
{
    Vector<Requests::CacheAccessBucket> buckets;

    if (m_disk_cache.has_value())
        buckets = m_disk_cache->access_profile(granularity);

    async_retrieved_cache_access_profile(access_profile_request_id, move(buckets));
}

void ControlConnectionFromClient::remove_cache_entries_accessed_before(UnixDateTime before)
{
    if (m_disk_cache.has_value())
        m_disk_cache->remove_entries_accessed_before(before);
}

DNS::Resolver::CancelRemoteSystemResolution ControlConnectionFromClient::resolve_host_with_system_resolver(ByteString const& host, Core::Socket::AddressFamily family, Function<void(DNS::Resolver::SystemResolution)> on_resolved)
{
    VERIFY(family != Core::Socket::AddressFamily::Unspecified);

    if (Privacy::Hooks::on_before_dns_lookup(privacy_network_gate(), host, true).is_denied()) {
        Core::deferred_invoke([on_resolved = move(on_resolved)]() mutable {
            on_resolved(Error::from_string_literal("Blocked by privacy policy"));
        });
        return {};
    }

    auto resolution_id = m_next_system_resolution_id++;
    m_pending_system_resolutions.set(resolution_id, move(on_resolved));
    async_resolve_host_with_system_resolver(resolution_id, host, family == Core::Socket::AddressFamily::IPv6Only);

    return [weak_this = make_weak_ptr<ControlConnectionFromClient>(), resolution_id] {
        auto self = weak_this.strong_ref();
        if (self && self->m_pending_system_resolutions.remove(resolution_id))
            self->m_cancelled_system_resolutions.set(resolution_id);
    };
}

void ControlConnectionFromClient::resolved_host_with_system_resolver(u64 resolution_id, Optional<Vector<ByteString>> addresses, Optional<ByteString> canonical_name)
{
    auto on_resolved = m_pending_system_resolutions.take(resolution_id);
    if (!on_resolved.has_value()) {
        // The answer to a lookup the resolver gave up on still comes, and is dropped.
        if (m_cancelled_system_resolutions.remove(resolution_id))
            return;
        did_misbehave("Unexpected system resolver answer");
        return;
    }

    if (!addresses.has_value()) {
        (*on_resolved)(Error::from_string_literal("The system resolver could not resolve the name"));
        return;
    }

    Vector<Variant<IPv4Address, IPv6Address>> parsed_addresses;
    for (auto const& address : *addresses) {
        if (auto ipv4_address = IPv4Address::from_string(address); ipv4_address.has_value())
            parsed_addresses.append(*ipv4_address);
        else if (auto ipv6_address = IPv6Address::from_string(address); ipv6_address.has_value())
            parsed_addresses.append(*ipv6_address);
        else
            dbgln("RequestServer: Ignoring an address the system resolver returned that does not parse: {}", address);
    }
    (*on_resolved)(DNS::Resolver::ResolvedSystemHost { move(parsed_addresses), move(canonical_name) });
}

void ControlConnectionFromClient::retrieved_http_cookie(int client_id, u64 request_id, RequestType request_type, u64 cookie_request_id, String cookie)
{
    note_event_tick("ipc-retrieved-cookie"sv);

    if (auto connection = m_connections.get(client_id); connection.has_value()) {
        if (request_type == RequestType::WebSocket) {
            if (!(*connection)->websocket_retrieved_http_cookie({}, request_id, cookie_request_id, move(cookie)))
                did_misbehave("Unexpected WebSocket HTTP cookie response");
            return;
        }

        auto request = [&]() {
            switch (request_type) {
            case RequestType::Fetch:
            case RequestType::Imported:
                return (*connection)->m_active_requests.get(request_id);
            case RequestType::BackgroundRevalidation:
                return (*connection)->m_active_revalidation_requests.get(request_id);
            case RequestType::Connect:
            case RequestType::WebSocket:
                did_misbehave("HTTP cookie response has an invalid request type");
                return decltype((*connection)->m_active_requests.get(request_id)) {};
            }
            VERIFY_NOT_REACHED();
        }();

        if (request.has_value() && !(*request)->notify_retrieved_http_cookie({}, cookie_request_id, cookie))
            did_misbehave("Duplicate or unexpected HTTP cookie response");
    }
}

void ControlConnectionFromClient::stored_response_cookies_and_hsts_policy(int client_id, u64 request_id, u64 store_request_id)
{
    if (auto connection = m_connections.get(client_id); connection.has_value()) {
        // Request IDs can collide with background revalidations; the storage request ID disambiguates acknowledgements.
        for (auto* requests : { &(*connection)->m_active_requests, &(*connection)->m_active_revalidation_requests }) {
            if (auto request = requests->get(request_id); request.has_value()) {
                if (!(*request)->notify_stored_response_cookies_and_hsts_policy({}, store_request_id)) {
                    did_misbehave("Duplicate or unexpected response cookie storage acknowledgement");
                    return;
                }
            }
        }
    }
}

void ControlConnectionFromClient::set_web_request_watch_filter(bool enabled, bool match_all_urls, Vector<String> exact_hosts, Vector<String> suffix_hosts)
{
    m_web_request_watch_enabled = enabled;
    m_web_request_match_all_urls = match_all_urls;
    m_web_request_exact_hosts = move(exact_hosts);
    m_web_request_suffix_hosts = move(suffix_hosts);
}

bool ControlConnectionFromClient::should_check_web_request(URL::URL const& url) const
{
    if (!m_web_request_watch_enabled)
        return false;
    if (m_web_request_match_all_urls)
        return true;

    auto host_view = url.serialized_host();
    if (host_view.is_empty())
        return false;

    for (auto const& exact : m_web_request_exact_hosts) {
        if (host_view.equals_ignoring_ascii_case(exact))
            return true;
    }

    for (auto const& suffix : m_web_request_suffix_hosts) {
        auto suffix_view = suffix.bytes_as_string_view();
        if (host_view.equals_ignoring_ascii_case(suffix_view))
            return true;
        if (host_view.length() > suffix_view.length()
            && host_view.ends_with(suffix_view, CaseSensitivity::CaseInsensitive)
            && host_view[host_view.length() - suffix_view.length() - 1] == '.') {
            return true;
        }
    }

    return false;
}

void ControlConnectionFromClient::check_web_request_before_request(int client_id, URL::URL const& url, ByteString const& method, Function<void(bool cancel)> callback)
{
    auto check_id = m_next_web_request_check_id++;
    m_pending_web_request_checks.set(check_id, move(callback));
    async_check_web_request_before_request(check_id, client_id, url, method);
}

void ControlConnectionFromClient::did_check_web_request_before_request(u64 check_id, bool cancel)
{
    if (auto callback = m_pending_web_request_checks.take(check_id); callback.has_value())
        (*callback)(cancel);
}

}
