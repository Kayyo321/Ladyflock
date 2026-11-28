/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StringBuilder.h>
#include <LibPrivacy/Navigation/TrackingParameters.h>
#include <UI/Qt/TabNerdPresentation.h>

namespace Ladybird {

using WebView::PressureLevel;

static bool is_elevated(PressureLevel pressure)
{
    return pressure != PressureLevel::Normal;
}

TabNerdIndicator tab_nerd_indicator(TabNerdIndicatorInput const& input)
{
    using enum TabNerdIndicatorKind;
    switch (input.placement) {
    case TabNerdPlacement::HorizontalTab:
        if (input.tab_width >= nerd_memory_pill_minimum_tab_width)
            return { .kind = MemoryPill, .with_cpu = false };
        // NB: A narrower tab keeps its title, and shows only pressure. The focused half of a shown split pair has the
        //     accent bar along its top, so its bar goes along the bottom instead.
        if (input.tab_width >= nerd_pressure_bar_minimum_tab_width && is_elevated(input.pressure))
            return { .kind = input.has_top_accent ? BottomPressureHairline : TopPressureBar, .with_cpu = false };
        return {};
    case TabNerdPlacement::HorizontalPinned:
        if (is_elevated(input.pressure))
            return { .kind = BottomPressureHairline, .with_cpu = false };
        return {};
    case TabNerdPlacement::SidebarRow:
        return { .kind = TrailingStat, .with_cpu = input.is_selected || is_elevated(input.pressure) };
    case TabNerdPlacement::SidebarPinnedTile:
        if (input.is_hovered || input.pressure == PressureLevel::High)
            return { .kind = MicroLabel, .with_cpu = false };
        return {};
    case TabNerdPlacement::Rail:
        if (is_elevated(input.pressure))
            return { .kind = CornerPressureDot, .with_cpu = false };
        return {};
    }
    VERIFY_NOT_REACHED();
}

TabNerdIndicatorKind tab_nerd_pill_fallback(TabNerdIndicatorInput const& input)
{
    if (!is_elevated(input.pressure))
        return TabNerdIndicatorKind::None;
    return input.has_top_accent ? TabNerdIndicatorKind::BottomPressureHairline : TabNerdIndicatorKind::TopPressureBar;
}

bool tab_nerd_indicator_reserves_room(TabNerdIndicatorKind kind)
{
    return kind == TabNerdIndicatorKind::MemoryPill || kind == TabNerdIndicatorKind::TrailingStat;
}

NerdTabTooltip tab_nerd_tooltip(TabNerdSnapshot const& snapshot)
{
    auto tooltip = nerd_tab_tooltip(snapshot);
    // NB: The pill's hairline, bar or dot shows pressure only as a color, so the tooltip says it in words.
    if (snapshot.is_live() && snapshot.pressure != PressureLevel::Normal)
        tooltip.rows.append({ "Pressure"_string, MUST(String::from_utf8(nerd_pressure_description(snapshot.pressure))) });
    return tooltip;
}

String tab_nerd_tooltip_accessible_text(NerdTabTooltip const& tooltip)
{
    StringBuilder builder;
    builder.join('\n', tooltip.header);
    for (auto const& row : tooltip.rows)
        builder.appendff("\n{}: {}", row.label, row.value);
    return MUST(builder.to_string());
}

TabNerdMenuState tab_nerd_menu_state(TabNerdSnapshot const& snapshot, bool nerd_mode)
{
    if (!nerd_mode)
        return {};
    TabNerdMenuState state;
    state.shows_copy_diagnostics = true;
    auto links_to_task_manager = snapshot.scope.has_value() && nerd_scope_policy(snapshot.scope->kind).task_manager_links;
    if (links_to_task_manager && snapshot.is_live() && snapshot.child_id.has_value() && snapshot.pid.has_value()) {
        state.shows_inspect_process = true;
        state.child_id = snapshot.child_id;
    }
    return state;
}

bool tab_nerd_process_link_is_current(TabNerdSnapshot const& snapshot, u64 captured_child_id)
{
    auto state = tab_nerd_menu_state(snapshot, true);
    return state.shows_inspect_process && state.child_id == captured_child_id;
}

size_t hover_link_tracking_parameter_count(URL::URL const& link, bool strips_tracking_parameters)
{
    if (!strips_tracking_parameters)
        return 0;
    size_t removed_parameter_count = 0;
    if (!Privacy::strip_tracking_parameters(link, &removed_parameter_count).has_value())
        return 0;
    return removed_parameter_count;
}

Vector<NerdHoverTag> tab_hover_link_tags(URL::URL const& link, Optional<URL::URL> const& page, bool strips_tracking_parameters)
{
    return nerd_hover_link_tags(link, page, hover_link_tracking_parameter_count(link, strips_tracking_parameters));
}

String hover_link_tags_text(ReadonlySpan<NerdHoverTag> tags)
{
    StringBuilder builder;
    for (auto const& tag : tags)
        builder.appendff(" {}", tag.text);
    return MUST(builder.to_string());
}

}
