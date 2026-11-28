/*
 * Copyright (c) 2026, Tim Flynn <trflynn89@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/String.h>
#include <Hub/HubClientEndpoint.h>
#include <UI/Qt/NerdTelemetry.h>
#include <UI/Qt/WebUIPage.h>

#include <QMetaObject>

namespace Ladybird {

class Tab;

// What about:version's Nerd Diagnostics card says of this browser (NerdMode.md §5.13), and the live browser-wide figures
// it shows, as the surface's scope may see them.
struct VersionNerdDiagnostics {
    String product;
    String version;
    String commit;
    String build_configuration;
    String release_channel;
    String platform;
    String arch;
    String qt_runtime_version;
    String qt_build_version;
    bool gpu_painting { false };
    // The identity of the GPU the windows present on, which is unique to the machine. Only on platforms that pick one.
    Optional<String> presentation_gpu_device;
    bool sandbox_enabled { true };
    bool uses_sql_database { true };
    // The kind of session the page shows, as "Default identity", "Named identity" or "Private".
    String scope;

    // Local details, which identify this computer or its user, or can carry URLs.
    String profile_identifier;
    // The named identity's ID, as nerd_scope_label() gives it.
    String identity;
    bool profile_is_temporary { false };
    String data_directory;
    String config_directory;
    String executable_path;
    String command_line;

    // The live lines, while there is a sample the scope may show.
    Optional<String> live_summary;
    Optional<String> process_breakdown;
    Optional<String> tabs;
};

enum class IncludeLocalDetails : u8 {
    No,
    Yes,
};

// The text "Copy system report" copies. By default it is safe to share: it leaves out the command line, which can carry
// URLs with credentials and queries, every path, the profile's name and the GPU's machine-unique identity. They are
// included only when the user chooses to.
String version_system_report(VersionNerdDiagnostics const&, IncludeLocalDetails);

class VersionPage final : public WebUIPage {
public:
    explicit VersionPage(Hub::WebUIPageContext const&);
    virtual ~VersionPage() override;

    virtual void received_message(String const& name, JsonValue const& data) override;
    virtual void nerd_mode_changed() override;

    static void notify_accent_changed();

private:
    void load_version_info();

    // The tab that shows this page, if it is loaded. Looked up each time, as the tab can move to another window.
    Tab* owning_tab() const;
    bool is_visible() const;
    // The scope whose policy and label the page uses, and the one its tabs are counted by.
    NerdScope scope() const;
    NerdScope inventory_scope() const;

    VersionNerdDiagnostics diagnostics() const;
    JsonObject diagnostics_json(VersionNerdDiagnostics const&) const;

    // While Nerd Mode is on, the page asks for the browser summary, which NerdTelemetry collects only while the page's tab
    // is visible; without Nerd Mode it asks for nothing.
    void update_interest();
    // Answers the page whenever Nerd Mode is on; the 1 Hz updates go only to a visible page.
    void send_diagnostics();
    void send_live_diagnostics();

    Hub::WebUIPageContext m_context;
    NerdTelemetry::Interest m_interest;
    // BrowserTelemetry's signal, which the page disconnects when it goes.
    QMetaObject::Connection m_telemetry_connection;
};

}
