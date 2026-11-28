/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/TypeCasts.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/ApplicationActions.h>
#include <UI/Qt/BrowserTelemetry.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/PerformanceMonitorWidget.h>
#include <UI/Qt/PerformanceStrip.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WindowScreenObserver.h>

namespace Ladybird {

PerformanceStrip::PerformanceStrip(QWidget& toolbar, PerformanceMonitorWidget& widget)
    : QObject(&toolbar)
    , m_toolbar(toolbar)
    , m_widget(widget)
{
    auto& telemetry = NerdTelemetry::the();
    QObject::connect(&telemetry, &NerdTelemetry::nerd_stats_changed, this, [this](BrowserWindow* window) {
        if (window && window == browser_window())
            refresh();
    });
    QObject::connect(&BrowserTelemetry::the(), &BrowserTelemetry::browser_telemetry_changed, this, [this] { refresh(); });

    m_widget.on_segment_activated = [this](NerdStripSegmentID id) { activate(id); };
    m_widget.on_enabled_segments_changed = [this] {
        update_interest();
        refresh();
    };
}

BrowserWindow* PerformanceStrip::browser_window() const
{
    return as_if<BrowserWindow>(m_toolbar.window());
}

void PerformanceStrip::bind(Tab* tab)
{
    if (m_tab_connections)
        delete m_tab_connections.data();
    m_tab = tab;
    m_widget.did_change_tab();
    // NB: A tab that has not loaded has no figures, and the last tab's must not stay on show for it.
    m_widget.set_stats(tab ? tab->performance_stats() : WebView::TabPerformanceStats {});
    if (tab) {
        m_tab_connections = new QObject(this);
        auto* context = m_tab_connections.data();
        QObject::connect(tab, &Tab::performance_stats_changed, context, [this] {
            // NB: In Nerd Mode the window's coalesced notification repaints the strip, once for all its tabs.
            if (m_tab && !m_widget.uses_nerd_layout())
                m_widget.set_stats(m_tab->performance_stats());
        });
        // NB: The navigation chip shows a response as soon as it arrives, as the address bar's does.
        QObject::connect(tab, &Tab::navigation_stats_changed, context, [this] { refresh(); });
        QObject::connect(tab, &Tab::loaded, context, [this] { refresh(); });
        QObject::connect(tab, &Tab::url_changed, context, [this] { refresh(); });
    }
    update_interest();
    refresh();
}

void PerformanceStrip::set_visibility(NerdStripVisibility visibility)
{
    if (m_visibility == visibility)
        return;
    m_visibility = visibility;
    update_interest();
    if (!visibility.uses_nerd_layout && m_tab)
        m_widget.set_stats(m_tab->performance_stats());
    refresh();
}

void PerformanceStrip::update_interest()
{
    auto* window = browser_window();
    if (!shows_nerd_strip() || !window) {
        if (m_interest.is_held())
            m_interest.set_active(false);
        return;
    }
    auto demand = nerd_strip_demand(PerformanceMonitorWidget::enabled_segments());
    if (!m_interest.is_held()) {
        m_interest = NerdTelemetry::the().register_window_interest(*window, demand);
        return;
    }
    m_interest.set_demand(demand);
    m_interest.set_active(true);
}

void PerformanceStrip::refresh()
{
    if (!shows_nerd_strip())
        return;
    auto* window = browser_window();
    // NB: The scope of a window is that of the tab it shows, which is the strip's tab, or private for a private window.
    //     While it is unknown, the strip shows nothing that depends on it.
    auto scope = window ? NerdTelemetry::scope_of(*window) : Optional<NerdScope> {};

    NerdStripInput input;
    if (m_tab)
        input.tab = NerdTelemetry::snapshot_for(*m_tab);
    input.scope = scope.map([](auto const& scope) { return scope.kind; });
    if (scope.has_value()) {
        input.browser = NerdTelemetry::scoped_browser_telemetry_for(scope->kind);
        input.inventory = NerdTelemetry::tab_inventory(*scope);
    }
    input.collects_renderer_stats = Application::settings().config_variable_as_bool(WebView::ConfigVariableID::NerdModeCollectRendererStats);
    if (window) {
        if (auto const* screen = window->screen_observer()) {
            input.display_refresh_rate = screen->refresh_rate();
            input.display_shows_high_dynamic_range = screen->screen_shows_high_dynamic_range();
        }
    }
    if (m_tab) {
        auto it = m_segments_with_readings.find(m_tab.data());
        if (it == m_segments_with_readings.end()) {
            QObject::connect(m_tab.data(), &QObject::destroyed, this, [this, key = static_cast<Tab const*>(m_tab.data())] {
                m_segments_with_readings.remove(key);
            });
            m_segments_with_readings.set(m_tab.data(), {});
            it = m_segments_with_readings.find(m_tab.data());
        }
        auto readings = nerd_strip_segments_with_readings(input);
        for (auto id : nerd_strip_segment_ids()) {
            if (readings.contains(id))
                it->value.set(id, true);
        }
        input.ever_available = it->value;
    } else {
        input.ever_available = nerd_strip_segments_with_readings(input);
    }
    m_widget.set_nerd_input(move(input));
}

void PerformanceStrip::activate(NerdStripSegmentID id)
{
    auto* window = browser_window();
    if (!window)
        return;
    auto scope = NerdTelemetry::scope_of(*window);
    // NB: The Task Manager lists every session's processes, so only a window of known scope that may link to it opens it.
    auto links = scope.has_value() && nerd_scope_policy(scope->kind).task_manager_links;
    switch (id) {
    case NerdStripSegmentID::PID: {
        if (!m_tab || !links)
            return;
        // NB: The snapshot is taken now, and pairs the child ID only with a sample of the tab's current process, so a
        //     link never follows a PID the system reused or a process the tab left (NerdTelemetry::snapshot_for()).
        auto snapshot = NerdTelemetry::snapshot_for(*m_tab);
        if (snapshot.child_id.has_value() && snapshot.is_live() && snapshot.scope.has_value())
            Application::the().show_process_in_task_manager(*snapshot.child_id, *snapshot.scope);
        return;
    }
    case NerdStripSegmentID::All:
        if (links)
            Application::the().show_process_manager();
        return;
    case NerdStripSegmentID::Layers: {
        // NB: Going through the action keeps its check mark in the menus in step.
        auto& action = ApplicationActions::the().show_compositor_layers_action();
        action.set_checked(!action.checked());
        action.activate();
        return;
    }
    case NerdStripSegmentID::DOM:
        if (m_tab && m_tab->is_loaded())
            m_tab->open_inspector("elements"_string);
        return;
    case NerdStripSegmentID::Navigation:
        if (m_tab && m_tab->is_loaded())
            m_tab->show_site_settings_technical_details();
        return;
    case NerdStripSegmentID::CPU:
    case NerdStripSegmentID::Memory:
    case NerdStripSegmentID::GC:
    case NerdStripSegmentID::Network:
    case NerdStripSegmentID::FPS:
        return;
    }
}

}
