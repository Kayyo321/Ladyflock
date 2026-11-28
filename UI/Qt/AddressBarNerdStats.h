/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Types.h>
#include <LibURL/URL.h>
#include <LibWebView/Autocomplete.h>
#include <LibWebView/TabNerdStats.h>
#include <UI/Qt/NerdPresentation.h>

class QFontMetrics;

// What the address field and its suggestions show in Nerd Mode (NerdMode.md §5.4, §5.7.4). All of it is pure, so that
// the field, its tests and the site settings popover use the same words.

namespace Ladybird {

// The figures of the field's tab that its chips and tooltips show. The tab supplies them as they are asked for.
struct AddressBarNerdInputs {
    Optional<WebView::TabNavigationStats> navigation;
    // Every request content blocking stopped on the page, counted before the blocked list drops repeats. Absent while
    // content blocking is off for the page.
    Optional<u32> blocked_request_count;
    double zoom_level { 1 };
    // The display's device pixel ratio, before the page's zoom.
    double device_pixel_ratio { 1 };
    // Whether the history the suggestions come from is the history of the tab's own browsing scope. Its visit counts
    // are shown only then (NerdMode.md rule 5).
    bool history_is_in_scope { false };
};

// The field hides its chips below this width, as it does in the sidebar, where it shows only the host, so that the
// address stays readable (NerdMode.md §5.4A.5).
inline constexpr int address_bar_nerd_chips_minimum_field_width = 420;

struct AddressBarNerdChipConditions {
    bool nerd_mode { false };
    // NerdModeShowAddressBarStats.
    bool shows_address_bar_stats { true };
    bool is_editing { false };
    bool url_is_hidden { false };
    bool shows_host_only { false };
    int field_width { 0 };
};
// Whether the chips may show at all, whatever the page.
bool address_bar_nerd_chips_are_allowed(AddressBarNerdChipConditions const&);

struct AddressBarNerdChip {
    String text;
    // What the chip says, for a screen reader, in words rather than abbreviations.
    String accessible_name;
    String tooltip;
};
struct AddressBarNerdChips {
    // "H2 200", for an HTTP or HTTPS page that had a response.
    Optional<AddressBarNerdChip> status;
    NerdStatusTone status_tone { NerdStatusTone::Neutral };
    // "412ms", once the page's load event fired.
    Optional<AddressBarNerdChip> load_time;
};
// The chips for the page at the URL. A page that is not HTTP or HTTPS has none.
AddressBarNerdChips address_bar_nerd_chips(Optional<URL::URL> const& url, Optional<WebView::TabNavigationStats> const&);

// The chips keep the width of the widest text of their kind, so a new page's figures never move the address. These are
// the widest forms, measured in the chips' tabular font; a longer one, such as a load of minutes, widens its chip.
int address_bar_status_chip_reserved_width(QFontMetrics const&);
int address_bar_load_time_chip_reserved_width(QFontMetrics const&);

// "37 requests blocked". The count is of requests, before the blocked list drops repeated hosts and kinds and stops at
// its limit, so it can be larger than the number of entries the site settings popover lists. Every surface that shows
// the count says it this way.
String nerd_blocked_requests_text(u32 blocked_request_count);

// The field's tooltip while it is hovered at rest: the full address without credentials, its port, and for an
// internationalized domain both its Unicode and its ASCII (Punycode) form (NerdMode.md §5.4A.4).
Optional<String> address_bar_nerd_url_tooltip(URL::URL const&);

// "125% zoom · 2.50x effective DPR" (NerdMode.md §5.7.4).
String address_bar_nerd_zoom_text(double zoom_level, double device_pixel_ratio);

// The muted tag at the end of a suggestion (NerdMode.md §5.4B): its source, "HIST", "BM", "SEARCH" or "URL", and for a
// page from the history, its visits and decayed score, as the history query found them.
StringView nerd_suggestion_source_badge(WebView::AutocompleteSuggestionSource);
struct NerdSuggestionTag {
    String text;
    String accessible_description;
};
Optional<NerdSuggestionTag> nerd_suggestion_tag(WebView::AutocompleteSuggestion const&, bool include_history_figures);

}
