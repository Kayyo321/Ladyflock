/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/kmalloc.h>
#include <LibWebView/FileDownloader.h>
#include <LibWebView/Forward.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/Menu.h>
#include <UI/Qt/RemoteDownloads.h>

#include <QPointer>
#include <QRect>
#include <QWidget>

class QAction;
class QHBoxLayout;
class QToolButton;

namespace Hub {

struct ExtensionItem;

}

namespace Ladybird {

class BrowserWindow;
class DownloadsButton;
class DownloadsPopover;
class ExtensionButtons;
class FeedbackButton;
class FeedbackPopover;
class LocationEdit;
class PerformanceMonitorWidget;
class PerformanceStrip;
class Popover;
class ReloadButton;
class FieldPanel;
class BottomFieldRow;
class Tab;

enum class ToolbarArrangement : u8 {
    // One row above the page.
    Row,
    // In the open sidebar: the toolbar holds the address field, and the sidebar shows the navigation buttons in its top
    // row and the toolbar's other buttons in the sidebar footer at its bottom.
    Sidebar,
};

// A window has one toolbar, which shows the tab that is selected. Each tab keeps its own address field, which the
// toolbar holds while that tab is shown.
class WindowToolbar final
    : public QWidget
    , public RemoteDownloadsObserver
    , public WebView::SettingsObserver {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    WindowToolbar(WebView::IsPrivate, QWidget* parent);
    virtual ~WindowToolbar() override;

    static int toolbar_height(bool window_controls_visible);

    // Moving between the sides of a shown pair keeps the window's own panels, such as the extension sidebar, open.
    enum class KeepWindowPanels : bool {
        No,
        Yes,
    };
    void bind(Tab*, KeepWindowPanels = KeepWindowPanels::No);
    QAction& zoom_level_action() const { return m_zoom_level_action.action(); }
    void release_location_edit(Tab&);

    // While the sidebar is collapsed, the toolbar holds the Ladybird button and the left sidebar's toggle here.
    QWidget& sidebar_slot() { return *m_sidebar_slot; }
    // The right sidebar's all-tabs button and toggle sit before any right-side window controls.
    QWidget& trailing_sidebar_slot() { return *m_trailing_sidebar_slot; }
    void restore_trailing_sidebar_slot();
    int trailing_sidebar_slot_right_inset(bool window_controls_visible) const;
    QWidget& window_controls() { return *m_window_controls; }
    void set_window_controls_visible(bool);
    int lead_beside_collapsed_sidebar(QWidget const& ladybird_buttons, QSize sidebar_toggle_size) const;
    void set_leading_room(int);
    void update_window_control_icons();
    void set_vertical_tabs_enabled(bool);
    void set_bookmarks_bar_below(bool);

    ToolbarArrangement arrangement() const { return m_arrangement; }
    // The sidebar's own margin plus the given inset keeps the toolbar's contents clear of the sidebar's edges.
    void set_arrangement(ToolbarArrangement, bool window_controls_on_left, int sidebar_inset = 0);
    QWidget& sidebar_footer() { return *m_sidebar_footer; }
    QWidget& navigation_buttons() { return *m_navigation_buttons; }
    static int navigation_buttons_width_in_sidebar();
    static int sidebar_footer_height();
    // What lies over the start of the sidebar footer, which its buttons keep clear of.
    void set_sidebar_footer_leading_room(int);
    // The row of its own that the tab performance monitor shows in, which ends the page column in every layout.
    QWidget& performance_monitor_row() { return *m_performance_monitor_row; }
    // With the address field at the bottom, its slot sits in this row of its own, which shows only then and only while
    // the toolbar does. The window places it at the bottom of the page column, below the performance monitor's row, or
    // just above the footer of the open sidebar that holds the toolbar.
    WebView::AddressBarPosition address_bar_position() const { return m_address_bar_position; }
    QWidget& bottom_field_row();
    void set_bottom_field_row_in_sidebar(bool);
    // While the field moves, as the window's layout is rebuilt, its editing session is parked, so that losing the focus
    // for a moment ends neither the session nor its selection. Parking returns whether it parked a session, which
    // resuming then gives the focus back to.
    bool park_field_editing();
    void resume_field_editing();
    // The toolbar's height in either arrangement, whichever it is in now.
    int height_in_row() const;
    int height_in_sidebar() const;
    // While the sidebar opens or closes, the toolbar's contents fade out of one arrangement and into the other.
    void set_contents_opacity(qreal);
    // While the sidebar opens or closes, the field's panel shows only within this part of the window, as the page and the
    // sidebar slide under it.
    void set_field_clip(Optional<QRect>);

    void set_extension_state(Tab&, bool available, Vector<Hub::ExtensionItem>, u32 width);
    void close_extension_popup(Tab&);
    void show_extension_popup(Tab&, String const& id, URL::URL const&);

    void show_downloads_popover();
    void update_downloads_button();
    void update_feedback_button();

signals:
    // The field moved to the other edge, so the window lays out its page column and sidebar again.
    void field_position_changed();

private:
    virtual bool event(QEvent*) override;
    virtual bool eventFilter(QObject*, QEvent*) override;

    virtual void tab_settings_changed() override;
    virtual void config_variable_changed(WebView::ConfigVariableID) override;
    virtual void address_bar_position_changed() override;
    virtual void nerd_mode_changed() override;

    virtual void download_added(WebView::FileDownloader::Download const&) override;
    virtual void download_updated(WebView::FileDownloader::Download const&) override;
    virtual void download_removed(u64, WebView::IsPrivate) override;

    BrowserWindow& browser_window() const;
    void show_tab(Tab&);
    void show_location_edit(LocationEdit*);
    QToolButton* create_navigation_history_toolbar_button(QWidget& parent, QAction&, int direction);
    void recreate_icons();
    void update_extension_sidebar_icon();
    void update_chrome_style();
    void update_downloads_popover();
    void position_downloads_popover();
    void show_feedback_popover();
    void fit_feedback_popover();
    void move_popover_to_button(Popover&, QWidget& button);
    void size_navigation_buttons(QSize, int spacing);
    void lay_out_as_row();
    void lay_out_in_sidebar();
    void create_field_panel();
    QWidget& field_slot();
    QMargins field_margins_at_rest() const;
    void host_field_in_panel();
    bool field_panel_should_expand() const;
    void update_field_panel();
    void raise_field_panel();
    void apply_contents_opacity();
    void update_performance_monitor_row();
    bool field_is_at_bottom() const { return m_address_bar_position == WebView::AddressBarPosition::Bottom; }
    void set_address_bar_position(WebView::AddressBarPosition);
    void place_field_slot_in_bottom_row();
    void update_bottom_field_row();

    WebView::IsPrivate m_is_private { WebView::IsPrivate::No };
    QPointer<Tab> m_tab;
    // The tab whose history a back or forward button's menu lists, which stays the same while the menu is open.
    QPointer<Tab> m_history_menu_tab;

    ToolbarArrangement m_arrangement { ToolbarArrangement::Row };
    QWidget* m_toolbar { nullptr };
    QWidget* m_navigation_buttons { nullptr };
    QWidget* m_location_edit_container { nullptr };
    QWidget* m_sidebar_footer { nullptr };
    // The field's container floats in this panel over the field's slot, and grows while it lists suggestions.
    QPointer<FieldPanel> m_field_panel;
    // NB: At the bottom, the slot and its row live in the page column or the sidebar, which may be torn down before the
    //     toolbar is.
    QPointer<QWidget> m_field_slot;
    QWidget* m_suggestions_area { nullptr };
    bool m_window_controls_visible { false };
    bool m_window_controls_on_left { false };
    int m_sidebar_inset { 0 };
    int m_sidebar_footer_leading_room { 0 };
    qreal m_contents_opacity { 1 };
    Optional<QRect> m_field_clip;
    // NB: The fields of the tabs shown so far share this layout, which leaves room around them for the focus ring.
    QHBoxLayout* m_location_edit_layout { nullptr };
    QPointer<LocationEdit> m_location_edit;
    QWidget* m_performance_monitor_row { nullptr };
    WebView::AddressBarPosition m_address_bar_position { WebView::AddressBarPosition::Top };
    QPointer<BottomFieldRow> m_bottom_field_row;
    PerformanceMonitorWidget* m_performance_monitor { nullptr };
    PerformanceStrip* m_performance_strip { nullptr };
    QWidget* m_window_controls_separator { nullptr };
    QWidget* m_sidebar_slot { nullptr };
    QWidget* m_trailing_sidebar_slot { nullptr };
    QWidget* m_window_controls { nullptr };
    QToolButton* m_minimize_window_button { nullptr };
    QToolButton* m_maximize_window_button { nullptr };
    QToolButton* m_close_window_button { nullptr };

    ActionBinding m_navigate_back_action { *this, IncludeActionIcon::No };
    ActionBinding m_navigate_forward_action { *this, IncludeActionIcon::No };
    ActionBinding m_zoom_level_action { *this, IncludeActionIcon::No };
    QAction* m_reload_action { nullptr };
    QAction* m_reload_bypassing_cache_action { nullptr };
    QAction* m_stop_action { nullptr };
    QAction* m_open_downloads_page_action { nullptr };
    ReloadButton* m_reload_button { nullptr };

    ExtensionButtons* m_extension_buttons { nullptr };
    QPointer<Popover> m_extension_popup;
    Optional<String> m_popup_extension_id;
    QPointer<QWidget> m_extension_sidebar;
    Optional<URL::URL> m_sidebar_url;
    Optional<u64> m_sidebar_owner;
    DownloadsButton* m_downloads_button { nullptr };
    QPointer<DownloadsPopover> m_downloads_popover;
    size_t m_completed_download_count { 0 };

    FeedbackButton* m_feedback_button { nullptr };
    QPointer<FeedbackPopover> m_feedback_popover;

    bool m_is_updating_chrome_style { false };
};

}
