/*
 * Copyright (c) 2026-present, the Ladyflock developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashMap.h>
#include <AK/HashTable.h>
#include <AK/JsonObject.h>
#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/Time.h>
#include <AK/Vector.h>
#include <AK/Weakable.h>
#include <Hub/HubClientEndpoint.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/DashboardStore.h>
#include <UI/Qt/NerdTelemetry.h>
#include <UI/Qt/RemoteDownloads.h>
#include <UI/Qt/WebUIPage.h>

namespace Ladybird {

class BrowserWindow;
class Tab;

class DashboardPage final
    : public WebUIPage
    , public Weakable<DashboardPage>
    , public BookmarkStoreObserver
    , public RemoteDownloadsObserver
    , public WebView::SettingsObserver {
public:
    explicit DashboardPage(Hub::WebUIPageContext const&);
    virtual ~DashboardPage() override;

    virtual void received_message(String const& name, JsonValue const& data) override;

    static void notify_history_cleared();
    static void notify_privacy_network_mode_changed();
    static void notify_recently_closed_changed();
    static void notify_accent_changed();
    static void reset_for_testing();

    Hub::WebUIPageContext const& context() const { return m_context; }
    String const& scope_key() const { return m_scope_key; }

    // Nerd Mode (NerdMode.md §5.11). These are pure, so the payload the board receives can be tested per scope.

    // The scope as the board compares it. The default identity is named "default" by the Hub and empty elsewhere, and
    // both are the default scope.
    static NerdScope canonical_nerd_scope(NerdScope);
    static Optional<NerdScope> canonical_nerd_scope(Optional<NerdScope>);
    // What a board may see of the browser as a whole. A temporary session's tabs can't be told apart from another
    // session's of the same identity, so it sees no more than a named identity does.
    static NerdScopePolicy nerd_policy_for(NerdScope const&, bool is_ephemeral);
    // The Nerd Mode figures of one Browser Health row. Figures that were not measured are left out.
    static JsonObject nerd_health_fields(TabNerdSnapshot const&, NerdScopePolicy const&);
    // The trailing "RAM · PID" pill of an Open Tabs row, or "Zz" for a tab without a renderer.
    static JsonObject nerd_open_tab_fields(TabNerdSnapshot const&);
    // The browser summary as the board's scope may see it, with the tab counts of that scope. Nothing while no summary
    // is collected.
    static Optional<JsonObject> nerd_browser_telemetry_json(Optional<WebView::BrowserTelemetrySnapshot> const&, NerdScopePolicy const&, NerdTabInventory const&);

private:
    // ^BookmarkStoreObserver
    virtual void bookmarks_changed() override;

    // ^RemoteDownloadsObserver
    virtual void download_added(RemoteDownloads::Download const&) override;
    virtual void download_updated(RemoteDownloads::Download const&) override;
    virtual void download_removed(u64, WebView::IsPrivate) override;

    // ^WebView::SettingsObserver
    virtual void search_engine_settings_changed() override;

    DashboardStore& store();
    bool is_persistent_default_scope() const;
    bool is_ephemeral_scope() const;
    bool allows_network_widgets() const;
    BrowserWindow* owning_window() const;
    Tab* owning_tab() const;

    void reply_ok(i64 request_id, JsonValue data = JsonObject {});
    void reply_error(i64 request_id, StringView error, Optional<JsonObject> extra = {});
    void push_event(StringView event_name, JsonValue data);

    // Core & layout
    void handle_init(i64 request_id);
    void handle_commit_layout(i64 request_id, JsonObject const& params);
    void handle_delete_all_data(i64 request_id);

    // Personal items
    void handle_items_list(i64 request_id, JsonObject const& params);
    void handle_items_save(i64 request_id, JsonObject const& params);
    void handle_items_delete(i64 request_id, JsonObject const& params);
    void handle_items_clear_completed(i64 request_id, JsonObject const& params);

    void handle_image_load(i64 request_id, JsonObject const& params);
    void handle_image_built_in(i64 request_id, JsonObject const& params);
    void handle_image_save(i64 request_id, JsonObject const& params);
    void handle_image_remove(i64 request_id, JsonObject const& params);
    void handle_image_fetch_url(i64 request_id, JsonObject const& params);
    void broadcast_image_change(String const& instance_id);
    void handle_shaders_list(i64 request_id);
    void handle_shader_load(i64 request_id, JsonObject const& params);
    void handle_shader_save(i64 request_id, JsonObject const& params);
    void handle_shader_remove(i64 request_id, JsonObject const& params);
    void broadcast_shader_change(String const& shader_id);

    // Phase B: Navigation & History
    void handle_top_sites_load(i64 request_id);
    void handle_search_engines(i64 request_id);
    void handle_search_submit(i64 request_id, JsonObject const& params);
    void handle_tabs_list(i64 request_id);
    void handle_favicons_lookup(i64 request_id, JsonObject const& params);
    void handle_set_customize_button(i64 request_id, JsonObject const& params);
    bool is_customize_button_hidden();
    void handle_tabs_action(i64 request_id, StringView action, JsonObject const& params);
    void handle_recently_closed_list(i64 request_id);
    void handle_recently_closed_reopen(i64 request_id, JsonObject const& params);
    void handle_bookmarks_folders(i64 request_id);
    void handle_bookmarks_folder(i64 request_id, JsonObject const& params);
    void handle_history_list(i64 request_id, JsonObject const& params);
    void handle_history_remove(i64 request_id, JsonObject const& params);

    // Phase C: Personal & Activity
    void handle_workspaces_save_window(i64 request_id, JsonObject const& params);
    void handle_workspaces_open(i64 request_id, JsonObject const& params);
    void handle_downloads_list(i64 request_id);
    void handle_downloads_action(i64 request_id, JsonObject const& params);
    void handle_notes_export(i64 request_id, JsonObject const& params);
    void handle_shortcuts_list(i64 request_id);
    void handle_open_url(i64 request_id, JsonObject const& params);

    // Phase D: Browser Controls
    void handle_privacy_summary(i64 request_id);
    void handle_extensions_list(i64 request_id);
    void handle_extensions_set_enabled(i64 request_id, JsonObject const& params);
    void handle_extensions_open_options(i64 request_id, JsonObject const& params);
    void handle_permissions_list(i64 request_id);
    void handle_permissions_revoke(i64 request_id, JsonObject const& params);
    void handle_profile_summary(i64 request_id);
    void handle_profile_open_private_window(i64 request_id);
    void handle_health_snapshot(i64 request_id);
    void handle_health_discard_tab(i64 request_id, JsonObject const& params);
    void handle_health_open_process(i64 request_id, JsonObject const& params);
    void handle_nerd_status(i64 request_id);
    void handle_nerd_open_task_manager(i64 request_id);
    void handle_media_list(i64 request_id);
    void handle_media_action(i64 request_id, JsonObject const& params);
    void handle_references_list(i64 request_id);
    void handle_references_pick_file(i64 request_id);
    void handle_references_open_file(i64 request_id, JsonObject const& params);
    void handle_references_remove_file(i64 request_id, JsonObject const& params);

    // Phase E: Guarded Network (Feed Reader & Weather)
    void handle_network_list_grants(i64 request_id);
    void handle_network_grant(i64 request_id, JsonObject const& params);
    void handle_network_revoke(i64 request_id, JsonObject const& params);
    void handle_network_refresh(i64 request_id, JsonObject const& params);
    void cancel_in_flight_requests();

    // A tab a handle the board was given stands for. It is found again by its view, and acted on only while it is still
    // in the board's scope.
    struct TabTarget {
        u64 view_id { 0 };
        // The process hosting its top-level document when the handle was issued, for the link to the Task Manager.
        Optional<u64> child_id;
    };
    // The live tab of a target, or null once it closed, unloaded or left the board's scope.
    Tab* resolve_tab_target(TabTarget const&) const;
    bool tab_is_in_scope(Tab const&) const;
    NerdScopePolicy nerd_policy() const { return nerd_policy_for(m_nerd_scope, is_ephemeral_scope()); }

    // While Nerd Mode figures are asked for, the board holds an interest in its own tab, which counts only while the
    // tab is shown. It is dropped once the board stops asking.
    void note_nerd_figures_requested();
    void expire_nerd_interest_if_unused();

    Hub::WebUIPageContext m_context;
    String m_scope_key;
    NerdScope m_nerd_scope;
    u64 m_handle_nonce { 0 };
    // NB: Open Tabs and Browser Health refresh on their own, so each has its own handles, and one's refresh never
    //     expires the other's.
    HashMap<String, TabTarget> m_tabs_list_handles;
    HashMap<String, TabTarget> m_health_handles;
    NerdTelemetry::Interest m_nerd_interest;
    MonotonicTime m_nerd_figures_requested_at { MonotonicTime::now() };
    bool m_nerd_expiry_pending { false };
    HashMap<u64, u64> m_in_flight_requests;
    bool m_is_closing { false };
};

}
