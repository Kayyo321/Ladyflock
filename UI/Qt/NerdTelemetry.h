/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashMap.h>
#include <AK/Optional.h>
#include <AK/Types.h>
#include <AK/kmalloc.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/NerdPresentation.h>

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>

class QTimer;

namespace Ladybird {

class BrowserWindow;
class Tab;

// The UI's side of Nerd Mode collection (NerdMode.md §4, §8). Surfaces say what they show through interests they hold;
// this merges them and tells the Hub. Nothing is collected while Nerd Mode is off, and a view's renderer and compositor
// figures are asked for only while the view is visible, which includes both panes of a shown split view. Its navigation
// figures are also asked for while it is a hidden tab of a window that shows pages. A window that is hidden or minimized
// has no visible views, so it asks for nothing.
//
// It is the only writer of RemoteView::set_nerd_stats_demand() and BrowserTelemetry::set_demand(). The legacy debug
// monitor's demand is the Hub's own, and is left alone.
//
// It also tells a window's surfaces when its tabs' figures changed, once a tick (nerd_stats_changed()), so that a strip
// of N tabs repaints once rather than N times.
class NerdTelemetry final
    : public QObject
    , public WebView::SettingsObserver {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    static NerdTelemetry& the();

    // Called where what the demand depends on changes: a view published its visibility, or a tab moved to another window.
    // Does nothing until a surface used Nerd Mode.
    static void schedule_demand_update();
    // Called by a tab once a sample of its arrived or was dropped.
    static void tab_stats_did_change(Tab&);

    bool is_enabled() const;
    u32 sample_interval_ms() const;

    // A surface's hold on what it shows. While it is held, its demand counts; destroying or resetting it withdraws it.
    // A surface that hides keeps its interest and marks it inactive.
    class Interest {
    public:
        Interest() = default;
        Interest(Interest&&);
        Interest& operator=(Interest&&);
        ~Interest();

        void set_demand(WebView::NerdStatsDemand);
        void set_active(bool);
        void reset();
        bool is_held() const { return m_id != 0; }

    private:
        friend class NerdTelemetry;
        explicit Interest(u64 id)
            : m_id(id)
        {
        }

        u64 m_id { 0 };
    };

    // For what a window's surfaces show of its displayed tabs, as the toolbar strip shows the current tab: the browser-wide
    // kinds count while the window shows pages, and the view kinds apply to each visible tab of the window.
    [[nodiscard]] Interest register_window_interest(BrowserWindow&, WebView::NerdStatsDemand);
    // For what a surface shows of one tab, such as an open site popover or a built-in page: it counts, browser-wide kinds
    // included, only while that tab is visible.
    [[nodiscard]] Interest register_tab_interest(Tab&, WebView::NerdStatsDemand);
    // For a surface of no window, such as the Task Manager: only the browser-wide kinds, and only while active, so the
    // surface must call set_active(false) when it hides.
    [[nodiscard]] Interest register_global_interest(WebView::NerdStatsDemand);

    // Whether the Hub sends the tabs' statistics now, for a surface or the legacy debug monitor.
    static bool tab_statistics_are_collected();
    // The tab's figures joined for the surfaces. Never loads a tab that has not loaded.
    static TabNerdSnapshot snapshot_for(Tab const&);
    // The scope of a tab, or nothing while it is unknown.
    static Optional<NerdScope> scope_of(Tab const&);
    // The scope of what a window shows: private for a private window, and otherwise that of its current tab, or nothing
    // while that is unknown. Surfaces then leave out what the scope decides.
    static Optional<NerdScope> scope_of(BrowserWindow const&);
    // The name the user gave a named identity, as one of its loaded tabs knows it, or nothing when none of them is open.
    static Optional<String> identity_name(StringView identity_id);
    // The tabs of every window a surface in the scope may count.
    static NerdTabInventory tab_inventory(NerdScope const&);
    // The browser summary as a surface in the scope may show it, or nothing while none is collected.
    static Optional<WebView::BrowserTelemetrySnapshot> scoped_browser_telemetry_for(NerdScopeKind);

signals:
    void nerd_mode_toggled(bool enabled);
    // The figures of the window's tabs changed. At most once a sample interval for each window.
    void nerd_stats_changed(BrowserWindow* window);

private:
    explicit NerdTelemetry(WebView::Settings&);

    virtual void nerd_mode_changed() override;
    virtual void config_variable_changed(WebView::ConfigVariableID) override;

    struct Registration {
        NerdInterestTarget target { NerdInterestTarget::Global };
        QPointer<BrowserWindow> window;
        QPointer<Tab> tab;
        WebView::NerdStatsDemand demand { WebView::NerdStatsDemand::None };
        bool active { true };
    };
    Interest add_registration(Registration);
    void update_registration(u64 id, Function<void(Registration&)> const&);
    void remove_registration(u64 id);

    void request_flush();
    void flush();
    void note_window_changed(BrowserWindow&);
    void emit_window_changed(BrowserWindow*);

    NerdDemandSettings demand_settings() const;

    HashMap<u64, Registration> m_registrations;
    u64 m_next_registration_id { 1 };
    bool m_flush_pending { false };
    bool m_tab_statistics_were_collected { false };

    struct WindowNotifier {
        QPointer<BrowserWindow> window;
        QTimer* timer { nullptr };
        QElapsedTimer since_last_emission;
    };
    HashMap<BrowserWindow const*, WindowNotifier> m_window_notifiers;
};

}
