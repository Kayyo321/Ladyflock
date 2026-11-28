/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Math.h>
#include <AK/StringBuilder.h>
#include <AK/Utf8View.h>
#include <LibUnicode/IDNA.h>
#include <UI/Qt/AddressBarNerdStats.h>

#include <QFontMetrics>
#include <QString>

namespace Ladybird {

bool address_bar_nerd_chips_are_allowed(AddressBarNerdChipConditions const& conditions)
{
    if (!conditions.nerd_mode || !conditions.shows_address_bar_stats)
        return false;
    // NB: While the address is edited, the field is the user's, and the page's figures stand aside like the star.
    if (conditions.is_editing || conditions.url_is_hidden)
        return false;
    return !conditions.shows_host_only && conditions.field_width >= address_bar_nerd_chips_minimum_field_width;
}

static String join_lines(Vector<String> const& lines)
{
    StringBuilder builder;
    builder.join('\n', lines);
    return MUST(builder.to_string());
}

static AddressBarNerdChip status_chip(WebView::TabNavigationStats const& stats, String text)
{
    Vector<String> lines;
    auto protocol = nerd_protocol_description(stats.http_protocol);
    if (protocol.has_value())
        lines.append(*protocol);
    lines.append(MUST(String::formatted("Status {}", *stats.http_status_code)));
    if (stats.cache_state.has_value())
        lines.append(MUST(String::formatted("Cache: {}", nerd_cache_state_label(*stats.cache_state))));
    if (stats.tls_version.has_value()) {
        if (stats.tls_cipher_suite.has_value())
            lines.append(MUST(String::formatted("{} · {}", nerd_tls_version_display(*stats.tls_version), *stats.tls_cipher_suite)));
        else
            lines.append(nerd_tls_version_display(*stats.tls_version));
    }

    // NB: The chip's abbreviation is spelled out, as "H2" means nothing read aloud.
    String accessible_name;
    if (auto label = nerd_protocol_chip_label(stats.http_protocol); label.has_value()) {
        auto version = label->substring_view(1);
        accessible_name = MUST(String::formatted("HTTP/{}, status {}", version == "1"sv ? "1.1"sv : version, *stats.http_status_code));
    } else {
        accessible_name = MUST(String::formatted("Status {}", *stats.http_status_code));
    }

    return { .text = move(text), .accessible_name = move(accessible_name), .tooltip = join_lines(lines) };
}

static AddressBarNerdChip load_time_chip(WebView::TabNavigationStats const& stats, String text)
{
    Vector<String> lines;
    lines.append(MUST(String::formatted("Loaded in {}", WebView::format_duration_ms(*stats.load_event_ms))));
    if (auto breakdown = nerd_timing_breakdown_text(stats); breakdown.has_value())
        lines.append(*breakdown);
    if (stats.dom_content_loaded_ms.has_value())
        lines.append(MUST(String::formatted("DOMContentLoaded at {}", WebView::format_duration_ms(*stats.dom_content_loaded_ms))));
    auto accessible_name = MUST(String::formatted("Loaded in {}", WebView::format_duration_ms(*stats.load_event_ms)));
    return { .text = move(text), .accessible_name = move(accessible_name), .tooltip = join_lines(lines) };
}

AddressBarNerdChips address_bar_nerd_chips(Optional<URL::URL> const& url, Optional<WebView::TabNavigationStats> const& stats)
{
    AddressBarNerdChips chips;
    if (!url.has_value() || !url->scheme().is_one_of("http"sv, "https"sv) || !stats.has_value())
        return chips;

    if (auto text = nerd_status_chip_text(*stats); text.has_value()) {
        chips.status = status_chip(*stats, text.release_value());
        chips.status_tone = nerd_status_tone(*stats);
    }
    if (auto text = nerd_load_time_chip_text(*stats); text.has_value())
        chips.load_time = load_time_chip(*stats, text.release_value());
    return chips;
}

static int widest(QFontMetrics const& metrics, ReadonlySpan<StringView> templates)
{
    int width = 0;
    for (auto text : templates)
        width = max(width, metrics.horizontalAdvance(QString::fromUtf8(text.characters_without_null_termination(), static_cast<qsizetype>(text.length()))));
    return width;
}

int address_bar_status_chip_reserved_width(QFontMetrics const& metrics)
{
    // NB: With tabular figures every digit is as wide as 0, so a three-digit status takes the width of "000".
    static constexpr StringView templates[] = { "H1 000"sv, "H2 000"sv, "H3 000"sv, "000"sv };
    return widest(metrics, templates);
}

int address_bar_load_time_chip_reserved_width(QFontMetrics const& metrics)
{
    static constexpr StringView templates[] = { "000ms"sv, "0.0s"sv, "00s"sv };
    return widest(metrics, templates);
}

String nerd_blocked_requests_text(u32 blocked_request_count)
{
    return MUST(String::formatted("{} {} blocked", WebView::format_grouped_count(blocked_request_count), blocked_request_count == 1 ? "request"sv : "requests"sv));
}

// NB: A data: URL can be megabytes long. Past this, the tooltip would be no use to read, and the field's text has it all.
static constexpr size_t url_tooltip_maximum_code_points = 2048;

Optional<String> address_bar_nerd_url_tooltip(URL::URL const& url)
{
    auto shown = url;
    // NB: The tooltip may be read over the user's shoulder, so it leaves out a password, and the user name with it.
    if (!shown.username().is_empty() || !shown.password().is_empty()) {
        shown.set_username(""sv);
        shown.set_password(""sv);
    }

    Vector<String> lines;
    auto serialized = shown.serialize();
    Utf8View serialized_view { serialized };
    if (serialized_view.length() > url_tooltip_maximum_code_points) {
        auto prefix_length = serialized_view.byte_offset_of(url_tooltip_maximum_code_points);
        lines.append(MUST(String::formatted("{}…", serialized.bytes_as_string_view().substring_view(0, prefix_length))));
    } else {
        lines.append(serialized);
    }

    if (url.host().has_value()) {
        auto ascii_host = url.serialized_host();
        if (ascii_host.contains("xn--"sv, CaseSensitivity::CaseInsensitive)) {
            auto ascii = MUST(String::from_utf8(ascii_host));
            auto unicode = Unicode::IDNA::to_display(ascii);
            if (unicode != ascii)
                lines.append(MUST(String::formatted("Host: {}", unicode)));
            else
                lines.append("Host: internationalized, shown in ASCII as it may be mistaken for another"_string);
            lines.append(MUST(String::formatted("Punycode: {}", ascii)));
        }

        if (auto port = url.port(); port.has_value())
            lines.append(MUST(String::formatted("Port: {}", *port)));
        else if (auto default_port = URL::default_port_for_scheme(url.scheme()); default_port.has_value())
            lines.append(MUST(String::formatted("Port: {} (default for {})", *default_port, url.scheme())));
    }

    return join_lines(lines);
}

String address_bar_nerd_zoom_text(double zoom_level, double device_pixel_ratio)
{
    auto percent = round_to<i64>(zoom_level * 100);
    return MUST(String::formatted("{}% zoom · {:.2f}x effective DPR", percent, zoom_level * device_pixel_ratio));
}

StringView nerd_suggestion_source_badge(WebView::AutocompleteSuggestionSource source)
{
    using enum WebView::AutocompleteSuggestionSource;
    switch (source) {
    case LiteralURL:
    case WebUI:
        return "URL"sv;
    // NB: An adaptive row is a page chosen before for what was typed, which the history keeps too.
    case History:
    case Adaptive:
        return "HIST"sv;
    case Bookmark:
        return "BM"sv;
    case Search:
    case RemoteURL:
    case ChooseSearchEngine:
        return "SEARCH"sv;
    }
    VERIFY_NOT_REACHED();
}

static StringView source_description(WebView::AutocompleteSuggestionSource source)
{
    using enum WebView::AutocompleteSuggestionSource;
    switch (source) {
    case LiteralURL:
    case WebUI:
        return "Address"sv;
    case History:
    case Adaptive:
        return "From history"sv;
    case Bookmark:
        return "Bookmark"sv;
    case Search:
    case RemoteURL:
    case ChooseSearchEngine:
        return "Search"sv;
    }
    VERIFY_NOT_REACHED();
}

Optional<NerdSuggestionTag> nerd_suggestion_tag(WebView::AutocompleteSuggestion const& suggestion, bool include_history_figures)
{
    auto badge = nerd_suggestion_source_badge(suggestion.source);
    StringBuilder text;
    StringBuilder description;
    text.append(badge);
    description.append(source_description(suggestion.source));

    if (include_history_figures && suggestion.history_visit_count.has_value()) {
        auto visits = *suggestion.history_visit_count;
        auto noun = visits == 1 ? "visit"sv : "visits"sv;
        text.appendff(" · {} {}", WebView::format_compact_count(static_cast<u64>(max<i64>(0, visits))), noun);
        description.appendff(", {} {}", WebView::format_grouped_count(static_cast<u64>(max<i64>(0, visits))), noun);
    }
    if (include_history_figures && suggestion.history_decayed_visit_score.has_value()) {
        text.appendff(" · {:.1f}", *suggestion.history_decayed_visit_score);
        description.appendff(", decayed score {:.1f}", *suggestion.history_decayed_visit_score);
    }

    return NerdSuggestionTag { .text = MUST(text.to_string()), .accessible_description = MUST(description.to_string()) };
}

}
