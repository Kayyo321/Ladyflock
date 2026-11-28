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

using WebView::ConfigVariableID;

static ByteString settings_path()
{
    return LexicalPath::join(Core::StandardPaths::tempfile_directory(), ByteString::formatted("test-nerd-mode-settings-{}.json", Core::System::getpid())).string();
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

    virtual void nerd_mode_changed() override { ++nerd_mode_changes; }
    virtual void appearance_changed() override { ++appearance_changes; }
    virtual void config_variable_changed(ConfigVariableID id) override
    {
        if (id == ConfigVariableID::NerdModeSampleIntervalMs)
            ++sample_interval_changes;
    }

    size_t nerd_mode_changes { 0 };
    size_t appearance_changes { 0 };
    size_t sample_interval_changes { 0 };
};

}

TEST_CASE(nerd_mode_is_off_by_default)
{
    auto settings = settings_from_json("{}"sv);
    EXPECT(!settings.nerd_mode());

    auto json = settings.serialize_json();
    EXPECT_EQ(json.as_object().get_bool("nerdMode"sv), false);
}

TEST_CASE(nerd_mode_config_variables_have_their_defaults)
{
    auto settings = settings_from_json("{}"sv);
    EXPECT(settings.config_variable_as_bool(ConfigVariableID::NerdModeShowToolbarStrip));
    EXPECT(settings.config_variable_as_bool(ConfigVariableID::NerdModeShowTabBadges));
    EXPECT(settings.config_variable_as_bool(ConfigVariableID::NerdModeShowAddressBarStats));
    EXPECT(settings.config_variable_as_bool(ConfigVariableID::NerdModeCollectRendererStats));
    EXPECT_EQ(settings.config_variable_as_integer<u32>(ConfigVariableID::NerdModeSampleIntervalMs), 500u);
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 500u);

    EXPECT_EQ(WebView::config_variable_definition(ConfigVariableID::NerdModeShowToolbarStrip).name, "nerd_mode.show_toolbar_strip"sv);
    EXPECT_EQ(WebView::config_variable_definition(ConfigVariableID::NerdModeShowTabBadges).name, "nerd_mode.show_tab_badges"sv);
    EXPECT_EQ(WebView::config_variable_definition(ConfigVariableID::NerdModeShowAddressBarStats).name, "nerd_mode.show_address_bar_stats"sv);
    EXPECT_EQ(WebView::config_variable_definition(ConfigVariableID::NerdModeCollectRendererStats).name, "nerd_mode.collect_renderer_stats"sv);
    EXPECT_EQ(WebView::config_variable_definition(ConfigVariableID::NerdModeSampleIntervalMs).name, "nerd_mode.sample_interval_ms"sv);

    // NB: The definitions are looked up by ID, so each one must be where its ID says.
    for (auto const& variable : WebView::config_variable_definitions())
        EXPECT(WebView::config_variable_id_from_name(variable.name) == variable.id);
}

TEST_CASE(nerd_mode_and_its_config_variables_are_persistent)
{
    remove_settings_file();

    {
        auto settings = WebView::Settings::create(settings_path());
        settings.set_nerd_mode(true);
        settings.set_config_variable(ConfigVariableID::NerdModeShowToolbarStrip, false);
        settings.set_config_variable(ConfigVariableID::NerdModeShowTabBadges, false);
        settings.set_config_variable(ConfigVariableID::NerdModeShowAddressBarStats, false);
        settings.set_config_variable(ConfigVariableID::NerdModeCollectRendererStats, false);
        settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, 1000);
    }

    {
        auto settings = WebView::Settings::create(settings_path());
        EXPECT(settings.nerd_mode());
        EXPECT(!settings.config_variable_as_bool(ConfigVariableID::NerdModeShowToolbarStrip));
        EXPECT(!settings.config_variable_as_bool(ConfigVariableID::NerdModeShowTabBadges));
        EXPECT(!settings.config_variable_as_bool(ConfigVariableID::NerdModeShowAddressBarStats));
        EXPECT(!settings.config_variable_as_bool(ConfigVariableID::NerdModeCollectRendererStats));
        EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 1000u);
        settings.set_nerd_mode(false);
    }

    auto settings = WebView::Settings::create(settings_path());
    EXPECT(!settings.nerd_mode());
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 1000u);
    remove_settings_file();
}

TEST_CASE(nerd_mode_round_trips_through_json)
{
    auto settings = settings_from_json(R"({"nerdMode":true,"configVariables":{"nerd_mode.show_tab_badges":false,"nerd_mode.sample_interval_ms":750}})"sv);
    EXPECT(settings.nerd_mode());
    EXPECT(!settings.config_variable_as_bool(ConfigVariableID::NerdModeShowTabBadges));
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 750u);

    auto copy = WebView::Settings::create_from_json(settings.serialize_json());
    EXPECT(copy.nerd_mode());
    EXPECT(!copy.config_variable_as_bool(ConfigVariableID::NerdModeShowTabBadges));
    EXPECT_EQ(copy.nerd_mode_sample_interval_ms(), 750u);
    EXPECT(copy.serialize_json().equals(settings.serialize_json()));
}

TEST_CASE(a_non_boolean_saved_value_leaves_nerd_mode_off)
{
    remove_settings_file();
    write_settings_file(R"({"nerdMode":"yes"})"sv);

    auto settings = WebView::Settings::create(settings_path());
    EXPECT(!settings.nerd_mode());
    remove_settings_file();
}

TEST_CASE(nerd_mode_notifies_once_per_change_and_not_of_appearance)
{
    auto settings = settings_from_json("{}"sv);
    Observer observer(settings);

    settings.set_nerd_mode(true);
    EXPECT_EQ(observer.nerd_mode_changes, 1u);

    // Setting what is already set is no change.
    settings.set_nerd_mode(true);
    EXPECT_EQ(observer.nerd_mode_changes, 1u);

    // The Hub sends a change back with the value it already has here.
    settings.replace_with_json(settings.serialize_json(), WebView::Settings::PersistChange::No);
    EXPECT_EQ(observer.nerd_mode_changes, 1u);

    // A change made in the other process arrives as new settings.
    auto json = settings.serialize_json();
    json.as_object().set("nerdMode"sv, false);
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    EXPECT(!settings.nerd_mode());
    EXPECT_EQ(observer.nerd_mode_changes, 2u);

    json.as_object().set("nerdMode"sv, true);
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    EXPECT(settings.nerd_mode());
    EXPECT_EQ(observer.nerd_mode_changes, 3u);

    // Settings without the key have Nerd Mode off.
    json.as_object().remove("nerdMode"sv);
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    EXPECT(!settings.nerd_mode());
    EXPECT_EQ(observer.nerd_mode_changes, 4u);

    settings.set_nerd_mode(false);
    EXPECT_EQ(observer.nerd_mode_changes, 4u);

    EXPECT_EQ(observer.appearance_changes, 0u);
}

TEST_CASE(nerd_mode_persists_each_change_once)
{
    auto settings = settings_from_json("{}"sv);
    size_t persists = 0;
    settings.on_persist = [&](JsonValue const& json) {
        ++persists;
        EXPECT_EQ(json.as_object().get_bool("nerdMode"sv), settings.nerd_mode());
    };

    settings.set_nerd_mode(true);
    settings.set_nerd_mode(true);
    settings.set_nerd_mode(false);
    EXPECT_EQ(persists, 2u);
}

TEST_CASE(nerd_mode_sample_interval_is_clamped)
{
    auto settings = settings_from_json("{}"sv);
    Observer observer(settings);

    settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, 100);
    EXPECT_EQ(settings.config_variable_as_integer<u32>(ConfigVariableID::NerdModeSampleIntervalMs), 250u);
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 250u);
    EXPECT_EQ(observer.sample_interval_changes, 1u);

    // A value that clamps to the current one is no change.
    settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, 0);
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 250u);
    EXPECT_EQ(observer.sample_interval_changes, 1u);

    settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, 60000);
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 5000u);
    settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, -20);
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 250u);
    settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, 2000);
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 2000u);

    // What is not a whole number of milliseconds is ignored.
    settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, 300.5);
    settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, "1000"sv);
    settings.set_config_variable(ConfigVariableID::NerdModeSampleIntervalMs, true);
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 2000u);

    // Through the name, as about:settings sets it.
    settings.set_config_variable("nerd_mode.sample_interval_ms"sv, JsonValue { 10 });
    EXPECT_EQ(settings.nerd_mode_sample_interval_ms(), 250u);
}

TEST_CASE(a_saved_nerd_mode_sample_interval_is_clamped)
{
    auto too_short = settings_from_json(R"({"configVariables":{"nerd_mode.sample_interval_ms":50}})"sv);
    EXPECT_EQ(too_short.config_variable_as_integer<u32>(ConfigVariableID::NerdModeSampleIntervalMs), 250u);

    auto too_long = settings_from_json(R"({"configVariables":{"nerd_mode.sample_interval_ms":99999}})"sv);
    EXPECT_EQ(too_long.config_variable_as_integer<u32>(ConfigVariableID::NerdModeSampleIntervalMs), 5000u);

    auto not_a_number = settings_from_json(R"({"configVariables":{"nerd_mode.sample_interval_ms":"fast"}})"sv);
    EXPECT_EQ(not_a_number.nerd_mode_sample_interval_ms(), 500u);

    // Settings from the other process are clamped too.
    auto settings = settings_from_json("{}"sv);
    auto json = MUST(JsonValue::from_string(R"({"configVariables":{"nerd_mode.sample_interval_ms":1}})"sv));
    settings.replace_with_json(json, WebView::Settings::PersistChange::No);
    EXPECT_EQ(settings.config_variable_as_integer<u32>(ConfigVariableID::NerdModeSampleIntervalMs), 250u);
}

TEST_CASE(turning_nerd_mode_off_keeps_the_debug_flags)
{
    auto settings = settings_from_json("{}"sv);
    settings.set_config_variable(ConfigVariableID::ShowTabPerformanceMonitor, true);
    settings.set_config_variable(ConfigVariableID::ShowWebContentProcessIDInTabTitle, true);

    settings.set_nerd_mode(true);
    settings.set_nerd_mode(false);
    EXPECT(settings.config_variable_as_bool(ConfigVariableID::ShowTabPerformanceMonitor));
    EXPECT(settings.config_variable_as_bool(ConfigVariableID::ShowWebContentProcessIDInTabTitle));

    // Nor does turning it on set them.
    auto other = settings_from_json("{}"sv);
    other.set_nerd_mode(true);
    EXPECT(!other.config_variable_as_bool(ConfigVariableID::ShowTabPerformanceMonitor));
    EXPECT(!other.config_variable_as_bool(ConfigVariableID::ShowWebContentProcessIDInTabTitle));
    other.set_nerd_mode(false);
    EXPECT(!other.config_variable_as_bool(ConfigVariableID::ShowTabPerformanceMonitor));
}
