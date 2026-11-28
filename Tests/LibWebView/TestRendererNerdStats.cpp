/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "HeadlessTest.h"
#include <AK/LexicalPath.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Timer.h>
#include <LibGfx/SystemTheme.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebView/Application.h>
#include <LibWebView/CanonicalTraversable.h>
#include <LibWebView/HeadlessWebView.h>
#include <LibWebView/Utilities.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebContentPage.h>

// Nerd Mode's renderer and compositor figures of a real page (NerdMode.md §4.3): a page counts and samples only while
// the browser asks and the page is visible, a sample names its document and collection, and the browser keeps only a
// current one. The compositor summarizes the frames of a visible view at most twice a second.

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

bool spin_until(Function<bool()> condition, AK::Duration budget = AK::Duration::from_seconds(20))
{
    bool timed_out = false;
    auto timer = Core::Timer::create_single_shot(budget, [&] { timed_out = true; });
    timer->start();
    Core::EventLoop::current().spin_until([&] { return timed_out || condition(); });
    timer->stop();
    return condition();
}

void spin_for(AK::Duration duration)
{
    bool done = false;
    auto timer = Core::Timer::create_single_shot(duration, [&] { done = true; });
    timer->start();
    Core::EventLoop::current().spin_until([&] { return done; });
}

// Five elements in the body, two style sheets and one same-origin frame, in standards mode.
constexpr auto PAGE = "data:text/html;charset=utf-8,<!DOCTYPE html><title>stats</title><style>p{color:red}</style>"
                      "<style>b{color:blue}</style><p>one</p><p>two</p><b>three</b><div></div><iframe srcdoc='x'></iframe>"sv;

}

TEST_CASE(renderer_nerd_stats)
{
    Test::HeadlessTestEnvironment environment { "TestRendererNerdStats"sv, 120 };
    auto app = TRY_OR_FAIL(environment.create_application<TestApplication>());

    auto theme_path = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
    auto theme = TRY_OR_FAIL(Gfx::load_system_theme(theme_path.string()));
    auto view = WebView::HeadlessWebView::create(theme, { 800, 600 });

    size_t loads_finished = 0;
    view->on_load_finish = [&](auto const&) { ++loads_finished; };
    VERIFY(spin_until([&] { return loads_finished >= 1; }));

    view->load_from_browser_ui(URL::Parser::basic_parse(PAGE).release_value());
    VERIFY(spin_until([&] { return loads_finished >= 2; }));

    size_t samples_received = 0;
    view->on_renderer_nerd_stats = [&](auto const&, auto const&) { ++samples_received; };

    // Nothing is sampled or kept until the browser asks.
    spin_for(AK::Duration::from_milliseconds(300));
    EXPECT(!view->latest_renderer_nerd_stats().has_value());
    EXPECT_EQ(samples_received, 0u);

    // A new collection on a visible page is sampled at once, not a second later.
    auto asked_at = MonotonicTime::now();
    view->set_nerd_stats_demand(WebView::NerdStatsDemand::Renderer, 1);
    EXPECT(spin_until([&] { return view->latest_renderer_nerd_stats().has_value(); }));
    EXPECT(MonotonicTime::now() - asked_at < AK::Duration::from_milliseconds(950));

    auto sample = view->latest_renderer_nerd_stats();
    VERIFY(sample.has_value());
    auto const& stats = sample->stats;
    EXPECT_EQ(sample->source.generation, 1u);
    EXPECT_EQ(sample->source.document_id, view->traversable().active_document().id());
    // html, head, title, two styles, body, three paragraphs and text, a div and an iframe: the exact count depends on
    // whitespace, so only the elements are pinned.
    EXPECT_EQ(stats.dom_element_count, 11u);
    EXPECT(stats.dom_node_count > stats.dom_element_count);
    EXPECT_EQ(stats.stylesheet_count, 2u);
    EXPECT_EQ(stats.iframe_count, 1u);
    EXPECT_EQ(stats.quirks_mode, "Standards"sv);
    EXPECT_EQ(stats.content_type, "text/html"sv);
    EXPECT_EQ(stats.character_encoding, "UTF-8"sv);
    EXPECT_EQ(stats.viewport_css_size, Gfx::IntSize(800, 600));
    EXPECT(stats.gc_threshold_bytes > 0);
    EXPECT(!stats.is_partial);

    // The page goes on sampling about once a second while it is shown.
    auto before = samples_received;
    spin_for(AK::Duration::from_milliseconds(1300));
    EXPECT(samples_received >= before + 1);
    EXPECT(samples_received <= before + 3);

    // A hidden page is never woken for a sample, and showing it again samples it at once.
    view->set_system_visibility_state(Web::HTML::VisibilityState::Hidden);
    spin_for(AK::Duration::from_milliseconds(300));
    auto while_hidden = samples_received;
    spin_for(AK::Duration::from_milliseconds(1300));
    EXPECT_EQ(samples_received, while_hidden);
    auto shown_at = MonotonicTime::now();
    view->set_system_visibility_state(Web::HTML::VisibilityState::Visible);
    EXPECT(spin_until([&] { return samples_received > while_hidden; }));
    EXPECT(MonotonicTime::now() - shown_at < AK::Duration::from_milliseconds(950));

    // A sample of another document or of an older collection is dropped.
    auto& stub = static_cast<WebContentClientStub&>(view->page().client());
    auto page_id = view->page().id();
    auto current = view->latest_renderer_nerd_stats()->source;
    auto forged = view->latest_renderer_nerd_stats()->stats;
    forged.dom_element_count = 1'000'000;
    auto is_kept = [&](WebView::NerdStatsSource const& source) {
        stub.did_update_renderer_nerd_stats(page_id, source, forged);
        auto kept = view->latest_renderer_nerd_stats();
        return kept.has_value() && kept->stats.dom_element_count == forged.dom_element_count;
    };
    auto other_document = current;
    other_document.document_id = Web::HTML::CrossProcessId { .namespace_id = NumericLimits<u64>::max(), .local_id = NumericLimits<u64>::max() };
    EXPECT(!is_kept(other_document));
    auto older_collection = current;
    older_collection.generation = 0;
    EXPECT(!is_kept(older_collection));

    // Turning collection off lets go of what was kept and stops the samples; one queued before a new collection is
    // dropped, and the new collection is sampled at once.
    view->set_nerd_stats_demand(WebView::NerdStatsDemand::None, 0);
    EXPECT(!view->latest_renderer_nerd_stats().has_value());
    spin_for(AK::Duration::from_milliseconds(300));
    auto after_off = samples_received;
    spin_for(AK::Duration::from_milliseconds(1300));
    EXPECT_EQ(samples_received, after_off);
    EXPECT(!view->latest_renderer_nerd_stats().has_value());

    view->set_nerd_stats_demand(WebView::NerdStatsDemand::Renderer, 2);
    EXPECT(!is_kept(current));
    EXPECT(spin_until([&] {
        auto resumed = view->latest_renderer_nerd_stats();
        return resumed.has_value() && resumed->source.generation == 2;
    }));

    // A new document is described under its own ID, and the old document's figures are not kept for it.
    auto first_document = view->traversable().active_document().id();
    view->load_from_browser_ui(URL::Parser::basic_parse("data:text/html,<!DOCTYPE html><title>next</title><p>only</p>"sv).release_value());
    EXPECT(spin_until([&] {
        auto next = view->latest_renderer_nerd_stats();
        return next.has_value() && next->source.document_id != first_document && next->stats.iframe_count == 0;
    }));
    auto next = view->latest_renderer_nerd_stats();
    VERIFY(next.has_value());
    EXPECT_EQ(next->source.document_id, view->traversable().active_document().id());
    EXPECT_EQ(next->stats.stylesheet_count, 0u);
    EXPECT(!is_kept(current));

    view->set_nerd_stats_demand(WebView::NerdStatsDemand::None, 0);
}

TEST_CASE(compositor_frame_stats)
{
    Test::HeadlessTestEnvironment environment { "TestCompositorFrameStats"sv, 120 };
    auto app = TRY_OR_FAIL(environment.create_application<TestApplication>());

    auto theme_path = LexicalPath::join(WebView::s_ladybird_resource_root, "themes"sv, "Default.ini"sv);
    auto theme = TRY_OR_FAIL(Gfx::load_system_theme(theme_path.string()));
    auto view = WebView::HeadlessWebView::create(theme, { 800, 600 });

    size_t loads_finished = 0;
    view->on_load_finish = [&](auto const&) { ++loads_finished; };
    VERIFY(spin_until([&] { return loads_finished >= 1; }));

    // A page that presents a new frame on every tick.
    view->load_from_browser_ui(URL::Parser::basic_parse("data:text/html,<!DOCTYPE html><style>@keyframes m{from{transform:translateX(0)}to{transform:translateX(300px)}}"
                                                        "div{width:50px;height:50px;background:red;animation:m 1s linear infinite alternate}</style><div></div>"sv)
            .release_value());
    VERIFY(spin_until([&] { return loads_finished >= 2; }));

    Vector<MonotonicTime> received;
    view->on_compositor_frame_stats = [&](auto const&, auto const&) { received.append(MonotonicTime::now()); };

    spin_for(AK::Duration::from_milliseconds(300));
    EXPECT(received.is_empty());
    EXPECT(!view->latest_compositor_frame_stats().has_value());

    view->set_nerd_stats_demand(WebView::NerdStatsDemand::Compositor, 1);
    EXPECT(spin_until([&] { return view->latest_compositor_frame_stats().has_value(); }));
    auto sample = view->latest_compositor_frame_stats();
    VERIFY(sample.has_value());
    EXPECT_EQ(sample->source.generation, 1u);
    EXPECT_EQ(sample->source.document_id, view->traversable().active_document().id());
    EXPECT(sample->stats.layer_count >= 1);
    EXPECT(sample->stats.tiles_rastered_total >= sample->stats.tiles_rastered_last_frame);
    EXPECT(sample->stats.p95_frame_time_microseconds >= 1 || sample->stats.last_frame_time_microseconds == 0);

    // No more than two summaries a second, however many frames the page presents.
    received.clear();
    spin_for(AK::Duration::from_milliseconds(2000));
    EXPECT(received.size() >= 1);
    EXPECT(received.size() <= 5);

    // A hidden view gets none.
    view->set_system_visibility_state(Web::HTML::VisibilityState::Hidden);
    spin_for(AK::Duration::from_milliseconds(600));
    received.clear();
    spin_for(AK::Duration::from_milliseconds(1100));
    EXPECT(received.is_empty());
    view->set_system_visibility_state(Web::HTML::VisibilityState::Visible);
    EXPECT(spin_until([&] { return !received.is_empty(); }));

    // Turning collection off lets go of what was kept and stops the summaries.
    view->set_nerd_stats_demand(WebView::NerdStatsDemand::None, 0);
    EXPECT(!view->latest_compositor_frame_stats().has_value());
    spin_for(AK::Duration::from_milliseconds(600));
    received.clear();
    spin_for(AK::Duration::from_milliseconds(1100));
    EXPECT(received.is_empty());
    EXPECT(!view->latest_compositor_frame_stats().has_value());
}
