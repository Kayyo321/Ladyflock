/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Optional.h>
#include <AK/String.h>
#include <AK/Vector.h>
#include <LibURL/Origin.h>
#include <LibWebCommon/Permissions/Permissions.h>
#include <LibWebView/ContentBlocking.h>
#include <LibWebView/PermissionManager.h>
#include <LibWebView/ViewImplementation.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/NerdPresentation.h>
#include <UI/Qt/NerdTelemetry.h>
#include <UI/Qt/Popover.h>

#include <QPointer>

class QLabel;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace Ladybird {

class SiteTechnicalSection;
class Tab;

// What Nerd Mode shows of the page in the popover's Technical details section (NerdMode.md §5.5). Every figure is of the
// popover's own tab and its current document; one that was not measured is absent and its row is left out.
struct SiteTechnicalDetails {
    TabNerdSnapshot tab;
    // The origin with its port, as "https://example.com:443". A page that is not from a website has none.
    Optional<String> origin;
    WebView::TabProcesses process_policy { WebView::TabProcesses::PerOrigin };
    // What content blocking stopped on the page, each host and kind once.
    Vector<WebView::BlockedResource> blocked_resources;
};

// The rows of the key-value grid, in order: Protocol, TLS, Origin / ID, Process, Resources, Engine, Viewport and
// Blocking. Only the rows that have something measured are listed. The Process row's value starts with "PID N", which
// the popover makes a link to the Task Manager where the browsing scope allows it.
Vector<NerdTooltipRow> site_technical_detail_rows(SiteTechnicalDetails const&);
// The figures of what content blocking stopped. The blocked list keeps each host and kind once, at most 100 of them, so
// without Nerd Mode both figures are its number of distinct entries. Nerd Mode says what each one counts (NerdMode.md
// §5.4A.3): the "Blocked on this page" row gives the requests blocked, "37 requests", as the address bar's tooltip and
// the Blocking row do, and the list's heading gives its distinct entries, "1 distinct".
String site_blocked_row_count_text(WebView::ContentBlockingSnapshot const&, bool nerd_mode);
String site_blocked_list_count_text(WebView::ContentBlockingSnapshot const&, bool nerd_mode);
// What a tab's process policy is called in the Process row: "PerOrigin policy".
StringView site_technical_process_policy_label(WebView::TabProcesses);
// The line under the waterfall: "381 ms total · 1.2 MB document · 3.4 MB all responses · 5.1 MB decoded".
Optional<String> site_technical_transfer_summary(WebView::TabNavigationStats const&);
// What Copy diagnostics puts on the clipboard: the grid's rows, then the tab's diagnostics.
String site_technical_diagnostics_text(SiteTechnicalDetails const&);

// What Ladybird knows about the site a page is from, and the settings that apply to it.
class SiteSettingsPopover final : public Popover
    , public WebView::SettingsObserver {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit SiteSettingsPopover(QWidget* parent, WebView::Settings&);
    virtual ~SiteSettingsPopover() override;

    struct Site {
        URL::Origin origin;
        String host_for_settings;
        bool is_private { false };
        QIcon favicon;
        WebView::ContentBlockingSnapshot content_blocking;
        Vector<WebView::SitePermissionRow> permissions;
        // Only in Nerd Mode.
        Optional<SiteTechnicalDetails> technical;
    };
    void set_site(Site);
    // A page that is not from a website, such as about:blank or a file, has no settings, so the popover says so
    // instead. In Nerd Mode it still shows what was measured of the page, through set_technical_details().
    void set_page_without_site(QString const& title, QString const& explanation, QIcon const& favicon);
    void set_content_blocking(WebView::ContentBlockingSnapshot const&);
    void set_permissions(Vector<WebView::SitePermissionRow> const&);
    void update_chrome_style(QPalette const&);

    // Shows the figures in the Technical details section of the page shown, or hides it when there are none or Nerd
    // Mode is off. Rows only come and go when what was measured changes, so a new sample of the same figures never
    // moves the popover.
    void set_technical_details(Optional<SiteTechnicalDetails>);
    // For the toolbar strip's chip: shows the site rather than what was blocked, and moves the focus to the Technical
    // details section.
    void show_technical_details();
    bool is_showing_technical_details() const;

    // What the popover's tab shows now, or nothing when Nerd Mode is off. Never loads a tab that has not loaded.
    static Optional<SiteTechnicalDetails> technical_details_for(Tab const&, WebView::Settings const&);
    // Binds the popover to its tab, which it then refreshes the Technical details section for: on each Nerd Mode sample
    // of the tab's window, only while it is open and Nerd Mode is on, and only for the tab's current document. It also
    // holds the tab's interest in the figures while it is open.
    void bind_to_tab(Tab&);
    // The tab committed a new document, whose figures the section shows from now on. What it showed is cleared.
    void tab_did_commit_navigation();

    Function<void(bool)> on_content_blocking_toggle;
    // Changes one of the site's permissions, to the decision given, or back to asking when there is none.
    Function<void(Web::Permissions::PermissionName, Optional<WebView::PermissionDecision>)> on_permission_change;
    Function<void()> on_reset_permissions;
    Function<void()> on_open_all_site_settings;
    Function<void()> on_report_broken_site;
    Function<void()> on_open_filter_lists;
    // The Process row's PID link, which selects the process by its child ID, never by its PID.
    Function<void(u64 child_id)> on_open_task_manager;

private:
    virtual void content_settings_changed() override;
    virtual void autoplay_settings_changed() override { update_autoplay(); }
    virtual void nerd_mode_changed() override;
    virtual void showEvent(QShowEvent*) override;
    virtual void hideEvent(QHideEvent*) override;

    void update_autoplay();
    void update_blocked_count();
    void update_reset_link();
    void update_icons();
    void show_blocked_resources(bool);
    void fit_to_page();
    void update_nerd_interest();
    void refresh_technical_details();
    void copy_diagnostics();
    SiteTechnicalSection* visible_technical_section() const;

    struct PermissionRow {
        Web::Permissions::PermissionName name;
        QLabel* icon { nullptr };
        QPushButton* button { nullptr };
    };

    WebView::Settings& m_settings;
    String m_origin;
    String m_host;
    bool m_is_private { false };
    QLabel* m_force_dark_icon { nullptr };
    PopoverSwitch* m_force_dark_switch { nullptr };
    QWidget* m_site_page { nullptr };
    QWidget* m_blocked_page { nullptr };
    QWidget* m_no_site_page { nullptr };
    QLabel* m_no_site_favicon { nullptr };
    QLabel* m_no_site_title { nullptr };
    QLabel* m_no_site_explanation { nullptr };
    QLabel* m_favicon { nullptr };
    QLabel* m_host_label { nullptr };
    QLabel* m_security_label { nullptr };
    QWidget* m_permission_rows { nullptr };
    Vector<PermissionRow> m_permissions;
    bool m_has_decided_permissions { false };
    QLabel* m_autoplay_icon { nullptr };
    QPushButton* m_autoplay_button { nullptr };
    QPushButton* m_reset_permissions_link { nullptr };
    QLabel* m_content_blocking_icon { nullptr };
    PopoverSwitch* m_content_blocking_switch { nullptr };
    QPushButton* m_blocked_row { nullptr };
    QLabel* m_blocked_row_chevron { nullptr };
    QToolButton* m_back_button { nullptr };
    QLabel* m_blocked_count { nullptr };
    QLabel* m_blocked_page_count { nullptr };
    QVBoxLayout* m_blocked_list { nullptr };
    WebView::ContentBlockingSnapshot m_content_blocking;

    // Nerd Mode. Each page that can show the section has its own.
    SiteTechnicalSection* m_site_technical { nullptr };
    SiteTechnicalSection* m_no_site_technical { nullptr };
    QPushButton* m_copy_diagnostics_link { nullptr };
    QPushButton* m_no_site_copy_diagnostics_link { nullptr };
    Optional<SiteTechnicalDetails> m_technical;
    QPointer<Tab> m_tab;
    NerdTelemetry::Interest m_nerd_interest;
    // The URL of the document the section describes, without its fragment, so a sample is only shown for it.
    Optional<URL::URL> m_bound_document_url;
};

}
