/*
 * Copyright (c) 2026, Tim Flynn <trflynn89@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/NeverDestroyed.h>
#include <AK/String.h>
#include <AK/StringBuilder.h>
#include <AK/Vector.h>
#include <LibCore/BrowserVersion.h>
#include <LibCore/System.h>
#include <LibPrivacy/Identity/Types.h>
#include <LibWebCommon/Loader/UserAgent.h>
#include <LibWebView/BuildInformation.h>
#include <LibWebView/ProcessManager.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserTelemetry.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/VersionPage.h>

#include <QObject>
#include <QtGlobal>

namespace Ladybird {

static Vector<VersionPage*>& live_version_pages()
{
    static NeverDestroyed<Vector<VersionPage*>> pages;
    return *pages;
}

static JsonObject serialize_mark_palette(Theme::PageMarkColors const& colors)
{
    auto hex = [](QColor const& color) {
        return MUST(String::formatted("#{:02x}{:02x}{:02x}", color.red(), color.green(), color.blue()));
    };
    JsonObject palette;
    palette.set("light"_string, hex(colors.light));
    palette.set("back"_string, hex(colors.back));
    palette.set("mid"_string, hex(colors.mid));
    palette.set("deep"_string, hex(colors.deep));
    palette.set("bird"_string, hex(colors.bird));
    palette.set("shadow"_string, hex(colors.shadow));
    palette.set("solid"_string, hex(colors.solid));
    return palette;
}

static JsonObject mark_colors_json()
{
    JsonObject mark_colors;
    mark_colors.set("light"_string, serialize_mark_palette(Theme::page_mark_colors(false)));
    mark_colors.set("dark"_string, serialize_mark_palette(Theme::page_mark_colors(true)));
    return mark_colors;
}

String version_system_report(VersionNerdDiagnostics const& diagnostics, IncludeLocalDetails include_local_details)
{
    StringBuilder builder;
    auto line = [&](StringView label, StringView value) {
        if (!value.is_empty())
            builder.appendff("{}: {}\n", label, value);
    };

    builder.appendff("{} {} ({})\n", diagnostics.product, diagnostics.version, diagnostics.commit);
    line("Build"sv, diagnostics.build_configuration);
    line("Channel"sv, diagnostics.release_channel);
    builder.appendff("Platform: {}, {}\n", diagnostics.platform, diagnostics.arch);
    if (diagnostics.qt_runtime_version == diagnostics.qt_build_version)
        line("Qt"sv, diagnostics.qt_runtime_version);
    else
        builder.appendff("Qt: {} (built with {})\n", diagnostics.qt_runtime_version, diagnostics.qt_build_version);
    line("Painting"sv, diagnostics.gpu_painting ? "GPU"sv : "CPU"sv);
    line("Sandbox"sv, diagnostics.sandbox_enabled ? "Enabled"sv : "Disabled"sv);
    line("SQL database"sv, diagnostics.uses_sql_database ? "Enabled"sv : "Disabled"sv);
    line("Scope"sv, diagnostics.scope);
    if (diagnostics.live_summary.has_value())
        line("Browser"sv, *diagnostics.live_summary);
    if (diagnostics.process_breakdown.has_value())
        line("Processes"sv, *diagnostics.process_breakdown);
    if (diagnostics.tabs.has_value())
        line("Tabs"sv, *diagnostics.tabs);

    if (include_local_details == IncludeLocalDetails::Yes) {
        if (diagnostics.presentation_gpu_device.has_value())
            line("Presentation GPU"sv, *diagnostics.presentation_gpu_device);
        if (diagnostics.profile_is_temporary)
            builder.appendff("Profile: {} (temporary)\n", diagnostics.profile_identifier);
        else
            line("Profile"sv, diagnostics.profile_identifier);
        line("Identity"sv, diagnostics.identity);
        line("Data directory"sv, diagnostics.data_directory);
        line("Config directory"sv, diagnostics.config_directory);
        line("Executable path"sv, diagnostics.executable_path);
        line("Command line"sv, diagnostics.command_line);
    }

    return MUST(String::from_utf8(builder.string_view().trim_whitespace(TrimMode::Right)));
}

VersionPage::VersionPage(Hub::WebUIPageContext const& context)
    : WebUIPage(context.web_ui_id)
    , m_context(context)
{
    live_version_pages().append(this);
    m_telemetry_connection = QObject::connect(&BrowserTelemetry::the(), &BrowserTelemetry::browser_telemetry_changed, &BrowserTelemetry::the(), [this] {
        send_live_diagnostics();
    });
}

VersionPage::~VersionPage()
{
    QObject::disconnect(m_telemetry_connection);
    live_version_pages().remove_all_matching([this](VersionPage* page) { return page == this; });
}

void VersionPage::notify_accent_changed()
{
    auto colors = mark_colors_json();
    for (auto* page : live_version_pages())
        page->send_message("markColorChanged"_string, colors);
}

void VersionPage::received_message(String const& name, JsonValue const&)
{
    if (name == "loadVersionInfo"sv)
        load_version_info();
    else if (name == "loadNerdDiagnostics"sv)
        send_diagnostics();
}

void VersionPage::nerd_mode_changed()
{
    // NB: The page asks for the card's figures itself once it hears that Nerd Mode is on.
    update_interest();
    WebUIPage::nerd_mode_changed();
}

Tab* VersionPage::owning_tab() const
{
    if (m_context.view_id == 0)
        return nullptr;
    auto* window = Application::the().window_of_view_id(m_context.view_id);
    if (!window)
        return nullptr;
    Tab* found = nullptr;
    window->for_each_tab([&](Tab& tab) {
        if (tab.is_loaded() && tab.view().view_id() == m_context.view_id)
            found = &tab;
    });
    return found;
}

bool VersionPage::is_visible() const
{
    auto* tab = owning_tab();
    return tab && tab->view().published_system_visibility_state() == Web::HTML::VisibilityState::Visible;
}

// NB: NerdTelemetry::scope_of(Tab) builds a tab's scope from its identity as the Hub names it, so the tabs of this
//     page's session are counted by the same scope, whatever it calls the default identity.
NerdScope VersionPage::inventory_scope() const
{
    return NerdScope::from(m_context.is_private, m_context.identity_id);
}

NerdScope VersionPage::scope() const
{
    // NB: The Hub names the default identity "default", which is no named identity.
    StringView identity_id = m_context.identity_id;
    if (identity_id == Privacy::DEFAULT_IDENTITY_ID)
        identity_id = {};
    return NerdScope::from(m_context.is_private, identity_id);
}

void VersionPage::update_interest()
{
    if (!nerd_mode_enabled()) {
        m_interest.reset();
        return;
    }
    if (m_interest.is_held())
        return;
    if (auto* tab = owning_tab())
        m_interest = NerdTelemetry::the().register_tab_interest(*tab, WebView::NerdStatsDemand::BrowserSummary);
}

static String scope_kind_label(NerdScopeKind kind)
{
    switch (kind) {
    case NerdScopeKind::Default:
        return "Default identity"_string;
    case NerdScopeKind::NamedIdentity:
        return "Named identity"_string;
    case NerdScopeKind::Private:
        return "Private"_string;
    }
    VERIFY_NOT_REACHED();
}

static String format_cpu(double percent)
{
    return MUST(String::formatted("{:.1f}%", percent));
}

VersionNerdDiagnostics VersionPage::diagnostics() const
{
    auto from_literal = [](char const* text) { return String::from_utf8_without_validation({ text, __builtin_strlen(text) }); };
    auto& application = Application::the();

    VersionNerdDiagnostics diagnostics;
    diagnostics.product = from_literal(BROWSER_PRODUCT_NAME);
    diagnostics.version = from_literal(BROWSER_VERSION);
    diagnostics.commit = String::from_utf8_without_validation(WebView::LADYBIRD_COMMIT.bytes());
    diagnostics.build_configuration = from_literal(BROWSER_BUILD_CONFIGURATION);
    diagnostics.release_channel = from_literal(BROWSER_RELEASE_CHANNEL);
    diagnostics.platform = from_literal(OS_STRING);
    diagnostics.arch = from_literal(CPU_STRING);
    diagnostics.qt_runtime_version = from_literal(qVersion());
    diagnostics.qt_build_version = from_literal(QT_VERSION_STR);
    diagnostics.gpu_painting = application.gpu_painting_enabled();
    if (auto device = application.presentation_gpu_device(); device.has_value())
        diagnostics.presentation_gpu_device = MUST(String::from_byte_string(device->to_byte_string()));
    diagnostics.sandbox_enabled = Application::browser_options().disable_sandbox == WebView::DisableSandbox::No;
    diagnostics.uses_sql_database = application.uses_sql_database();
    diagnostics.scope = scope_kind_label(scope().kind);
    diagnostics.identity = nerd_scope_label(scope());

    diagnostics.profile_identifier = String::from_utf8_with_replacement_character(application.profile_identifier());
    diagnostics.profile_is_temporary = application.profile_is_temporary();
    diagnostics.data_directory = String::from_utf8_with_replacement_character(application.data_directory());
    diagnostics.config_directory = String::from_utf8_with_replacement_character(application.config_directory());
    if (auto path = Core::System::current_executable_path(); !path.is_error())
        diagnostics.executable_path = String::from_utf8_with_replacement_character(path.value());
    diagnostics.command_line = application.command_line();

    auto current_scope = scope();
    if (auto snapshot = NerdTelemetry::scoped_browser_telemetry_for(current_scope.kind); snapshot.has_value()) {
        if (snapshot->total_process_count > 0) {
            diagnostics.live_summary = MUST(String::formatted("{}{} RAM · {} CPU · {} processes{}",
                snapshot->is_partial ? "≥"sv : ""sv,
                WebView::format_performance_bytes(snapshot->total_memory_bytes),
                format_cpu(snapshot->total_cpu_percent),
                snapshot->total_process_count,
                snapshot->is_partial ? " (partial)"sv : ""sv));
        }
        diagnostics.process_breakdown = nerd_process_type_breakdown_text(*snapshot, current_scope.kind);
    }
    auto inventory = NerdTelemetry::tab_inventory(inventory_scope());
    diagnostics.tabs = MUST(String::formatted("{} ({} loaded, {} not loaded, {} discarded)", inventory.total, inventory.loaded, inventory.deferred, inventory.discarded));
    return diagnostics;
}

JsonObject VersionPage::diagnostics_json(VersionNerdDiagnostics const& diagnostics) const
{
    JsonObject object;
    object.set("commit"sv, diagnostics.commit);
    object.set("buildConfiguration"sv, diagnostics.build_configuration);
    object.set("releaseChannel"sv, diagnostics.release_channel);
    object.set("qtRuntimeVersion"sv, diagnostics.qt_runtime_version);
    object.set("qtBuildVersion"sv, diagnostics.qt_build_version);
    object.set("gpuPainting"sv, diagnostics.gpu_painting);
    if (diagnostics.presentation_gpu_device.has_value())
        object.set("presentationGpuDevice"sv, *diagnostics.presentation_gpu_device);
    object.set("sandboxEnabled"sv, diagnostics.sandbox_enabled);
    object.set("usesSqlDatabase"sv, diagnostics.uses_sql_database);
    object.set("scope"sv, diagnostics.scope);
    object.set("identity"sv, diagnostics.identity);
    object.set("commandLine"sv, diagnostics.command_line);
    object.set("profileIdentifier"sv, diagnostics.profile_identifier);
    object.set("profileIsTemporary"sv, diagnostics.profile_is_temporary);
    object.set("dataDirectory"sv, diagnostics.data_directory);
    object.set("configDirectory"sv, diagnostics.config_directory);
    object.set("executablePath"sv, diagnostics.executable_path);

    // The live figures, which a scope that may not show them leaves out.
    JsonObject live;
    auto current_scope = scope();
    if (auto snapshot = NerdTelemetry::scoped_browser_telemetry_for(current_scope.kind); snapshot.has_value() && snapshot->total_process_count > 0) {
        auto policy = nerd_scope_policy(current_scope.kind);
        if (policy.browser_totals) {
            live.set("memory"sv, WebView::format_performance_bytes(snapshot->total_memory_bytes));
            live.set("cpu"sv, format_cpu(snapshot->total_cpu_percent));
            live.set("processCount"sv, snapshot->total_process_count);
            live.set("isPartial"sv, snapshot->is_partial);
        }
        if (policy.process_type_breakdown) {
            JsonArray types;
            for (auto const& type : snapshot->by_process_type) {
                JsonObject row;
                row.set("type"sv, WebView::process_name_from_type(type.type));
                row.set("count"sv, type.count);
                row.set("memory"sv, WebView::format_performance_bytes(type.memory_bytes));
                row.set("cpu"sv, format_cpu(type.cpu_percent));
                types.must_append(move(row));
            }
            live.set("byType"sv, move(types));
        }
        if (snapshot->http_disk_cache_bytes.has_value())
            live.set("diskCache"sv, WebView::format_performance_bytes(*snapshot->http_disk_cache_bytes));
    }
    auto inventory = NerdTelemetry::tab_inventory(inventory_scope());
    JsonObject tabs;
    tabs.set("total"sv, inventory.total);
    tabs.set("loaded"sv, inventory.loaded);
    tabs.set("deferred"sv, inventory.deferred);
    tabs.set("discarded"sv, inventory.discarded);
    live.set("tabs"sv, move(tabs));
    object.set("live"sv, move(live));

    // Both forms of the report are ready before the click, as copying needs the click's activation.
    object.set("systemReport"sv, version_system_report(diagnostics, IncludeLocalDetails::No));
    object.set("systemReportWithLocalDetails"sv, version_system_report(diagnostics, IncludeLocalDetails::Yes));
    return object;
}

void VersionPage::send_diagnostics()
{
    if (!nerd_mode_enabled())
        return;
    update_interest();
    send_message("nerdDiagnostics"_string, diagnostics_json(diagnostics()));
}

// NB: The browser summary arrives once a second while any surface asks for it, so a page that is hidden ignores it
//     rather than receiving it.
void VersionPage::send_live_diagnostics()
{
    if (is_visible())
        send_diagnostics();
}

void VersionPage::load_version_info()
{
    static NeverDestroyed<String> browser_name = String::from_utf8_without_validation({ BROWSER_BRAND_NAME, __builtin_strlen(BROWSER_BRAND_NAME) });
    static NeverDestroyed<String> engine_name = String::from_utf8_without_validation({ BROWSER_ENGINE_NAME, __builtin_strlen(BROWSER_ENGINE_NAME) });
    static NeverDestroyed<String> engine_version = String::from_utf8_without_validation({ BROWSER_COMPATIBILITY_VERSION, __builtin_strlen(BROWSER_COMPATIBILITY_VERSION) });
    static NeverDestroyed<String> internal_name = String::from_utf8_without_validation({ BROWSER_INTERNAL_NAME, __builtin_strlen(BROWSER_INTERNAL_NAME) });
    static NeverDestroyed<String> browser_version = String::from_utf8_without_validation({ BROWSER_VERSION, __builtin_strlen(BROWSER_VERSION) });
    static NeverDestroyed<String> release_stage = String::from_utf8_without_validation({ BROWSER_RELEASE_STAGE, __builtin_strlen(BROWSER_RELEASE_STAGE) });
    static NeverDestroyed<String> release_channel = String::from_utf8_without_validation({ BROWSER_RELEASE_CHANNEL, __builtin_strlen(BROWSER_RELEASE_CHANNEL) });
    static NeverDestroyed<String> product_name = String::from_utf8_without_validation({ BROWSER_PRODUCT_NAME, __builtin_strlen(BROWSER_PRODUCT_NAME) });
    static NeverDestroyed<String> browser_commit = String::from_utf8_without_validation(WebView::LADYBIRD_COMMIT.bytes());
    static NeverDestroyed<String> arch = String::from_utf8_without_validation({ CPU_STRING, __builtin_strlen(CPU_STRING) });
    static NeverDestroyed<String> platform_name = String::from_utf8_without_validation({ OS_STRING, __builtin_strlen(OS_STRING) });
    static NeverDestroyed<String> command_line = Application::the().command_line();
    static NeverDestroyed<String> executable_path = MUST(String::from_byte_string(MUST(Core::System::current_executable_path())));

    JsonObject version_info;
    version_info.set("browserName"_string, *browser_name);
    version_info.set("engineName"_string, *engine_name);
    version_info.set("engineVersion"_string, *engine_version);
    version_info.set("internalName"_string, *internal_name);
    version_info.set("browserVersion"_string, *browser_version);
    version_info.set("releaseStage"_string, *release_stage);
    version_info.set("releaseChannel"_string, *release_channel);
    version_info.set("isReleaseBuild"_string, static_cast<bool>(BROWSER_IS_RELEASE_BUILD));
    version_info.set("isFinalRelease"_string, static_cast<bool>(BROWSER_IS_FINAL_RELEASE));
    version_info.set("productName"_string, *product_name);
    version_info.set("browserCommit"_string, *browser_commit);
    version_info.set("arch"_string, *arch);
    version_info.set("platformName"_string, *platform_name);
    version_info.set("commandLine"_string, *command_line);
    version_info.set("executablePath"_string, *executable_path);
    version_info.set("markColors"_string, mark_colors_json());
    include_nerd_mode(version_info);

    send_message("renderVersionInfo"_string, move(version_info));

    // The page asks for the card's figures itself when this says Nerd Mode is on, which this interest keeps current.
    update_interest();
}

}
