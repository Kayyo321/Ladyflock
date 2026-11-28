/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/HashTable.h>
#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/kmalloc.h>
#include <LibURL/Forward.h>
#include <LibWebView/Forward.h>
#include <LibWebView/ProcessSnapshot.h>
#include <LibWebView/TabPerformanceStats.h>
#include <UI/Qt/NerdPresentation.h>

#include <QDialog>
#include <QIcon>

class QAction;
class QLabel;
class QPushButton;
class QLineEdit;
class QLocale;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace WebView {

struct ProcessPageSnapshot;

}

namespace Ladybird {

QString task_manager_site_label(URL::URL const&);

// The Nerd Mode footer (NerdMode.md §5.14): "Total: 1.12 GB RAM · 14.2% CPU · 14 processes (6 WebContent, 2
// RequestServer, 1 Compositor)". Every process counts once, a PID listed twice included, and the memory is in the same
// units as the Memory column.
QString task_manager_nerd_summary_text(ReadonlySpan<WebView::ProcessSnapshot>, QLocale const&);

// What came of a request to show one process in the Task Manager.
enum class TaskManagerSelection : u8 {
    Selected,
    // The process exited, or never was. A process the system gave the same PID since is another process.
    Unavailable,
    // The surface that asked may not link into the Task Manager, or the process belongs to another browsing session.
    OutOfScope,
};

// The Task Manager lists the browser's own processes, then each site and privacy group, then the spare
// processes kept ready for the next site.
class ProcessManagerWindow final : public QDialog {
public:
    AK_ALLOC_WITH_KMALLOC;

    // Where the window gets what it shows, and how it ends a process.
    struct Source {
        Function<Vector<WebView::ProcessSnapshot>()> take_snapshots;
        Function<bool(u64 child_id)> end_process;
        Function<Optional<String>(WebView::ProcessPageSnapshot const&)> favicon_hash;
        Function<Optional<ByteBuffer>(String const& favicon_hash)> favicon_png;
    };

    explicit ProcessManagerWindow(Source);

    // What the UI knows of the tabs the processes show, for the Nerd Mode columns. Every part is optional, and a column
    // leaves out what it is not given.
    struct ViewDetails {
        Optional<NerdScope> scope;
        // Only while the tab statistics are collected.
        Optional<WebView::TabPerformanceStats> performance;
    };
    struct NerdSource {
        Function<Optional<ViewDetails>(u64 view_id)> view_details;
        // The limit each WebContent process is held to, or 0 for none.
        u64 web_content_memory_limit_bytes { 0 };
        // Called as the window starts and stops showing figures that only the tab statistics give.
        Function<void(bool)> set_wants_tab_statistics;
        // The name the user gave a named identity, or nothing while it is not known, when the ID is shown instead.
        Function<Optional<String>(StringView identity_id)> identity_name;
    };
    void set_nerd_source(NerdSource);
    // Adds or removes the Nerd Mode columns (Child ID, Peak / % Limit, Net, Identity / Session) and the detailed footer.
    void set_nerd_mode(bool);
    bool nerd_mode() const { return m_nerd_mode; }

    // Shows the process with the given child ID, for a link from a surface in the given scope (NerdMode.md §5.14):
    // refreshes the list, checks that the scope may link here and that the process belongs to it and still runs, then
    // expands its site and selects its row. It goes by the child ID only, so a process that took an exited one's PID is
    // never selected in its place.
    TaskManagerSelection select_process(u64 child_id, NerdScope const& requester);

    // Called as the window is shown, and as its title changes, so the platform can hide the title and place the window
    // controls in the window's title bar.
    Function<void()> on_title_bar_change;
    // Called as the empty part of the title bar is pressed, where the window's content covers the platform's own title
    // bar, so the platform can start moving the window. Returns whether it did.
    Function<bool()> on_title_bar_drag;

private:
    virtual bool event(QEvent*) override;
    virtual void showEvent(QShowEvent*) override;
    virtual void hideEvent(QHideEvent*) override;
    virtual void changeEvent(QEvent*) override;
    void update_style();
    void refresh();
    void apply_filter();
    void update_actions();
    void end_selection();
    void show_context_menu(QPoint const&);
    QIcon favicon_for(WebView::ProcessPageSnapshot const&);
    void update_nerd_columns();
    // Whether the window is shown and not minimized, which is when it samples and asks for the tab statistics.
    bool is_showing() const;
    void update_sampling();
    void update_tab_statistics_interest();
    Optional<NerdScope> scope_of_process(WebView::ProcessSnapshot const&) const;
    void show_notice(QString const&);

    Source m_source;
    // The kind of each process in the last refresh, by its child ID.
    HashMap<u64, WebView::ProcessType> m_process_types;
    QAction* m_end_action { nullptr };
    QAction* m_copy_pid_action { nullptr };
    QPushButton* m_end_button { nullptr };
    bool m_is_updating_style { false };
    QTreeWidget* m_processes { nullptr };
    QLineEdit* m_search { nullptr };
    QAction* m_search_icon { nullptr };
    QLabel* m_summary { nullptr };
    QTimer* m_timer { nullptr };
    QWidget* m_title_bar { nullptr };
    QLabel* m_title { nullptr };
    QWidget* m_footer { nullptr };
    QIcon m_browser_icon;
    QIcon m_document_icon;
    QIcon m_network_icon;
    QIcon m_compositor_icon;
    QIcon m_hub_icon;
    QIcon m_image_icon;
    QIcon m_service_icon;
    HashMap<String, QIcon> m_favicons;
    HashTable<String> m_expanded_sites;

    NerdSource m_nerd_source;
    bool m_nerd_mode { false };
    bool m_wants_tab_statistics { false };
    bool m_is_selecting_process { false };
    // The highest memory reading of each process since the window was shown with Nerd Mode on, by child ID. A process's
    // entry goes with it, and all of them go when the window hides or Nerd Mode is turned off.
    HashMap<u64, u64> m_peak_memory_bytes;
    // The browsing session of each process in the last refresh, where its views tell.
    HashMap<u64, Optional<NerdScope>> m_process_scopes;
    Optional<UnixDateTime> m_peaks_observed_since;
    QLabel* m_nerd_summary { nullptr };
    QLabel* m_notice { nullptr };
};

}
