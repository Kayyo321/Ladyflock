/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ByteString.h>
#include <AK/Time.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Socket.h>
#include <LibCore/System.h>
#include <LibCore/TCPServer.h>
#include <LibHTTP/Cache/DiskCache.h>
#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibIPC/Transport.h>
#include <LibRequests/RequestTimingInfo.h>
#include <LibRequests/ResponseConnectionInfo.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include "TestPrivacyHelper.h"
#include <RequestServer/CURL.h>
#include <RequestServer/ConnectionFromClient.h>
#include <RequestServer/Request.h>
#include <RequestServer/ResourceSubstitutionMap.h>

namespace {

// A local HTTP server that answers every request with the same small response.
class HTTPServer {
public:
    HTTPServer()
    {
        m_server = MUST(Core::TCPServer::try_create());
        MUST(m_server->listen(IPv4Address { 127, 0, 0, 1 }, 0));

        m_server->on_ready_to_accept = [this] {
            auto socket = MUST(m_server->accept());
            MUST(socket->set_blocking(false));

            auto connection_index = m_connections.size();
            m_connections.append(Connection { move(socket) });

            auto& connection = m_connections.last();
            connection.socket->on_ready_to_read = [this, connection_index] {
                on_ready_to_read(connection_index);
            };
        };
    }

    URL::URL url_for_path(StringView path) const
    {
        return URL::Parser::basic_parse(ByteString::formatted("http://127.0.0.1:{}{}", *m_server->local_port(), path)).release_value();
    }

private:
    struct Connection {
        explicit Connection(NonnullOwnPtr<Core::TCPSocket> socket)
            : socket(move(socket))
        {
        }

        NonnullOwnPtr<Core::TCPSocket> socket;
        ByteBuffer request;
    };

    void on_ready_to_read(size_t connection_index)
    {
        auto& connection = m_connections[connection_index];

        auto buffer = MUST(ByteBuffer::create_uninitialized(4096));
        auto bytes = MUST(connection.socket->read_some(buffer));
        if (bytes.is_empty()) {
            connection.socket->on_ready_to_read = nullptr;
            return;
        }

        MUST(connection.request.try_append(bytes));
        if (!StringView { connection.request }.contains("\r\n\r\n"sv))
            return;

        connection.socket->on_ready_to_read = nullptr;
        MUST(connection.socket->set_blocking(true));

        auto body = "hello"sv;
        auto response = ByteString::formatted(
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/plain\r\n"
            "Content-Length: {}\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n"
            "\r\n"
            "{}",
            body.length(), body);
        MUST(connection.socket->write_until_depleted(response.bytes()));
        connection.socket->close();
    }

    RefPtr<Core::TCPServer> m_server;
    Vector<Connection> m_connections;
};

struct TestServer {
    Core::EventLoop event_loop;
    RequestServer::ConnectionFromClient::ConnectionMap connections;
    RequestServer::ConnectionFromClient::RequestTransferLeaseMap request_transfer_leases;
};

struct FinishedRequest {
    Requests::RequestTimingInfo timing_info;
    Optional<Requests::NetworkError> network_error;
    // Wall-clock time from starting the request until RequestServer reported it finished.
    AK::Duration elapsed;
};

class TestConnection {
public:
    explicit TestConnection(TestServer& server)
        : m_server(server)
    {
        static bool libcurl_initialized = [] {
            MUST(RequestServer::initialize_libcurl());
            return true;
        }();
        (void)libcurl_initialized;

        auto pair = MUST(IPC::Transport::create_paired());
        m_remote_transport = MUST(pair.remote_handle.create_transport());
        m_connection = RequestServer::ConnectionFromClient::construct(
            move(pair.local), RequestServer::IsPrivate::No, RequestServer::SiteBinding::Unrestricted,
            m_server.connections, m_server.request_transfer_leases, Optional<HTTP::DiskCache&> {});
        RequestServerTest::install_allow_privacy_policy();
    }

    ~TestConnection()
    {
        if (m_connection->is_open())
            m_connection->shutdown();
    }

    Optional<FinishedRequest> fetch(u64 request_id, URL::URL url, AK::Duration budget)
    {
        auto started_at = MonotonicTime::now();
        m_started_at.set(request_id, started_at);

        auto message = make<Messages::RequestServer::StartRequest>(request_id, ByteString { "GET" }, move(url), Vector<HTTP::Header> {}, ByteBuffer {}, HTTP::CacheMode::Default, Optional<HTTP::NetworkIsolationKey> {}, HTTP::Cookie::IncludeCredentials::No, false, Optional<u32> {}, false, 0, HTTP::Cookie::SameSiteContext {}, Requests::ExtensionRequestCheck::NotApplicable);
        auto response = MUST(static_cast<RequestServerEndpoint::Stub&>(*m_connection).handle(move(message)));
        VERIFY(!response);

        auto deadline = started_at + budget;
        while (MonotonicTime::now() < deadline) {
            m_server.event_loop.pump(Core::EventLoop::WaitMode::PollForEvents);
            drain_client_messages();

            if (auto finished = m_finished_requests.get(request_id); finished.has_value())
                return *finished;
        }
        return {};
    }

private:
    void drain_client_messages()
    {
        (void)m_remote_transport->read_as_many_messages_as_possible_without_blocking([&](auto&& raw_message) {
            auto message = MUST(RequestClientEndpoint::decode_message(raw_message.bytes.bytes(), raw_message.attachments));

            if (message->message_id() == Messages::RequestClient::RequestStarted::static_message_id()) {
                auto& started = static_cast<Messages::RequestClient::RequestStarted&>(*message);
                auto response_socket = MUST(Core::LocalSocket::adopt_fd(started.fd().take_fd()));
                response_socket->set_notifications_enabled(false);
                m_response_sockets.set(started.request_id(), move(response_socket));
            }

            if (message->message_id() == Messages::RequestClient::ResponseConnectionInfoAvailable::static_message_id()) {
                auto& available = static_cast<Messages::RequestClient::ResponseConnectionInfoAvailable&>(*message);
                // NB: The connection is reported before the headers it describes.
                EXPECT(!m_requests_with_headers.contains(available.request_id()));
                m_connection_infos.set(available.request_id(), available.info());
            }

            if (message->message_id() == Messages::RequestClient::HeadersBecameAvailable::static_message_id()) {
                auto& headers = static_cast<Messages::RequestClient::HeadersBecameAvailable&>(*message);
                m_requests_with_headers.set(headers.request_id());
            }

            if (message->message_id() == Messages::RequestClient::RequestFinished::static_message_id()) {
                auto& finished = static_cast<Messages::RequestClient::RequestFinished&>(*message);
                m_finished_requests.set(finished.request_id(), FinishedRequest { finished.timing_info(), finished.network_error(), MonotonicTime::now() - m_started_at.get(finished.request_id()).value() });
            }
        });

        auto buffer = MUST(ByteBuffer::create_uninitialized(4 * KiB));
        for (auto& response_socket : m_response_sockets)
            (void)response_socket.value->read_some(buffer);
    }

    TestServer& m_server;
    OwnPtr<IPC::Transport> m_remote_transport;
    RefPtr<RequestServer::ConnectionFromClient> m_connection;
    HashMap<u64, NonnullOwnPtr<Core::LocalSocket>> m_response_sockets;
    HashMap<u64, MonotonicTime> m_started_at;
    HashMap<u64, FinishedRequest> m_finished_requests;
    HashMap<u64, Requests::ResponseConnectionInfo> m_connection_infos;
    HashTable<u64> m_requests_with_headers;

public:
    Optional<Requests::ResponseConnectionInfo> connection_info(u64 request_id) const { return m_connection_infos.get(request_id).copy(); }
    bool received_headers(u64 request_id) const { return m_requests_with_headers.contains(request_id); }
};

}

TEST_CASE(request_timing_info_rejects_invalid_alpn_version)
{
    Requests::RequestTimingInfo timing_info;
    timing_info.http_version_alpn_identifier = static_cast<Requests::ALPNHttpVersion>(static_cast<u32>(Requests::ALPNHttpVersion::Http3) + 1);

    IPC::MessageBuffer message_buffer;
    IPC::Encoder encoder { message_buffer };
    MUST(encoder.encode(timing_info));
    FixedMemoryStream stream { message_buffer.data().span() };
    Queue<IPC::Attachment> attachments;
    IPC::Decoder decoder { stream, attachments };

    EXPECT(decoder.decode<Requests::RequestTimingInfo>().is_error());
}

// Every timing phase is an offset from the start of the transfer, so they must be ordered and none may exceed the
// wall-clock time the request took.
TEST_CASE(timing_phases_are_ordered_and_bounded_by_the_request_duration)
{
    TestServer server;
    TestConnection connection { server };
    HTTPServer http_server;

    auto finished = connection.fetch(1, http_server.url_for_path("/resource"sv), AK::Duration::from_seconds(10));
    EXPECT(finished.has_value());
    if (!finished.has_value())
        return;
    EXPECT(!finished->network_error.has_value());

    auto const& timing = finished->timing_info;
    EXPECT(timing.domain_lookup_start_microseconds >= 0);
    EXPECT(timing.domain_lookup_end_microseconds >= timing.domain_lookup_start_microseconds);
    EXPECT_EQ(timing.connect_start_microseconds, timing.domain_lookup_end_microseconds);
    EXPECT(timing.connect_end_microseconds >= timing.connect_start_microseconds);
    EXPECT(timing.request_start_microseconds >= timing.connect_end_microseconds);
    EXPECT(timing.response_start_microseconds >= timing.request_start_microseconds);
    EXPECT(timing.response_end_microseconds >= timing.response_start_microseconds);
    EXPECT(timing.response_end_microseconds > 0);
    EXPECT(timing.response_end_microseconds <= finished->elapsed.to_microseconds());

    EXPECT_EQ(timing.encoded_body_size, 5);
    EXPECT_EQ(timing.http_version_alpn_identifier, Requests::ALPNHttpVersion::Http1_1);
}

// Without a TLS handshake there is no secure connection start, rather than one coinciding with the TCP connection.
TEST_CASE(plain_http_has_no_secure_connection_start)
{
    TestServer server;
    TestConnection connection { server };
    HTTPServer http_server;

    auto finished = connection.fetch(1, http_server.url_for_path("/resource"sv), AK::Duration::from_seconds(10));
    EXPECT(finished.has_value());
    if (!finished.has_value())
        return;

    EXPECT_EQ(finished->timing_info.secure_connect_start_microseconds, 0);
}

// RequestServer reads a response's connection only while the browser asks for it, so with Nerd Mode off it sends none.
TEST_CASE(connection_details_are_not_reported_unless_enabled)
{
    TestServer server;
    TestConnection connection { server };
    HTTPServer http_server;

    RequestServer::Request::set_connection_details_enabled(false);
    auto finished = connection.fetch(1, http_server.url_for_path("/resource"sv), AK::Duration::from_seconds(10));
    EXPECT(finished.has_value());
    EXPECT(connection.received_headers(1));
    EXPECT(!connection.connection_info(1).has_value());
}

// A plain HTTP connection reports the HTTP version it spoke, and no TLS session at all rather than an empty one.
TEST_CASE(plain_http_connection_details_have_no_tls_session)
{
    TestServer server;
    TestConnection connection { server };
    HTTPServer http_server;

    RequestServer::Request::set_connection_details_enabled(true);
    auto finished = connection.fetch(1, http_server.url_for_path("/resource"sv), AK::Duration::from_seconds(10));
    RequestServer::Request::set_connection_details_enabled(false);
    EXPECT(finished.has_value());

    auto info = connection.connection_info(1);
    EXPECT(info.has_value());
    if (!info.has_value())
        return;
    EXPECT_EQ(info->http_version, Requests::ALPNHttpVersion::Http1_1);
    EXPECT(!info->tls_version.has_value());
    EXPECT(!info->tls_cipher_suite.has_value());
}

// The TLS session libcurl reports is read only through the OpenSSL backend, only when curl uses the very OpenSSL
// RequestServer links, and only when it has session internals at all.
TEST_CASE(tls_session_is_read_only_from_a_compatible_backend)
{
    int session = 0;
    EXPECT(RequestServer::can_read_tls_session(CURLSSLBACKEND_OPENSSL, &session, true));
    EXPECT(!RequestServer::can_read_tls_session(CURLSSLBACKEND_OPENSSL, nullptr, true));
    EXPECT(!RequestServer::can_read_tls_session(CURLSSLBACKEND_OPENSSL, &session, false));
    EXPECT(!RequestServer::can_read_tls_session(CURLSSLBACKEND_NONE, &session, true));
    EXPECT(!RequestServer::can_read_tls_session(CURLSSLBACKEND_GNUTLS, &session, true));
    EXPECT(!RequestServer::can_read_tls_session(CURLSSLBACKEND_MBEDTLS, &session, true));
}

TEST_CASE(tls_names_omit_what_the_library_did_not_name)
{
    EXPECT_EQ(RequestServer::tls_name_from_library("TLSv1.3"), "TLSv1.3"_string);
    EXPECT_EQ(RequestServer::tls_name_from_library("TLS_AES_256_GCM_SHA384"), "TLS_AES_256_GCM_SHA384"_string);
    EXPECT(!RequestServer::tls_name_from_library(nullptr).has_value());
    EXPECT(!RequestServer::tls_name_from_library("").has_value());
    EXPECT(!RequestServer::tls_name_from_library("unknown").has_value());
    EXPECT(!RequestServer::tls_name_from_library("(NONE)").has_value());
    auto too_long = ByteString::repeated('A', Requests::ResponseConnectionInfo::maximum_tls_name_bytes + 1);
    EXPECT(!RequestServer::tls_name_from_library(too_long.characters()).has_value());
}

// A handle without a transfer has no TLS session to read.
TEST_CASE(no_tls_session_without_a_transfer)
{
    MUST(RequestServer::initialize_libcurl());
    auto* handle = curl_easy_init();
    VERIFY(handle);
    EXPECT(!RequestServer::read_tls_session_names(handle).has_value());
    curl_easy_cleanup(handle);
    EXPECT(!RequestServer::read_tls_session_names(nullptr).has_value());
}

// The connection details that cross IPC are checked when decoded.
TEST_CASE(response_connection_info_rejects_invalid_values)
{
    auto round_trip = [](Requests::ResponseConnectionInfo const& info) {
        IPC::MessageBuffer message_buffer;
        IPC::Encoder encoder { message_buffer };
        MUST(encoder.encode(info));
        FixedMemoryStream stream { message_buffer.data().span() };
        Queue<IPC::Attachment> attachments;
        IPC::Decoder decoder { stream, attachments };
        return decoder.decode<Requests::ResponseConnectionInfo>();
    };

    Requests::ResponseConnectionInfo valid { .http_version = Requests::ALPNHttpVersion::Http2_TLS, .tls_version = "TLSv1.3"_string, .tls_cipher_suite = "TLS_AES_128_GCM_SHA256"_string };
    auto decoded = round_trip(valid);
    EXPECT(!decoded.is_error());
    if (!decoded.is_error())
        EXPECT(decoded.value() == valid);

    Requests::ResponseConnectionInfo empty_name { .http_version = Requests::ALPNHttpVersion::Http1_1, .tls_version = String {}, .tls_cipher_suite = {} };
    EXPECT(round_trip(empty_name).is_error());

    Requests::ResponseConnectionInfo long_name { .http_version = Requests::ALPNHttpVersion::Http1_1, .tls_version = MUST(String::repeated('A', Requests::ResponseConnectionInfo::maximum_tls_name_bytes + 1)), .tls_cipher_suite = {} };
    EXPECT(round_trip(long_name).is_error());

    Requests::ResponseConnectionInfo bad_version;
    bad_version.http_version = static_cast<Requests::ALPNHttpVersion>(static_cast<u32>(Requests::ALPNHttpVersion::Http3) + 1);
    EXPECT(round_trip(bad_version).is_error());
}
