/*
 * Copyright (c) 2026-present, the Ladyflock developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <LibTest/TestCase.h>
#include <UI/Qt/DashboardPage.h>

using namespace Ladybird;

// What about:dashboard's Nerd Mode payload carries in each scope (NerdMode.md §5.11, rule 5, §4.1).

static TabNerdSnapshot loaded_tab()
{
    TabNerdSnapshot snapshot;
    snapshot.title = "Example"_string;
    snapshot.url = "https://example.com/"_string;
    snapshot.scope = NerdScope::from(WebView::IsPrivate::No, ""sv);
    snapshot.lifecycle = NerdTabLifecycle::Loaded;
    snapshot.pid = 41202;
    snapshot.child_id = 7;

    WebView::TabPerformanceStats performance;
    performance.memory_bytes = 64'200'000;
    performance.peak_memory_bytes = 81'000'000;
    performance.cpu_percent = 3.4;
    performance.frames_per_second = 60;
    performance.download_bytes_per_second = 12'400;
    performance.upload_bytes_per_second = 1'100;
    performance.process_count = 3;
    performance.seconds_until_discarded = 302;
    snapshot.performance = performance;
    return snapshot;
}

static WebView::BrowserTelemetrySnapshot browser_summary()
{
    WebView::BrowserTelemetrySnapshot snapshot;
    snapshot.total_memory_bytes = 812'000'000;
    snapshot.total_cpu_percent = 4.2;
    snapshot.total_process_count = 14;
    snapshot.gpu_painting_enabled = true;
    snapshot.http_disk_cache_bytes = 52'000'000;
    snapshot.http_disk_cache_limit_bytes = 1'000'000'000;
    snapshot.by_process_type.append({ .type = WebView::ProcessType::WebContent, .count = 6, .memory_bytes = 500'000'000, .cpu_percent = 3 });
    snapshot.by_process_type.append({ .type = WebView::ProcessType::RequestServer, .count = 1, .memory_bytes = 40'000'000, .cpu_percent = 0.2 });
    return snapshot;
}

TEST_CASE(the_default_identity_is_the_default_scope_whatever_it_is_called)
{
    // NB: The Hub names the default identity "default"; the UI's own scopes leave it empty.
    auto hub_named = DashboardPage::canonical_nerd_scope(NerdScope::from(WebView::IsPrivate::No, "default"sv));
    EXPECT_EQ(hub_named.kind, NerdScopeKind::Default);
    EXPECT(hub_named == NerdScope::from(WebView::IsPrivate::No, ""sv));

    auto work = DashboardPage::canonical_nerd_scope(NerdScope::from(WebView::IsPrivate::No, "work"sv));
    EXPECT_EQ(work.kind, NerdScopeKind::NamedIdentity);
    EXPECT_EQ(work.identity_id, "work"sv);

    // A private window is private whatever identity it names.
    EXPECT_EQ(DashboardPage::canonical_nerd_scope(NerdScope::from(WebView::IsPrivate::Yes, "default"sv)).kind, NerdScopeKind::Private);

    // A tab whose scope is not known stays unknown, and so is never shown.
    EXPECT(!DashboardPage::canonical_nerd_scope(Optional<NerdScope> {}).has_value());
}

TEST_CASE(rows_match_the_complete_canonical_scope)
{
    auto board = DashboardPage::canonical_nerd_scope(NerdScope::from(WebView::IsPrivate::No, "default"sv));
    auto default_tab = DashboardPage::canonical_nerd_scope(Optional<NerdScope> { NerdScope::from(WebView::IsPrivate::No, "default"sv) });
    auto work_tab = DashboardPage::canonical_nerd_scope(Optional<NerdScope> { NerdScope::from(WebView::IsPrivate::No, "work"sv) });
    auto private_tab = DashboardPage::canonical_nerd_scope(Optional<NerdScope> { NerdScope::from(WebView::IsPrivate::Yes, ""sv) });

    EXPECT(nerd_scope_includes(board, default_tab));
    EXPECT(!nerd_scope_includes(board, work_tab));
    EXPECT(!nerd_scope_includes(board, private_tab));
    EXPECT(!nerd_scope_includes(board, {}));

    auto work_board = DashboardPage::canonical_nerd_scope(NerdScope::from(WebView::IsPrivate::No, "work"sv));
    EXPECT(nerd_scope_includes(work_board, work_tab));
    // NB: An empty identity on either side used to match anything. It is the default identity, and only that.
    EXPECT(!nerd_scope_includes(work_board, default_tab));
    EXPECT(!nerd_scope_includes(DashboardPage::canonical_nerd_scope(NerdScope::from(WebView::IsPrivate::Yes, ""sv)), default_tab));
}

TEST_CASE(a_temporary_session_sees_no_more_than_a_named_identity)
{
    auto default_scope = NerdScope::from(WebView::IsPrivate::No, ""sv);
    EXPECT(DashboardPage::nerd_policy_for(default_scope, false).task_manager_links);
    EXPECT(DashboardPage::nerd_policy_for(default_scope, false).disk_cache);

    auto temporary = DashboardPage::nerd_policy_for(default_scope, true);
    EXPECT(!temporary.task_manager_links);
    EXPECT(!temporary.disk_cache);
    EXPECT(temporary.browser_totals);
}

TEST_CASE(the_browser_summary_is_absent_until_one_is_collected)
{
    auto policy = DashboardPage::nerd_policy_for(NerdScope::from(WebView::IsPrivate::No, ""sv), false);
    EXPECT(!DashboardPage::nerd_browser_telemetry_json({}, policy, {}).has_value());
}

TEST_CASE(a_default_board_sees_the_whole_browser_summary)
{
    auto policy = DashboardPage::nerd_policy_for(NerdScope::from(WebView::IsPrivate::No, ""sv), false);
    NerdTabInventory inventory { .total = 5, .loaded = 3, .deferred = 1, .discarded = 1 };
    auto json = DashboardPage::nerd_browser_telemetry_json(browser_summary(), policy, inventory);
    VERIFY(json.has_value());

    EXPECT_EQ(json->get_u64("totalMemoryBytes"sv), 812'000'000u);
    EXPECT_EQ(json->get_string("totalMemoryText"sv), "812 MB"_string);
    EXPECT_EQ(json->get_u64("totalProcessCount"sv), 14u);
    EXPECT_EQ(json->get_bool("gpuPaintingEnabled"sv), true);
    EXPECT_EQ(json->get_u64("httpDiskCacheBytes"sv), 52'000'000u);
    EXPECT_EQ(json->get_bool("taskManagerLinks"sv), true);

    auto types = json->get_array("byProcessType"sv);
    VERIFY(types.has_value());
    EXPECT_EQ(types->size(), 2u);
    EXPECT_EQ(types->at(0).as_object().get_string("type"sv), "WebContent"_string);
    EXPECT_EQ(types->at(0).as_object().get_u64("count"sv), 6u);

    auto tabs = json->get_object("tabs"sv);
    VERIFY(tabs.has_value());
    EXPECT_EQ(tabs->get_u64("total"sv), 5u);
    EXPECT_EQ(tabs->get_u64("loaded"sv), 3u);
    EXPECT_EQ(tabs->get_u64("deferred"sv), 1u);
    EXPECT_EQ(tabs->get_u64("discarded"sv), 1u);
}

TEST_CASE(private_and_named_boards_see_only_counters_that_name_nothing)
{
    for (auto scope : { NerdScope::from(WebView::IsPrivate::Yes, ""sv), NerdScope::from(WebView::IsPrivate::No, "work"sv) }) {
        auto policy = DashboardPage::nerd_policy_for(scope, false);
        auto json = DashboardPage::nerd_browser_telemetry_json(browser_summary(), policy, { .total = 1, .loaded = 1 });
        VERIFY(json.has_value());

        // The totals and the count of each kind of process name nothing.
        EXPECT_EQ(json->get_u64("totalProcessCount"sv), 14u);
        EXPECT(json->get_array("byProcessType"sv).has_value());
        // The disk cache is measured across every identity's cache, and the Task Manager lists every session's tabs.
        EXPECT(!json->has("httpDiskCacheBytes"sv));
        EXPECT(!json->has("httpDiskCacheLimitBytes"sv));
        EXPECT_EQ(json->get_bool("taskManagerLinks"sv), false);
        EXPECT_EQ(json->get_object("tabs"sv)->get_u64("total"sv), 1u);
    }
}

TEST_CASE(an_unmeasured_disk_cache_is_left_out)
{
    auto summary = browser_summary();
    summary.http_disk_cache_bytes.clear();
    auto policy = DashboardPage::nerd_policy_for(NerdScope::from(WebView::IsPrivate::No, ""sv), false);
    auto json = DashboardPage::nerd_browser_telemetry_json(summary, policy, {});
    VERIFY(json.has_value());
    EXPECT(!json->has("httpDiskCacheBytes"sv));
}

TEST_CASE(a_health_row_carries_what_was_measured_and_nothing_else)
{
    auto policy = DashboardPage::nerd_policy_for(NerdScope::from(WebView::IsPrivate::No, ""sv), false);
    auto fields = DashboardPage::nerd_health_fields(loaded_tab(), policy);

    EXPECT_EQ(fields.get_i64("pid"sv), 41202);
    EXPECT_EQ(fields.get_u64("peakMemoryBytes"sv), 81'000'000u);
    EXPECT_EQ(fields.get_string("peakMemoryText"sv), "81 MB"_string);
    EXPECT_EQ(fields.get_string("memoryText"sv), "64 MB"_string);
    EXPECT_EQ(fields.get_u64("downloadBytesPerSecond"sv), 12'400u);
    EXPECT_EQ(fields.get_u64("processCount"sv), 3u);
    EXPECT_EQ(fields.get_i64("discardInSeconds"sv), 302);
    EXPECT_EQ(fields.get_string("pressure"sv), "normal"_string);
    EXPECT_EQ(fields.get_bool("canOpenProcess"sv), true);
    // The page never learns the process's child ID; the link goes by the row's handle.
    EXPECT(!fields.has("childId"sv));

    // A hidden tab samples no renderer and the board asks for no compositor figures of other tabs, so these are left
    // out rather than shown as 0.
    EXPECT(!fields.has("domNodeCount"sv));
    EXPECT(!fields.has("gcLiveBytes"sv));
    EXPECT(!fields.has("layerCount"sv));
}

TEST_CASE(renderer_figures_are_marked_as_from_a_shared_heap)
{
    auto snapshot = loaded_tab();
    WebView::RendererNerdStats renderer;
    renderer.dom_node_count = 12'345;
    renderer.gc_live_cell_bytes = 30'000'000;
    renderer.gc_external_bytes = 4'000'000;
    renderer.is_partial = true;
    snapshot.renderer = renderer;
    Compositing::CompositorFrameStats frames;
    frames.layer_count = 9;
    snapshot.compositor = frames;

    auto policy = DashboardPage::nerd_policy_for(NerdScope::from(WebView::IsPrivate::No, ""sv), false);
    auto fields = DashboardPage::nerd_health_fields(snapshot, policy);
    EXPECT_EQ(fields.get_u64("domNodeCount"sv), 12'345u);
    EXPECT_EQ(fields.get_bool("domIsPartial"sv), true);
    EXPECT_EQ(fields.get_u64("gcLiveBytes"sv), 34'000'000u);
    EXPECT_EQ(fields.get_bool("gcIsShared"sv), true);
    EXPECT_EQ(fields.get_u64("layerCount"sv), 9u);
}

TEST_CASE(process_links_need_the_scope_a_live_renderer_and_its_child_id)
{
    auto default_policy = DashboardPage::nerd_policy_for(NerdScope::from(WebView::IsPrivate::No, ""sv), false);
    auto private_policy = DashboardPage::nerd_policy_for(NerdScope::from(WebView::IsPrivate::Yes, ""sv), false);

    EXPECT_EQ(DashboardPage::nerd_health_fields(loaded_tab(), private_policy).get_bool("canOpenProcess"sv), false);

    auto without_child = loaded_tab();
    without_child.child_id.clear();
    EXPECT_EQ(DashboardPage::nerd_health_fields(without_child, default_policy).get_bool("canOpenProcess"sv), false);

    auto crashed = loaded_tab();
    crashed.renderer_crashed = true;
    EXPECT_EQ(DashboardPage::nerd_health_fields(crashed, default_policy).get_bool("canOpenProcess"sv), false);
}

TEST_CASE(open_tab_pills)
{
    auto live = DashboardPage::nerd_open_tab_fields(loaded_tab());
    EXPECT_EQ(live.get_string("ramText"sv), "64 MB"_string);
    EXPECT_EQ(live.get_i64("pid"sv), 41202);
    EXPECT_EQ(live.get_bool("isDiscarded"sv), false);

    auto shared = loaded_tab();
    shared.performance->other_tabs_sharing_processes = 2;
    auto shared_fields = DashboardPage::nerd_open_tab_fields(shared);
    EXPECT_EQ(shared_fields.get_string("ramText"sv), "64 MB*"_string);
    EXPECT_EQ(shared_fields.get_u64("sharedWithOtherTabs"sv), 2u);

    TabNerdSnapshot discarded;
    discarded.lifecycle = NerdTabLifecycle::Discarded;
    auto discarded_fields = DashboardPage::nerd_open_tab_fields(discarded);
    EXPECT_EQ(discarded_fields.get_string("ramText"sv), "Zz"_string);
    EXPECT(!discarded_fields.has("pid"sv));
    EXPECT_EQ(discarded_fields.get_bool("isDiscarded"sv), true);

    // A tab without a reading shows nothing rather than a made-up figure.
    TabNerdSnapshot unsampled;
    unsampled.lifecycle = NerdTabLifecycle::Loaded;
    EXPECT(!DashboardPage::nerd_open_tab_fields(unsampled).has("ramText"sv));
}
