/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <UI/Qt/TabNerdPresentation.h>

using namespace Ladybird;
using WebView::PressureLevel;

static TabNerdIndicator indicator_for(TabNerdPlacement placement, int width, PressureLevel pressure, bool is_selected = false, bool is_hovered = false, bool has_top_accent = false)
{
    return tab_nerd_indicator({
        .placement = placement,
        .tab_width = width,
        .is_selected = is_selected,
        .is_hovered = is_hovered,
        .has_top_accent = has_top_accent,
        .pressure = pressure,
    });
}

static TabNerdSnapshot loaded_tab(NerdScope scope)
{
    TabNerdSnapshot snapshot;
    snapshot.title = "Example"_string;
    snapshot.url = "https://example.com/"_string;
    snapshot.scope = move(scope);
    snapshot.lifecycle = NerdTabLifecycle::Loaded;
    snapshot.pid = 41202;
    snapshot.child_id = 7;
    WebView::TabPerformanceStats performance;
    performance.memory_bytes = 300'000'000;
    performance.cpu_percent = 12;
    snapshot.performance = performance;
    return snapshot;
}

static NerdScope default_scope()
{
    return NerdScope::from(WebView::IsPrivate::No, ""sv);
}

TEST_CASE(horizontal_tabs_show_the_pill_from_148_px_and_only_pressure_below)
{
    using enum TabNerdIndicatorKind;
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalTab, 232, PressureLevel::Normal).kind, MemoryPill);
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalTab, 148, PressureLevel::High).kind, MemoryPill);

    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalTab, 147, PressureLevel::Normal).kind, None);
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalTab, 147, PressureLevel::Warm).kind, TopPressureBar);
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalTab, 80, PressureLevel::High).kind, TopPressureBar);
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalTab, 79, PressureLevel::High).kind, None);
}

TEST_CASE(a_pill_without_room_beside_the_tab_buttons_falls_back_to_its_pressure)
{
    using enum TabNerdIndicatorKind;
    auto input = [](PressureLevel pressure, bool has_top_accent) {
        return TabNerdIndicatorInput {
            .placement = TabNerdPlacement::HorizontalTab,
            .tab_width = 150,
            .is_selected = false,
            .is_hovered = false,
            .has_top_accent = has_top_accent,
            .pressure = pressure,
        };
    };
    // NB: A 150 px tab gets the pill, but with its close button, favicon and speaker the pill may not fit; a warm or high
    //     tab must still show it.
    EXPECT_EQ(tab_nerd_indicator(input(PressureLevel::High, false)).kind, MemoryPill);
    EXPECT_EQ(tab_nerd_pill_fallback(input(PressureLevel::High, false)), TopPressureBar);
    EXPECT_EQ(tab_nerd_pill_fallback(input(PressureLevel::Warm, false)), TopPressureBar);
    EXPECT_EQ(tab_nerd_pill_fallback(input(PressureLevel::Warm, true)), BottomPressureHairline);
    EXPECT_EQ(tab_nerd_pill_fallback(input(PressureLevel::Normal, false)), None);
}

TEST_CASE(the_focused_half_of_a_shown_pair_keeps_its_accent_bar)
{
    using enum TabNerdIndicatorKind;
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalTab, 120, PressureLevel::Warm, true, false, true).kind, BottomPressureHairline);
    // NB: A wide half shows its pill as any tab does.
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalTab, 200, PressureLevel::Warm, true, false, true).kind, MemoryPill);
}

TEST_CASE(pinned_and_rail_tabs_stay_clean_until_pressure_rises)
{
    using enum TabNerdIndicatorKind;
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalPinned, 44, PressureLevel::Normal).kind, None);
    EXPECT_EQ(indicator_for(TabNerdPlacement::HorizontalPinned, 44, PressureLevel::Warm).kind, BottomPressureHairline);

    EXPECT_EQ(indicator_for(TabNerdPlacement::Rail, 40, PressureLevel::Normal, true, true).kind, None);
    EXPECT_EQ(indicator_for(TabNerdPlacement::Rail, 40, PressureLevel::Warm).kind, CornerPressureDot);
    EXPECT_EQ(indicator_for(TabNerdPlacement::Rail, 40, PressureLevel::High).kind, CornerPressureDot);
}

TEST_CASE(sidebar_rows_add_the_cpu_only_when_active_or_warm)
{
    auto at_rest = indicator_for(TabNerdPlacement::SidebarRow, 220, PressureLevel::Normal);
    EXPECT_EQ(at_rest.kind, TabNerdIndicatorKind::TrailingStat);
    EXPECT(!at_rest.with_cpu);
    EXPECT(indicator_for(TabNerdPlacement::SidebarRow, 220, PressureLevel::Normal, true).with_cpu);
    EXPECT(indicator_for(TabNerdPlacement::SidebarRow, 220, PressureLevel::Warm).with_cpu);
    // NB: Hovering a row does not change what its stat says, so the stat never jumps under the pointer.
    EXPECT(!indicator_for(TabNerdPlacement::SidebarRow, 220, PressureLevel::Normal, false, true).with_cpu);
}

TEST_CASE(pinned_tiles_show_their_micro_label_on_hover_or_high_pressure)
{
    using enum TabNerdIndicatorKind;
    EXPECT_EQ(indicator_for(TabNerdPlacement::SidebarPinnedTile, 50, PressureLevel::Normal).kind, None);
    EXPECT_EQ(indicator_for(TabNerdPlacement::SidebarPinnedTile, 50, PressureLevel::Warm).kind, None);
    EXPECT_EQ(indicator_for(TabNerdPlacement::SidebarPinnedTile, 50, PressureLevel::Normal, false, true).kind, MicroLabel);
    EXPECT_EQ(indicator_for(TabNerdPlacement::SidebarPinnedTile, 50, PressureLevel::High).kind, MicroLabel);
}

TEST_CASE(only_the_pill_and_the_stat_take_room_from_the_title)
{
    using enum TabNerdIndicatorKind;
    EXPECT(tab_nerd_indicator_reserves_room(MemoryPill));
    EXPECT(tab_nerd_indicator_reserves_room(TrailingStat));
    for (auto kind : { None, TopPressureBar, BottomPressureHairline, MicroLabel, CornerPressureDot })
        EXPECT(!tab_nerd_indicator_reserves_room(kind));
}

TEST_CASE(the_tooltip_says_in_words_what_the_pressure_color_shows)
{
    auto snapshot = loaded_tab(default_scope());
    snapshot.pressure = PressureLevel::Warm;
    auto tooltip = tab_nerd_tooltip(snapshot);
    ASSERT(!tooltip.rows.is_empty());
    EXPECT_EQ(tooltip.rows.last().label, "Pressure"sv);
    EXPECT_EQ(tooltip.rows.last().value, nerd_pressure_description(PressureLevel::Warm));

    snapshot.pressure = PressureLevel::Normal;
    for (auto const& row : tab_nerd_tooltip(snapshot).rows)
        EXPECT_NE(row.label, "Pressure"sv);
}

TEST_CASE(a_deferred_tab_has_the_short_tooltip)
{
    TabNerdSnapshot snapshot;
    snapshot.title = "Wikipedia — Ladybird"_string;
    snapshot.url = "https://en.wikipedia.org/wiki/Ladybird"_string;
    snapshot.lifecycle = NerdTabLifecycle::Discarded;
    auto tooltip = tab_nerd_tooltip(snapshot);
    EXPECT_EQ(tooltip.header.size(), 3u);
    EXPECT(tooltip.rows.is_empty());
    EXPECT_EQ(tooltip.header[0], "Wikipedia — Ladybird"sv);
    // NB: A tab restored from an earlier run has no known identity, and the URL line names none.
    EXPECT_EQ(tooltip.header[1], "https://en.wikipedia.org/wiki/Ladybird"sv);
}

TEST_CASE(the_accessible_text_names_each_row)
{
    NerdTabTooltip tooltip;
    tooltip.header.append("Title"_string);
    tooltip.header.append("https://example.com/"_string);
    tooltip.rows.append({ "Memory"_string, "64.2 MB"_string });
    tooltip.rows.append({ "Compute"_string, "CPU 3.4%"_string });
    EXPECT_EQ(tab_nerd_tooltip_accessible_text(tooltip), "Title\nhttps://example.com/\nMemory: 64.2 MB\nCompute: CPU 3.4%"sv);
}

TEST_CASE(the_menu_adds_nothing_while_nerd_mode_is_off)
{
    EXPECT(tab_nerd_menu_state(loaded_tab(default_scope()), false) == TabNerdMenuState {});
}

TEST_CASE(only_the_default_scope_links_into_the_task_manager)
{
    auto state = tab_nerd_menu_state(loaded_tab(default_scope()), true);
    EXPECT(state.shows_inspect_process);
    EXPECT(state.shows_copy_diagnostics);
    EXPECT_EQ(state.child_id.value_or(0), 7u);

    for (auto scope : { NerdScope::from(WebView::IsPrivate::Yes, ""sv), NerdScope::from(WebView::IsPrivate::No, "work"sv) }) {
        auto scoped = tab_nerd_menu_state(loaded_tab(scope), true);
        EXPECT(!scoped.shows_inspect_process);
        EXPECT(!scoped.child_id.has_value());
        EXPECT(scoped.shows_copy_diagnostics);
    }

    auto unknown = loaded_tab(default_scope());
    unknown.scope = {};
    EXPECT(!tab_nerd_menu_state(unknown, true).shows_inspect_process);
}

TEST_CASE(inspect_process_needs_a_live_renderer_and_its_child_id)
{
    auto deferred = loaded_tab(default_scope());
    deferred.lifecycle = NerdTabLifecycle::Deferred;
    deferred.pid = {};
    deferred.child_id = {};
    auto state = tab_nerd_menu_state(deferred, true);
    EXPECT(!state.shows_inspect_process);
    EXPECT(state.shows_copy_diagnostics);

    auto crashed = loaded_tab(default_scope());
    crashed.renderer_crashed = true;
    EXPECT(!tab_nerd_menu_state(crashed, true).shows_inspect_process);

    // NB: Without the tab statistics there is no child ID, and a PID alone could name a process that took its place.
    auto without_child_id = loaded_tab(default_scope());
    without_child_id.child_id = {};
    EXPECT(!tab_nerd_menu_state(without_child_id, true).shows_inspect_process);
}

TEST_CASE(the_link_is_checked_again_by_child_id_once_chosen)
{
    auto snapshot = loaded_tab(default_scope());
    EXPECT(tab_nerd_process_link_is_current(snapshot, 7));

    // The tab moved to another process, though the system gave that one the same PID.
    snapshot.child_id = 8;
    EXPECT(!tab_nerd_process_link_is_current(snapshot, 7));

    snapshot.child_id = 7;
    snapshot.lifecycle = NerdTabLifecycle::Discarded;
    EXPECT(!tab_nerd_process_link_is_current(snapshot, 7));

    auto moved = loaded_tab(NerdScope::from(WebView::IsPrivate::No, "work"sv));
    EXPECT(!tab_nerd_process_link_is_current(moved, 7));
}

TEST_CASE(tracking_parameters_count_only_while_the_browser_strips_them)
{
    auto link = URL::Parser::basic_parse("https://example.com/a?id=3&utm_source=x&fbclid=y"sv);
    ASSERT(link.has_value());
    EXPECT_EQ(hover_link_tracking_parameter_count(*link, true), 2u);
    EXPECT_EQ(hover_link_tracking_parameter_count(*link, false), 0u);

    auto clean = URL::Parser::basic_parse("https://example.com/a?id=3"sv);
    ASSERT(clean.has_value());
    EXPECT_EQ(hover_link_tracking_parameter_count(*clean, true), 0u);
}

TEST_CASE(hover_tags_follow_the_url_in_order)
{
    auto page = URL::Parser::basic_parse("https://example.com/"sv);
    auto link = URL::Parser::basic_parse("http://other.example/?utm_medium=a"sv);
    ASSERT(page.has_value() && link.has_value());

    auto tags = tab_hover_link_tags(*link, page, true);
    ASSERT(tags.size() == 3u);
    EXPECT_EQ(tags[0].text, "[ext]"sv);
    EXPECT_EQ(tags[1].text, "[http]"sv);
    EXPECT(tags[1].is_warning);
    EXPECT_EQ(tags[2].text, "[-1 tracking parameter]"sv);
    EXPECT_EQ(hover_link_tags_text(tags), " [ext] [http] [-1 tracking parameter]"sv);

    auto same_origin = URL::Parser::basic_parse("https://example.com/next"sv);
    ASSERT(same_origin.has_value());
    EXPECT(tab_hover_link_tags(*same_origin, page, true).is_empty());
    EXPECT_EQ(hover_link_tags_text({}), ""sv);

    auto script = URL::Parser::basic_parse("javascript:void(0)"sv);
    ASSERT(script.has_value());
    auto script_tags = tab_hover_link_tags(*script, page, true);
    ASSERT(script_tags.size() == 1u);
    EXPECT_EQ(script_tags[0].text, "[js]"sv);
}
