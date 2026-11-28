/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/LexicalPath.h>
#include <LibCore/File.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibFileSystem/FileSystem.h>
#include <LibTest/TestCase.h>
#include <LibWebView/Settings.h>

using WebView::AddressBarPosition;

static ByteString settings_path()
{
    return LexicalPath::join(Core::StandardPaths::tempfile_directory(), ByteString::formatted("test-address-bar-position-settings-{}.json", Core::System::getpid())).string();
}

static void remove_settings_file()
{
    if (FileSystem::exists(settings_path()))
        MUST(FileSystem::remove(settings_path(), FileSystem::RecursionMode::Disallowed));
}

static void write_settings_file(StringView contents)
{
    auto file = MUST(Core::File::open(settings_path(), Core::File::OpenMode::Write));
    MUST(file->write_until_depleted(contents.bytes()));
}

static WebView::Settings settings_from_json(StringView json)
{
    return WebView::Settings::create_from_json(MUST(JsonValue::from_string(json)));
}

namespace {

struct Observer : WebView::SettingsObserver {
    explicit Observer(WebView::Settings& settings)
        : SettingsObserver(settings)
    {
    }

    virtual void address_bar_position_changed() override { ++position_changes; }
    virtual void appearance_changed() override { ++appearance_changes; }
    virtual void tab_settings_changed() override { ++tab_settings_changes; }
    virtual void nerd_mode_changed() override { ++nerd_mode_changes; }

    size_t position_changes { 0 };
    size_t appearance_changes { 0 };
    size_t tab_settings_changes { 0 };
    size_t nerd_mode_changes { 0 };
};

}

TEST_CASE(the_address_bar_is_at_the_top_by_default)
{
    auto settings = settings_from_json("{}"sv);
    EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Top);

    auto json = settings.serialize_json();
    EXPECT_EQ(json.as_object().get_string("addressBarPosition"sv), "top"_string);
}

TEST_CASE(address_bar_position_strings)
{
    EXPECT_EQ(WebView::address_bar_position_to_string(AddressBarPosition::Top), "top"sv);
    EXPECT_EQ(WebView::address_bar_position_to_string(AddressBarPosition::Bottom), "bottom"sv);
    EXPECT(WebView::address_bar_position_from_string("top"sv) == AddressBarPosition::Top);
    EXPECT(WebView::address_bar_position_from_string("bottom"sv) == AddressBarPosition::Bottom);
    EXPECT(!WebView::address_bar_position_from_string("Bottom"sv).has_value());
    EXPECT(!WebView::address_bar_position_from_string("left"sv).has_value());
    EXPECT(!WebView::address_bar_position_from_string(""sv).has_value());
}

TEST_CASE(the_address_bar_position_is_persistent)
{
    remove_settings_file();

    {
        auto settings = WebView::Settings::create(settings_path());
        EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Top);
        settings.set_address_bar_position(AddressBarPosition::Bottom);
    }

    {
        auto settings = WebView::Settings::create(settings_path());
        EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Bottom);
        settings.set_address_bar_position(AddressBarPosition::Top);
    }

    auto settings = WebView::Settings::create(settings_path());
    EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Top);
    remove_settings_file();
}

TEST_CASE(a_missing_invalid_or_obsolete_saved_position_is_the_top)
{
    // A profile from before the setting existed.
    remove_settings_file();
    write_settings_file(R"({"tabs":{"verticalTabsEnabled":true}})"sv);
    EXPECT_EQ(WebView::Settings::create(settings_path()).address_bar_position(), AddressBarPosition::Top);

    for (auto json : { R"({"addressBarPosition":"left"})"sv, R"({"addressBarPosition":"BOTTOM"})"sv, R"({"addressBarPosition":1})"sv,
             R"({"addressBarPosition":true})"sv, R"({"addressBarPosition":null})"sv, R"({"addressBarPosition":{"edge":"bottom"}})"sv }) {
        remove_settings_file();
        write_settings_file(json);
        EXPECT_EQ(WebView::Settings::create(settings_path()).address_bar_position(), AddressBarPosition::Top);
        EXPECT_EQ(settings_from_json(json).address_bar_position(), AddressBarPosition::Top);
    }

    remove_settings_file();
}

TEST_CASE(the_address_bar_position_round_trips_through_json)
{
    auto settings = settings_from_json(R"({"addressBarPosition":"bottom"})"sv);
    EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Bottom);

    auto copy = WebView::Settings::create_from_json(settings.serialize_json());
    EXPECT_EQ(copy.address_bar_position(), AddressBarPosition::Bottom);
    EXPECT(copy.serialize_json().equals(settings.serialize_json()));

    // The change between two sets of settings carries the position as a top-level key, as the Hub sends it.
    auto changes = WebView::Settings::changes_between(settings_from_json("{}"sv).serialize_json().as_object(), settings.serialize_json().as_object());
    EXPECT_EQ(changes.get_string("addressBarPosition"sv), "bottom"_string);
}

TEST_CASE(the_address_bar_position_notifies_once_per_change)
{
    auto settings = settings_from_json("{}"sv);
    Observer observer(settings);

    settings.set_address_bar_position(AddressBarPosition::Bottom);
    EXPECT_EQ(observer.position_changes, 1u);

    // Setting what is already set is no change.
    settings.set_address_bar_position(AddressBarPosition::Bottom);
    EXPECT_EQ(observer.position_changes, 1u);

    // The Hub sends a change back with the value it already has here.
    settings.replace_with_json(settings.serialize_json(), WebView::Settings::PersistChange::No);
    EXPECT_EQ(observer.position_changes, 1u);

    // A change made in the other process arrives as new settings.
    auto json = settings.serialize_json();
    json.as_object().set("addressBarPosition"sv, "top"_string);
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Top);
    EXPECT_EQ(observer.position_changes, 2u);

    json.as_object().set("addressBarPosition"sv, "bottom"_string);
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    EXPECT_EQ(observer.position_changes, 3u);

    // Settings without the key, or with a value this version doesn't know, put the field back at the top.
    json.as_object().set("addressBarPosition"sv, "middle"_string);
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Top);
    EXPECT_EQ(observer.position_changes, 4u);
    json.as_object().set("addressBarPosition"sv, "bottom"_string);
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    json.as_object().remove("addressBarPosition"sv);
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Top);
    EXPECT_EQ(observer.position_changes, 6u);

    // Moving the field rebuilds no theme and no tab layout.
    EXPECT_EQ(observer.appearance_changes, 0u);
    EXPECT_EQ(observer.tab_settings_changes, 0u);
    EXPECT_EQ(observer.nerd_mode_changes, 0u);
}

TEST_CASE(the_address_bar_position_persists_each_change_once)
{
    auto settings = settings_from_json("{}"sv);
    size_t persists = 0;
    settings.on_persist = [&](JsonValue const& json) {
        ++persists;
        auto saved = json.as_object().get_string("addressBarPosition"sv);
        EXPECT(saved.has_value() && saved->bytes_as_string_view() == WebView::address_bar_position_to_string(settings.address_bar_position()));
    };

    settings.set_address_bar_position(AddressBarPosition::Bottom);
    settings.set_address_bar_position(AddressBarPosition::Bottom);
    settings.set_address_bar_position(AddressBarPosition::Top);
    EXPECT_EQ(persists, 2u);
}

// Welcome and the other Settings tabs write the settings they own, and the field stays where it is.
TEST_CASE(unrelated_writes_keep_the_address_bar_position)
{
    auto settings = settings_from_json("{}"sv);
    settings.set_address_bar_position(AddressBarPosition::Bottom);
    Observer observer(settings);

    auto tabs = settings.tab_settings();
    tabs.vertical_tabs_enabled = true;
    tabs.everything_in_sidebar = true;
    settings.set_tab_settings(tabs);

    auto appearance = settings.appearance();
    appearance.color_theme = WebView::ColorTheme::Moss;
    settings.set_appearance(appearance);

    settings.set_nerd_mode(true);
    settings.set_nerd_mode(false);

    EXPECT_EQ(settings.address_bar_position(), AddressBarPosition::Bottom);
    EXPECT_EQ(observer.position_changes, 0u);
    EXPECT_EQ(observer.nerd_mode_changes, 2u);
    EXPECT(!settings.nerd_mode());

    // And the other way around: moving the field leaves Nerd Mode and the tab layout alone.
    settings.set_nerd_mode(true);
    settings.set_address_bar_position(AddressBarPosition::Top);
    EXPECT(settings.nerd_mode());
    EXPECT(settings.tab_settings().everything_in_sidebar);
    EXPECT_EQ(observer.nerd_mode_changes, 3u);
    EXPECT_EQ(observer.tab_settings_changes, 1u);
}
