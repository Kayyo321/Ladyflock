/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonObject.h>
#include <LibTest/TestCase.h>
#include <LibURL/InternalURLs.h>
#include <LibURL/Parser.h>
#include <UI/Qt/AddressBarNerdStats.h>
#include <UI/Qt/Autocomplete.h>
#include <UI/Qt/LocationEdit.h>

#include <QAction>
#include <QCoreApplication>
#include <QLineEdit>
#include <QListView>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

namespace {

class EmptySuggestionProvider final : public WebView::OmniboxSuggestionProvider {
public:
    AK_ALLOC_WITH_KMALLOC;

    virtual void query(WebView::AutocompleteQueryID query_id, String, size_t) override
    {
        on_suggestions(query_id, {}, WebView::AutocompleteResultKind::Final);
    }

    virtual void cancel() override { }
};

}

TEST_CASE(zoom_indicator_hides_while_editing_or_when_the_url_is_hidden)
{
    auto settings = WebView::Settings::create_from_json(JsonObject {});
    QWidget window;
    Ladybird::LocationEdit field(&window, settings, make<EmptySuggestionProvider>());
    window.show();
    window.activateWindow();
    QCoreApplication::processEvents();
    field.clearFocus();
    auto* zoom = new QAction("110%", &field);
    field.set_zoom_action(zoom);
    auto* zoom_button = field.findChild<QToolButton*>("LadybirdLocationZoomIndicator");
    VERIFY(zoom_button);
    EXPECT(zoom_button->isVisible());

    field.setFocus();
    EXPECT(field.hasFocus());
    EXPECT(zoom_button->isHidden());
    zoom->setText("120%");
    EXPECT(zoom_button->isHidden());

    field.clearFocus();
    EXPECT(zoom_button->isVisible());
    EXPECT(zoom_button->text() == QStringLiteral("120%"));

    field.set_url_is_hidden(true);
    EXPECT(!field.is_editing_location());
    EXPECT(zoom_button->isHidden());
    zoom->setText("130%");
    EXPECT(zoom_button->isHidden());

    field.set_url_is_hidden(false);
    EXPECT(zoom_button->isVisible());
    EXPECT(zoom_button->text() == QStringLiteral("130%"));
}

TEST_CASE(new_tab_dashboard_hides_address_while_blank_srcdoc_and_websites_stay_visible)
{
    auto settings = WebView::Settings::create_from_json(JsonObject {});
    QWidget window;
    Ladybird::LocationEdit field(&window, settings, make<EmptySuggestionProvider>());
    window.show();
    window.activateWindow();
    QCoreApplication::processEvents();
    field.clearFocus();

    // about:newtab and about:dashboard are trusted internal new tab pages and keep the field empty.
    field.set_url(URL::about_newtab());
    EXPECT(field.text().isEmpty());
    field.setFocus();
    field.set_url(URL::about_newtab());
    EXPECT(field.text().isEmpty());

    field.clearFocus();
    field.set_url(URL::about_dashboard());
    EXPECT(field.text().isEmpty());
    field.setFocus();
    field.set_url(URL::about_dashboard());
    EXPECT(field.text().isEmpty());

    // A configured custom website still displays its origin/URL.
    auto website = URL::Parser::basic_parse("https://example.com/"sv).release_value();
    settings.set_new_tab_page_url(website);
    field.clearFocus();
    field.set_url(website);
    EXPECT(!field.text().isEmpty());
    field.setFocus();
    field.set_url(website);
    EXPECT(field.text() == QStringLiteral("https://example.com/"));

    // about:blank and about:srcdoc remain visible even when explicitly configured as the new tab page.
    field.clearFocus();
    settings.set_new_tab_page_url(URL::about_blank());
    field.set_url(URL::about_blank());
    EXPECT(field.text() == QStringLiteral("about:blank"));

    settings.set_new_tab_page_url(URL::about_srcdoc());
    field.set_url(URL::about_srcdoc());
    EXPECT(field.text() == QStringLiteral("about:srcdoc"));
}

// The window parks the field's editing session while it moves the field to the other edge, or rebuilds its layout around
// it. The session picks up with its text and selection whether the field lost the focus meanwhile or kept it.
TEST_CASE(a_parked_editing_session_resumes_whether_or_not_the_field_lost_the_focus)
{
    auto settings = WebView::Settings::create_from_json(JsonObject {});
    QWidget window;
    Ladybird::LocationEdit field(&window, settings, make<EmptySuggestionProvider>());
    QLineEdit elsewhere(&window);
    window.show();
    window.activateWindow();
    QCoreApplication::processEvents();

    auto start_editing = [&] {
        field.setFocus();
        QCoreApplication::processEvents();
        EXPECT(field.hasFocus());
        EXPECT(field.is_editing_location());
        field.setText(QStringLiteral("ladyflock bottom bar"));
        // The cursor is at the start of the selection, as after selecting backward.
        field.setSelection(18, -8);
        EXPECT(field.selectedText() == QStringLiteral("bottom b"));
    };

    // The field kept the focus, so it hears of no focus change, and resumes when asked.
    start_editing();
    field.park_editing_session();
    EXPECT(field.has_parked_editing_session());
    field.deselect();
    field.setCursorPosition(0);
    field.resume_parked_editing_session();
    EXPECT(!field.has_parked_editing_session());
    EXPECT(field.is_editing_location());
    EXPECT(field.text() == QStringLiteral("ladyflock bottom bar"));
    EXPECT(field.selectedText() == QStringLiteral("bottom b"));
    EXPECT_EQ(field.cursorPosition(), 10);

    // The field lost the focus while its slot moved. Losing it ends nothing, and resuming without the focus waits for it.
    field.park_editing_session();
    elsewhere.setFocus();
    QCoreApplication::processEvents();
    EXPECT(!field.hasFocus());
    EXPECT(field.has_parked_editing_session());
    EXPECT(field.is_editing_location());
    field.resume_parked_editing_session();
    EXPECT(field.has_parked_editing_session());

    field.setFocus();
    QCoreApplication::processEvents();
    EXPECT(!field.has_parked_editing_session());
    EXPECT(field.is_editing_location());
    EXPECT(field.text() == QStringLiteral("ladyflock bottom bar"));
    EXPECT(field.selectedText() == QStringLiteral("bottom b"));
    EXPECT_EQ(field.cursorPosition(), 10);

    // Without a parked session, resuming changes nothing.
    field.setCursorPosition(3);
    field.resume_parked_editing_session();
    EXPECT_EQ(field.cursorPosition(), 3);
    EXPECT(field.is_editing_location());
}

// With the field at the bottom of the window, its suggestions are listed above it, in the room above it, in the same
// order and with the same keyboard selection as below it.
TEST_CASE(suggestions_listed_above_the_field_fit_the_room_above_it_and_keep_their_order)
{
    QWidget window;
    window.resize(400, 240);
    // NB: The host and the field are placed by hand, so that showing the list cannot move the field or grow the window.
    auto* host = new QWidget(&window);
    host->setGeometry(0, 0, 400, 200);
    new QVBoxLayout(host);
    host->layout()->setContentsMargins(0, 0, 0, 0);
    auto* anchor = new QLineEdit(&window);
    anchor->setGeometry(0, 200, 400, 28);

    Ladybird::Autocomplete autocomplete(anchor);
    autocomplete.set_host(host);
    autocomplete.set_lists_above_anchor(true);
    window.show();
    QCoreApplication::processEvents();

    Vector<WebView::AutocompleteSuggestion> suggestions;
    for (size_t i = 0; i < 8; ++i) {
        WebView::AutocompleteSuggestion suggestion;
        suggestion.source = WebView::AutocompleteSuggestionSource::History;
        suggestion.text = MUST(String::formatted("https://example.com/{}", i));
        suggestions.append(move(suggestion));
    }
    autocomplete.show_with_suggestions(suggestions, 0);
    QCoreApplication::processEvents();

    auto* list = host->findChild<QListView*>("LadybirdAutocompleteList");
    VERIFY(list);
    EXPECT(autocomplete.is_visible());
    EXPECT(anchor->property("autocompleteOpen").toBool());

    // The eight rows need more room than there is above the field, past the line beside it and the list's padding, so
    // the list takes what there is and scrolls.
    auto room_above = anchor->y() - 1 - (2 * 6);
    EXPECT_EQ(list->maximumHeight(), room_above);
    EXPECT(list->verticalScrollBar()->maximum() > 0);

    // The best suggestion still comes first, and the selection follows the keyboard down the list, staying in view.
    EXPECT(list->model()->index(0, 0).data().toString().endsWith(QStringLiteral("example.com/0")));
    EXPECT(list->model()->index(7, 0).data().toString().endsWith(QStringLiteral("example.com/7")));
    EXPECT_EQ(list->currentIndex().row(), 0);
    autocomplete.set_selected_suggestion(7);
    EXPECT_EQ(list->currentIndex().row(), 7);
    EXPECT(list->viewport()->rect().intersects(list->visualRect(list->currentIndex())));
    autocomplete.set_selected_suggestion(1);
    EXPECT_EQ(list->currentIndex().row(), 1);

    // Back below the field, the open list is measured again for the room below it, which here is none.
    autocomplete.set_lists_above_anchor(false);
    EXPECT(autocomplete.is_visible());
    EXPECT_EQ(list->maximumHeight(), 0);

    autocomplete.set_lists_above_anchor(true);
    EXPECT_EQ(list->maximumHeight(), room_above);

    EXPECT(autocomplete.close());
    EXPECT(!anchor->property("autocompleteOpen").toBool());
}

namespace {

WebView::TabNavigationStats http_response(u32 status, StringView protocol)
{
    WebView::TabNavigationStats stats;
    stats.http_status_code = status;
    stats.http_protocol = MUST(String::from_utf8(protocol));
    return stats;
}

URL::URL parse_url(StringView text)
{
    return URL::Parser::basic_parse(text).release_value();
}

}

TEST_CASE(nerd_address_bar_chips_name_the_response_and_its_load_time)
{
    auto stats = http_response(200, "h2"sv);
    stats.cache_state = Requests::CacheState::NotCached;
    stats.tls_version = "TLSv1.3"_string;
    stats.tls_cipher_suite = "TLS_AES_128_GCM_SHA256"_string;
    stats.dom_content_loaded_ms = 300;
    stats.load_event_ms = 412;

    auto chips = Ladybird::address_bar_nerd_chips(parse_url("https://example.com/"sv), stats);
    VERIFY(chips.status.has_value());
    EXPECT_EQ(chips.status->text, "H2 200"sv);
    EXPECT_EQ(chips.status->accessible_name, "HTTP/2, status 200"sv);
    EXPECT_EQ(chips.status->tooltip, "HTTP/2 (ALPN h2)\nStatus 200\nCache: Miss\nTLS 1.3 · TLS_AES_128_GCM_SHA256"sv);
    EXPECT_EQ(chips.status_tone, Ladybird::NerdStatusTone::Neutral);
    VERIFY(chips.load_time.has_value());
    EXPECT_EQ(chips.load_time->text, "412ms"sv);
    EXPECT_EQ(chips.load_time->tooltip, "Loaded in 412 ms\nDOMContentLoaded at 300 ms"sv);

    // The chip is tinted by the class of the status.
    EXPECT_EQ(Ladybird::address_bar_nerd_chips(parse_url("http://example.com/"sv), http_response(404, "http/1.1"sv)).status_tone, Ladybird::NerdStatusTone::ClientError);
    EXPECT_EQ(Ladybird::address_bar_nerd_chips(parse_url("http://example.com/"sv), http_response(404, "http/1.1"sv)).status->accessible_name, "HTTP/1.1, status 404"sv);
    EXPECT_EQ(Ladybird::address_bar_nerd_chips(parse_url("https://example.com/"sv), http_response(503, "h3"sv)).status_tone, Ladybird::NerdStatusTone::ServerError);
    EXPECT_EQ(Ladybird::address_bar_nerd_chips(parse_url("https://example.com/"sv), http_response(304, "h2"sv)).status_tone, Ladybird::NerdStatusTone::RedirectOrCached);

    // Until the load event, there is no load time, and a page that is not HTTP or HTTPS has no chips at all.
    EXPECT(!Ladybird::address_bar_nerd_chips(parse_url("https://example.com/"sv), http_response(200, "h2"sv)).load_time.has_value());
    auto blank = Ladybird::address_bar_nerd_chips(parse_url("about:blank"sv), stats);
    EXPECT(!blank.status.has_value() && !blank.load_time.has_value());
    EXPECT(!Ladybird::address_bar_nerd_chips(parse_url("https://example.com/"sv), {}).status.has_value());
}

TEST_CASE(nerd_address_bar_chips_stand_aside_while_editing_and_where_the_field_is_narrow)
{
    Ladybird::AddressBarNerdChipConditions conditions {
        .nerd_mode = true,
        .shows_address_bar_stats = true,
        .is_editing = false,
        .url_is_hidden = false,
        .shows_host_only = false,
        .field_width = 600,
    };
    EXPECT(Ladybird::address_bar_nerd_chips_are_allowed(conditions));

    auto with = [&](auto change) {
        auto changed = conditions;
        change(changed);
        return Ladybird::address_bar_nerd_chips_are_allowed(changed);
    };
    EXPECT(!with([](auto& c) { c.nerd_mode = false; }));
    EXPECT(!with([](auto& c) { c.shows_address_bar_stats = false; }));
    EXPECT(!with([](auto& c) { c.is_editing = true; }));
    EXPECT(!with([](auto& c) { c.url_is_hidden = true; }));
    EXPECT(!with([](auto& c) { c.shows_host_only = true; }));
    EXPECT(!with([](auto& c) { c.field_width = 419; }));
    EXPECT(with([](auto& c) { c.field_width = 420; }));
}

TEST_CASE(nerd_address_tooltip_shows_the_full_address_its_port_and_an_idn_in_both_forms)
{
    auto tooltip = Ladybird::address_bar_nerd_url_tooltip(parse_url("https://user:secret@xn--bcher-kva.de:8443/a/b?c=d#e"sv));
    VERIFY(tooltip.has_value());
    EXPECT_EQ(*tooltip, "https://xn--bcher-kva.de:8443/a/b?c=d#e\nHost: bücher.de\nPunycode: xn--bcher-kva.de\nPort: 8443"sv);

    EXPECT_EQ(*Ladybird::address_bar_nerd_url_tooltip(parse_url("http://example.com/"sv)), "http://example.com/\nPort: 80 (default for http)"sv);
    EXPECT_EQ(*Ladybird::address_bar_nerd_url_tooltip(parse_url("about:blank"sv)), "about:blank"sv);

    // The tooltip of a very long address, such as a data: URL, stops at a length that can still be read.
    StringBuilder long_url;
    long_url.append("data:text/plain,"sv);
    for (size_t i = 0; i < 5000; ++i)
        long_url.append('a');
    auto long_tooltip = Ladybird::address_bar_nerd_url_tooltip(parse_url(long_url.string_view()));
    EXPECT(long_tooltip->ends_with_bytes("…"sv));
    EXPECT_EQ(Utf8View { *long_tooltip }.length(), 2049u);
}

TEST_CASE(nerd_zoom_and_blocked_request_texts)
{
    EXPECT_EQ(Ladybird::address_bar_nerd_zoom_text(1.25, 2.0), "125% zoom · 2.50x effective DPR"sv);
    EXPECT_EQ(Ladybird::address_bar_nerd_zoom_text(0.9, 1.0), "90% zoom · 0.90x effective DPR"sv);
    EXPECT_EQ(Ladybird::nerd_blocked_requests_text(1), "1 request blocked"sv);
    EXPECT_EQ(Ladybird::nerd_blocked_requests_text(1234), "1,234 requests blocked"sv);
}

TEST_CASE(nerd_suggestion_tags_name_the_source_and_the_history_figures_carried_with_the_row)
{
    WebView::AutocompleteSuggestion history;
    history.source = WebView::AutocompleteSuggestionSource::History;
    history.text = "https://example.com/"_string;
    history.history_visit_count = 12;
    history.history_decayed_visit_score = 3.44;

    auto tag = Ladybird::nerd_suggestion_tag(history, true);
    VERIFY(tag.has_value());
    EXPECT_EQ(tag->text, "HIST · 12 visits · 3.4"sv);
    EXPECT_EQ(tag->accessible_description, "From history, 12 visits, decayed score 3.4"sv);
    EXPECT_EQ(Ladybird::nerd_suggestion_tag(history, false)->text, "HIST"sv);

    history.history_visit_count = 1;
    history.history_decayed_visit_score = {};
    EXPECT_EQ(Ladybird::nerd_suggestion_tag(history, true)->text, "HIST · 1 visit"sv);

    using enum WebView::AutocompleteSuggestionSource;
    EXPECT_EQ(Ladybird::nerd_suggestion_source_badge(Bookmark), "BM"sv);
    EXPECT_EQ(Ladybird::nerd_suggestion_source_badge(Adaptive), "HIST"sv);
    EXPECT_EQ(Ladybird::nerd_suggestion_source_badge(Search), "SEARCH"sv);
    EXPECT_EQ(Ladybird::nerd_suggestion_source_badge(RemoteURL), "SEARCH"sv);
    EXPECT_EQ(Ladybird::nerd_suggestion_source_badge(ChooseSearchEngine), "SEARCH"sv);
    EXPECT_EQ(Ladybird::nerd_suggestion_source_badge(LiteralURL), "URL"sv);
    EXPECT_EQ(Ladybird::nerd_suggestion_source_badge(WebUI), "URL"sv);
}

TEST_CASE(nerd_mode_chips_show_the_response_at_rest_and_keep_their_width)
{
    auto settings = WebView::Settings::create_from_json(JsonObject {});
    QWidget window;
    window.resize(800, 60);
    Ladybird::LocationEdit field(&window, settings, make<EmptySuggestionProvider>());
    field.setGeometry(0, 0, 700, 28);

    Ladybird::AddressBarNerdInputs inputs;
    inputs.navigation = http_response(200, "h2"sv);
    inputs.navigation->load_event_ms = 412;
    inputs.blocked_request_count = 37;
    inputs.zoom_level = 1.25;
    inputs.device_pixel_ratio = 2;
    size_t requests = 0;
    field.nerd_inputs_provider = [&] {
        ++requests;
        return inputs;
    };
    auto* zoom = new QAction("125%", &field);
    zoom->setToolTip("Reset zoom level");
    field.set_zoom_action(zoom);

    window.show();
    window.activateWindow();
    QCoreApplication::processEvents();
    field.clearFocus();
    field.set_url(parse_url("https://example.com/"sv));

    auto* status = field.findChild<QWidget*>("LadybirdLocationNerdStatus");
    auto* load_time = field.findChild<QWidget*>("LadybirdLocationNerdLoadTime");
    auto* zoom_button = field.findChild<QToolButton*>("LadybirdLocationZoomIndicator");
    auto* site_settings = field.findChild<QToolButton*>("LadybirdLocationIcon");
    VERIFY(status && load_time && zoom_button && site_settings);

    // Off, nothing is asked of the tab, and nothing shows.
    EXPECT_EQ(requests, 0u);
    EXPECT(status->isHidden());
    EXPECT(load_time->isHidden());
    EXPECT(field.toolTip().isEmpty());
    EXPECT(zoom_button->toolTip() == QStringLiteral("Reset zoom level"));
    EXPECT(site_settings->toolTip() == QStringLiteral("Site settings"));
    QWidget& field_widget = field;
    auto minimum_width = field_widget.minimumSizeHint().width();
    auto preferred_width = field_widget.sizeHint().width();

    settings.set_nerd_mode(true);
    EXPECT(field.shows_nerd_address_bar_stats());
    EXPECT(!status->isHidden());
    EXPECT(!load_time->isHidden());
    EXPECT(status->accessibleName() == QStringLiteral("HTTP/2, status 200"));
    EXPECT(load_time->toolTip().startsWith(QStringLiteral("Loaded in 412 ms")));
    EXPECT(load_time->accessibleDescription() == load_time->toolTip());
    EXPECT(field.toolTip() == QStringLiteral("https://example.com/\nPort: 443 (default for https)"));
    EXPECT(zoom_button->toolTip() == QStringLiteral("Reset zoom level\n125% zoom · 2.50x effective DPR"));
    EXPECT(site_settings->toolTip() == QStringLiteral("Site settings\nContent blocker: 37 requests blocked"));
    // The chips never make the field ask for more room, and stand before the zoom chip, the text ending before them.
    EXPECT_EQ(field_widget.minimumSizeHint().width(), minimum_width);
    EXPECT_EQ(field_widget.sizeHint().width(), preferred_width);
    EXPECT(status->geometry().right() < load_time->geometry().left());
    EXPECT(load_time->geometry().right() < zoom_button->geometry().left());
    // NB: The style sheet pads the field's text by 8 px inside its 1 px border, and the text margins add to that.
    EXPECT(field.width() - 1 - 8 - field.textMargins().right() <= status->geometry().left());

    // Another response keeps the chip's width, so the address doesn't move.
    auto status_width = status->width();
    auto load_time_width = load_time->width();
    inputs.navigation = http_response(404, "http/1.1"sv);
    inputs.navigation->load_event_ms = 9'400;
    field.nerd_stats_did_change();
    EXPECT_EQ(status->width(), status_width);
    EXPECT_EQ(load_time->width(), load_time_width);
    EXPECT(status->accessibleName() == QStringLiteral("HTTP/1.1, status 404"));

    // While the address is edited, the chips and the address's tooltip stand aside.
    field.setFocus();
    QCoreApplication::processEvents();
    EXPECT(field.is_editing_location());
    EXPECT(status->isHidden());
    EXPECT(load_time->isHidden());
    EXPECT(field.toolTip().isEmpty());
    field.clearFocus();
    QCoreApplication::processEvents();
    EXPECT(!status->isHidden());

    // A narrow field, or one that shows only the host, keeps the address readable instead.
    field.resize(400, 28);
    EXPECT(status->isHidden());
    EXPECT(load_time->isHidden());
    field.resize(700, 28);
    EXPECT(!status->isHidden());
    field.set_shows_host_only(true);
    EXPECT(status->isHidden());
    field.set_shows_host_only(false);
    EXPECT(!status->isHidden());

    // The address bar's figures can be turned off on their own.
    settings.set_config_variable(WebView::ConfigVariableID::NerdModeShowAddressBarStats, JsonValue { false });
    EXPECT(!field.shows_nerd_address_bar_stats());
    EXPECT(status->isHidden());
    EXPECT(field.toolTip().isEmpty());
    settings.set_config_variable(WebView::ConfigVariableID::NerdModeShowAddressBarStats, JsonValue { true });
    EXPECT(!status->isHidden());

    // Dropped figures, as on a new document, and a page that isn't HTTP take the chips away.
    inputs.navigation = {};
    field.nerd_stats_did_change();
    EXPECT(status->isHidden());
    EXPECT(load_time->isHidden());
    inputs.navigation = http_response(200, "h2"sv);
    field.nerd_stats_did_change();
    EXPECT(!status->isHidden());
    field.set_url(URL::about_blank());
    EXPECT(status->isHidden());

    // Off again, the field is as it was.
    field.set_url(parse_url("https://example.com/"sv));
    EXPECT(!status->isHidden());
    settings.set_nerd_mode(false);
    EXPECT(status->isHidden());
    EXPECT(load_time->isHidden());
    EXPECT(field.toolTip().isEmpty());
    EXPECT(zoom_button->toolTip() == QStringLiteral("Reset zoom level"));
    EXPECT(site_settings->toolTip() == QStringLiteral("Site settings"));
    requests = 0;
    field.nerd_stats_did_change();
    field.resize(690, 28);
    EXPECT_EQ(requests, 0u);
}

TEST_CASE(nerd_suggestion_tags_show_history_figures_only_when_asked)
{
    QWidget window;
    window.resize(600, 300);
    auto* host = new QWidget(&window);
    host->setGeometry(0, 40, 600, 260);
    new QVBoxLayout(host);
    auto* anchor = new QLineEdit(&window);
    anchor->setGeometry(0, 0, 600, 28);

    Ladybird::Autocomplete autocomplete(anchor);
    autocomplete.set_host(host);
    window.show();
    QCoreApplication::processEvents();

    WebView::AutocompleteSuggestion history;
    history.source = WebView::AutocompleteSuggestionSource::History;
    history.text = "https://example.com/"_string;
    history.history_visit_count = 12;
    history.history_decayed_visit_score = 3.4;
    WebView::AutocompleteSuggestion bookmark;
    bookmark.source = WebView::AutocompleteSuggestionSource::Bookmark;
    bookmark.text = "https://ladybird.org/"_string;

    autocomplete.show_with_suggestions({ history, bookmark }, 0);
    auto* list = host->findChild<QListView*>("LadybirdAutocompleteList");
    VERIFY(list);
    auto description = [&](int row) { return list->model()->index(row, 0).data(Qt::AccessibleDescriptionRole).toString(); };
    EXPECT(description(0).isEmpty());

    autocomplete.set_nerd_tags(Ladybird::Autocomplete::NerdTags::SourceAndHistoryFigures);
    EXPECT(description(0) == QStringLiteral("From history, 12 visits, decayed score 3.4"));
    EXPECT(description(1) == QStringLiteral("Bookmark"));

    // Where the history is not the field's own scope's, as in a private window, only the source shows.
    autocomplete.set_nerd_tags(Ladybird::Autocomplete::NerdTags::Source);
    EXPECT(description(0) == QStringLiteral("From history"));
    autocomplete.show_with_suggestions({ history }, 0);
    EXPECT(description(0) == QStringLiteral("From history"));

    autocomplete.set_nerd_tags(Ladybird::Autocomplete::NerdTags::None);
    EXPECT(description(0).isEmpty());
    // NB: Painting the rows with tags must not fail; the list is shown on the offscreen platform.
    list->viewport()->repaint();
}
