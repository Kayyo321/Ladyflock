/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "HeadlessTest.h"
#include <AK/LexicalPath.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Socket.h>
#include <LibCore/TCPServer.h>
#include <LibCore/Timer.h>
#include <LibGfx/SystemTheme.h>
#include <LibRequests/RequestTimingInfo.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebView/Application.h>
#include <LibWebView/CanonicalTraversable.h>
#include <LibWebView/HeadlessWebView.h>
#include <LibWebView/Utilities.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebContentPage.h>

// Nerd Mode's navigation statistics of a real page load: the renderer counts the page's requests and sends a sample
// for its document and collection, which the browser keeps only while both are current (NerdMode.md §4.2).

namespace {

class TestApplication : public Test::HeadlessApplication {
    WEB_VIEW_APPLICATION(TestApplication)

public:
    explicit TestApplication(Optional<ByteString> ladybird_binary_path)
        : Test::HeadlessApplication(move(ladybird_binary_path))
    {
    }

    virtual void create_platform_options(WebView::BrowserOptions& browser_options, WebView::RequestServerOptions&, WebView::WebContentOptions& web_content_options) override
    {
        browser_options.headless_mode = WebView::HeadlessMode::Test;
        browser_options.disable_sql_database = WebView::DisableSQLDatabase::Yes;
        web_content_options.is_test_mode = WebView::IsTestMode::No;
    }
};

// Serves a page with one image that does not exist.
class PageServer {
public:
    PageServer()
    {
        m_server = MUST(Core::TCPServer::try_create());
        MUST(m_server->listen(IPv4Address { 127, 0, 0, 1 }, 0));
        m_server->on_ready_to_accept = [this] {
            auto socket = MUST(m_server->accept());
            MUST(socket->set_blocking(false));
            auto index = m_connections.size();
            m_connections.append(Connection { move(socket), {} });
            m_connections.last().socket->on_ready_to_read = [this, index] { read_request(index); };
        };
    }

    URL::URL url_for_path(StringView path) const
    {
        return URL::Parser::basic_parse(ByteString::formatted("http://127.0.0.1:{}{}", *m_server->local_port(), path)).release_value();
    }

private:
    struct Connection {
        NonnullOwnPtr<Core::TCPSocket> socket;
        ByteBuffer request;
    };

    void read_request(size_t index)
    {
        auto& connection = m_connections[index];
        auto buffer = MUST(ByteBuffer::create_uninitialized(4096));
        auto bytes = connection.socket->read_some(buffer);
        if (bytes.is_error() || bytes.value().is_empty()) {
            connection.socket->on_ready_to_read = nullptr;
            return;
        }
        MUST(connection.request.try_append(bytes.value()));
        StringView request { connection.request };
        if (!request.contains("\r\n\r\n"sv))
            return;
        connection.socket->on_ready_to_read = nullptr;
        MUST(connection.socket->set_blocking(true));

        auto is_page = request.starts_with("GET / "sv);
        auto status = is_page ? "200 OK"sv : "404 Not Found"sv;
        auto content_type = is_page ? "text/html"sv : "text/plain"sv;
        auto body = is_page ? "<!DOCTYPE html><title>stats</title><link rel=\"icon\" href=\"data:,\"><img src=\"/missing.png\">"sv : "missing"sv;
        auto response = ByteString::formatted(
            "HTTP/1.1 {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n{}",
            status, content_type, body.length(), body);
        MUST(connection.socket->write_until_depleted(response.bytes()));
        connection.socket->close();
    }

    RefPtr<Core::TCPServer> m_server;
    Vector<Connection> m_connections;
};

bool spin_until(Function<bool()> condition, AK::Duration budget = AK::Duration::from_seconds(20))
{
    bool timed_out = false;
    auto timer = Core::Timer::create_single_shot(budget, [&] { timed_out = true; });
    timer->start();
    Core::EventLoop::current().spin_until([&] { return timed_out || condition(); });
    timer->stop();
    return condition();
}

}

TEST_CASE(navigation_stats)
{
    Test::HeadlessTestEnvironment environment { "TestNavigationStats"sv, 120 };
    auto app = TRY_OR_FAIL(environment.create_application<TestApplication>());

    auto theme_path = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
    auto theme = TRY_OR_FAIL(Gfx::load_system_theme(theme_path.string()));
    auto view = WebView::HeadlessWebView::create(theme, { 800, 600 });

    size_t loads_finished = 0;
    view->on_load_finish = [&](auto const&) { ++loads_finished; };
    VERIFY(spin_until([&] { return loads_finished >= 1; }));

    // Nothing is collected or kept until the browser asks.
    EXPECT(!view->latest_navigation_stats().has_value());

    view->set_nerd_stats_demand(WebView::NerdStatsDemand::Navigation, 1);

    PageServer server;
    auto page_url = server.url_for_path("/"sv);
    view->load_from_browser_ui(page_url);

    // The sample sent after the load event counts the page and its failed image.
    auto is_complete = [&] {
        auto sample = view->latest_navigation_stats();
        return sample.has_value() && sample->stats.load_event_ms.has_value() && sample->stats.total_requests >= 2
            && sample->stats.failed_requests >= 1 && sample->stats.document_timing.has_value();
    };
    EXPECT(spin_until([&] { return is_complete(); }));
    auto sample = view->latest_navigation_stats();
    VERIFY(sample.has_value());
    auto const& stats = sample->stats;
    EXPECT_EQ(sample->source.generation, 1u);
    EXPECT_EQ(sample->source.document_id, view->traversable().active_document().id());
    EXPECT_EQ(stats.http_status_code, 200u);
    EXPECT(stats.cache_state == Requests::CacheState::NotCached);
    EXPECT_EQ(stats.http_protocol, "http/1.1"sv);
    // A plain HTTP connection has no TLS session to report.
    EXPECT(!stats.tls_version.has_value());
    EXPECT(!stats.tls_cipher_suite.has_value());
    // The page and its image, which was a 404. Its icon is a data: URL, which no RequestServer request fetches.
    EXPECT_EQ(stats.total_requests, 2u);
    EXPECT_EQ(stats.failed_requests, 1u);
    EXPECT_EQ(stats.cached_requests, 0u);
    EXPECT(stats.encoded_body_bytes > 0);
    EXPECT(stats.dom_content_loaded_ms.has_value());
    EXPECT(*stats.dom_content_loaded_ms <= *stats.load_event_ms);
    EXPECT_EQ(stats.dns_mode, "System"sv);
    // The renderer counted from before the page's first request.
    EXPECT(!stats.is_partial);
    auto phases = Requests::derive_request_timing_phases(*stats.document_timing);
    EXPECT(phases.waiting_microseconds.has_value());
    EXPECT(!phases.tls_microseconds.has_value());

    auto& stub = static_cast<WebContentClientStub&>(view->page().client());
    auto page_id = view->page().id();
    auto current = sample->source;

    auto forged = stats;
    forged.total_requests = 1'000;
    auto is_kept = [&](WebView::NerdStatsSource const& source, WebView::TabNavigationStats const& sent) {
        stub.did_update_navigation_stats(page_id, source, sent);
        auto kept = view->latest_navigation_stats();
        return kept.has_value() && kept->stats.total_requests == sent.total_requests;
    };

    // A sample of another document, of another navigable, or of an older collection is dropped.
    auto other_document = current;
    other_document.document_id = Web::HTML::CrossProcessId { .namespace_id = NumericLimits<u64>::max(), .local_id = NumericLimits<u64>::max() };
    EXPECT(!is_kept(other_document, forged));
    auto other_navigable = current;
    other_navigable.navigable_id = other_document.document_id;
    EXPECT(!is_kept(other_navigable, forged));
    auto older_collection = current;
    older_collection.generation = 0;
    EXPECT(!is_kept(older_collection, forged));

    // So is one whose counts contradict each other, or that names an unknown protocol.
    auto contradictory = forged;
    contradictory.failed_requests = forged.total_requests + 1;
    EXPECT(!is_kept(current, contradictory));
    auto unknown_protocol = forged;
    unknown_protocol.http_protocol = "spdy/3"_string;
    EXPECT(!is_kept(current, unknown_protocol));

    // The browser states its own DNS mode, whatever the renderer claims.
    auto claimed_dns = forged;
    claimed_dns.dns_mode = "TLS"_string;
    EXPECT(is_kept(current, claimed_dns));
    EXPECT_EQ(view->latest_navigation_stats()->stats.dns_mode, "System"sv);

    // Turning collection off lets go of what was kept, and a sample queued before it is turned on again is dropped.
    view->set_nerd_stats_demand(WebView::NerdStatsDemand::None, 0);
    EXPECT(!view->latest_navigation_stats().has_value());
    view->set_nerd_stats_demand(WebView::NerdStatsDemand::Navigation, 2);
    EXPECT(!is_kept(current, forged));

    // A collection started after the page loaded counts what it can, and says it is partial.
    EXPECT(spin_until([&] {
        auto resumed = view->latest_navigation_stats();
        return resumed.has_value() && resumed->source.generation == 2;
    }));
    auto resumed = view->latest_navigation_stats();
    VERIFY(resumed.has_value());
    EXPECT(resumed->stats.is_partial);
    EXPECT_EQ(resumed->stats.http_status_code, 200u);

    view->set_nerd_stats_demand(WebView::NerdStatsDemand::None, 0);
}

// Turning Nerd Mode on shows what it can of a page that loaded while it was off, without a reload (NerdMode.md §1,
// rule 1): the main response's status, protocol and timing, with the requests counted from then on marked partial.
TEST_CASE(navigation_stats_of_a_page_loaded_before_collection_started)
{
    Test::HeadlessTestEnvironment environment { "TestNavigationStatsLoadedBefore"sv, 120 };
    auto app = TRY_OR_FAIL(environment.create_application<TestApplication>());

    auto theme_path = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
    auto theme = TRY_OR_FAIL(Gfx::load_system_theme(theme_path.string()));
    auto view = WebView::HeadlessWebView::create(theme, { 800, 600 });

    size_t loads_finished = 0;
    view->on_load_finish = [&](auto const&) { ++loads_finished; };
    VERIFY(spin_until([&] { return loads_finished >= 1; }));

    PageServer server;
    view->load_from_browser_ui(server.url_for_path("/"sv));
    EXPECT(spin_until([&] { return loads_finished >= 2; }));
    EXPECT(!view->latest_navigation_stats().has_value());

    view->set_nerd_stats_demand(WebView::NerdStatsDemand::Navigation, 1);
    EXPECT(spin_until([&] {
        auto sample = view->latest_navigation_stats();
        return sample.has_value() && sample->stats.document_timing.has_value();
    }));
    auto sample = view->latest_navigation_stats();
    VERIFY(sample.has_value());
    EXPECT_EQ(sample->source.document_id, view->traversable().active_document().id());
    EXPECT(sample->stats.is_partial);
    EXPECT_EQ(sample->stats.http_status_code, 200u);
    EXPECT_EQ(sample->stats.http_protocol, "http/1.1"sv);
    EXPECT(sample->stats.cache_state == Requests::CacheState::NotCached);
    EXPECT(sample->stats.encoded_body_bytes > 0);

    view->set_nerd_stats_demand(WebView::NerdStatsDemand::None, 0);
}
