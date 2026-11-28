/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/Types.h>
#include <AK/Vector.h>
#include <LibURL/URL.h>
#include <UI/Qt/NerdPresentation.h>

// What Nerd Mode shows on the tabs themselves (NerdMode.md §5.1) and on the hovered link's label (§5.7): which mark a
// tab gets for its layout and width, the tooltip's rows, which entries its context menu adds, and the tags of a hovered
// link. All of it is pure, so TabBar and Tab only paint and wire what it decides.

namespace Ladybird {

// Where a tab is drawn, as far as its Nerd Mode mark goes.
enum class TabNerdPlacement : u8 {
    // A tab of the horizontal strip.
    HorizontalTab,
    // A pinned tab of the horizontal strip, which shows its favicon alone.
    HorizontalPinned,
    // A row of the open sidebar, a pinned tab kept in its row included.
    SidebarRow,
    // A pinned tile in the grid of the open sidebar.
    SidebarPinnedTile,
    // An icon of the collapsed sidebar.
    Rail,
};

enum class TabNerdIndicatorKind : u8 {
    None,
    // The memory pill between the title and the tab's buttons.
    MemoryPill,
    // A 2 px bar along the tab's top edge, for pressure.
    TopPressureBar,
    // A 2 px hairline along the tab's bottom edge, for pressure.
    BottomPressureHairline,
    // The right-aligned stat of a sidebar row.
    TrailingStat,
    // The micro-label in the bottom right corner of a pinned tile.
    MicroLabel,
    // A 4 px dot in the corner of a rail icon, for pressure.
    CornerPressureDot,
};

// Horizontal tabs at least this wide have room for the memory pill.
inline constexpr int nerd_memory_pill_minimum_tab_width = 148;
// Narrower horizontal tabs down to this width show pressure as a bar along their top edge.
inline constexpr int nerd_pressure_bar_minimum_tab_width = 80;

struct TabNerdIndicatorInput {
    TabNerdPlacement placement { TabNerdPlacement::HorizontalTab };
    // The width of the tab as it is laid out, before any animation moves it.
    int tab_width { 0 };
    bool is_selected { false };
    bool is_hovered { false };
    // The tab's top edge carries the accent bar of a shown split pair, which a pressure bar must not cover.
    bool has_top_accent { false };
    WebView::PressureLevel pressure { WebView::PressureLevel::Normal };
};

struct TabNerdIndicator {
    TabNerdIndicatorKind kind { TabNerdIndicatorKind::None };
    // Whether the trailing stat of a sidebar row adds the CPU, as it does for the selected tab and for a warm one.
    bool with_cpu { false };

    bool operator==(TabNerdIndicator const&) const = default;
};

// The mark a tab gets (NerdMode.md §5.1A). It depends on the tab's layout, width and pressure, never on whether a reading
// has arrived, so the room a tab keeps for its pill or stat stays the same between samples.
TabNerdIndicator tab_nerd_indicator(TabNerdIndicatorInput const&);
// Whether the mark takes room from the title, which it keeps at its reserved width whatever it shows.
bool tab_nerd_indicator_reserves_room(TabNerdIndicatorKind);
// What a horizontal tab shows instead when its memory pill does not fit beside its favicon, title and buttons, such as
// a narrow tab with its close button and a speaker: its pressure, as a narrower tab does, so that a warm or high tab is
// never left unmarked.
TabNerdIndicatorKind tab_nerd_pill_fallback(TabNerdIndicatorInput const&);

// The rows of the tab tooltip (NerdMode.md §5.1B), with the pressure in words wherever a color shows it.
NerdTabTooltip tab_nerd_tooltip(TabNerdSnapshot const&);
// The tooltip as text, which is its accessible name: the header, then one "Label: value" line a row.
String tab_nerd_tooltip_accessible_text(NerdTabTooltip const&);

// The entries Nerd Mode adds to a tab's context menu (NerdMode.md §5.1C).
struct TabNerdMenuState {
    // Only for a loaded tab with a live renderer whose child ID is known, in a scope whose surfaces may link to the
    // Task Manager. The Task Manager is global, so a private or named identity's tab has no such link.
    bool shows_inspect_process { false };
    // The process the entry is for, which it is checked against again once it is chosen.
    Optional<u64> child_id;
    bool shows_copy_diagnostics { false };

    bool operator==(TabNerdMenuState const&) const = default;
};
TabNerdMenuState tab_nerd_menu_state(TabNerdSnapshot const&, bool nerd_mode);
// Whether the process an Inspect Process entry was made for is still the tab's, and the tab may still link to it. A PID
// can be reused by another process, so this goes by the child ID.
bool tab_nerd_process_link_is_current(TabNerdSnapshot const&, u64 captured_child_id);

// How many tracking parameters the browser would strip from the link once it is followed, which is none while it strips
// none (NerdMode.md §5.7).
size_t hover_link_tracking_parameter_count(URL::URL const& link, bool strips_tracking_parameters);
// The tags of a hovered link, for a page whose URL is known.
Vector<NerdHoverTag> tab_hover_link_tags(URL::URL const& link, Optional<URL::URL> const& page, bool strips_tracking_parameters);
// The tags as they follow the URL in the label's text, starting with a space, or nothing without tags.
String hover_link_tags_text(ReadonlySpan<NerdHoverTag>);

}
