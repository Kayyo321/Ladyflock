/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/TypeCasts.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserTelemetry.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/NerdTelemetry.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QApplication>
#include <QTimer>

namespace Ladybird {

using WebView::NerdStatsDemand;

static NerdTelemetry* s_the;

NerdTelemetry& NerdTelemetry::the()
{
    // NB: It lives as long as the process, as the interests that surfaces hold may outlive any one window.
    if (!s_the)
        s_the = new NerdTelemetry(Application::settings());
    return *s_the;
}

NerdTelemetry::NerdTelemetry(WebView::Settings& settings)
    : WebView::SettingsObserver(settings)
{
}

void NerdTelemetry::schedule_demand_update()
{
    if (s_the)
        s_the->request_flush();
}

bool NerdTelemetry::is_enabled() const
{
    return Application::settings().nerd_mode();
}

u32 NerdTelemetry::sample_interval_ms() const
{
    return Application::settings().nerd_mode_sample_interval_ms();
}

NerdDemandSettings NerdTelemetry::demand_settings() const
{
    auto& settings = Application::settings();
    return {
        .nerd_mode = settings.nerd_mode(),
        .collect_renderer_stats = settings.config_variable_as_bool(WebView::ConfigVariableID::NerdModeCollectRendererStats),
    };
}

void NerdTelemetry::nerd_mode_changed()
{
    request_flush();
    auto enabled = is_enabled();
    if (!enabled) {
        for (auto& it : m_window_notifiers) {
            if (it.value.timer)
                it.value.timer->stop();
        }
    }
    emit nerd_mode_toggled(enabled);
}

void NerdTelemetry::config_variable_changed(WebView::ConfigVariableID id)
{
    // NB: The legacy debug monitor also has the Hub send the tab statistics, so turning it off can end their collection.
    if (id == WebView::ConfigVariableID::NerdModeCollectRendererStats || id == WebView::ConfigVariableID::ShowTabPerformanceMonitor)
        request_flush();
}

NerdTelemetry::Interest::Interest(Interest&& other)
    : m_id(exchange(other.m_id, 0))
{
}

NerdTelemetry::Interest& NerdTelemetry::Interest::operator=(Interest&& other)
{
    if (this != &other) {
        reset();
        m_id = exchange(other.m_id, 0);
    }
    return *this;
}

NerdTelemetry::Interest::~Interest()
{
    reset();
}

void NerdTelemetry::Interest::reset()
{
    if (auto id = exchange(m_id, 0); id != 0 && s_the)
        s_the->remove_registration(id);
}

void NerdTelemetry::Interest::set_demand(NerdStatsDemand demand)
{
    if (m_id != 0 && s_the)
        s_the->update_registration(m_id, [&](Registration& registration) { registration.demand = demand; });
}

void NerdTelemetry::Interest::set_active(bool active)
{
    if (m_id != 0 && s_the)
        s_the->update_registration(m_id, [&](Registration& registration) { registration.active = active; });
}

NerdTelemetry::Interest NerdTelemetry::add_registration(Registration registration)
{
    auto id = m_next_registration_id++;
    m_registrations.set(id, move(registration));
    request_flush();
    return Interest { id };
}

void NerdTelemetry::update_registration(u64 id, Function<void(Registration&)> const& update)
{
    auto it = m_registrations.find(id);
    if (it == m_registrations.end())
        return;
    auto before_demand = it->value.demand;
    auto before_active = it->value.active;
    update(it->value);
    if (it->value.demand != before_demand || it->value.active != before_active)
        request_flush();
}

void NerdTelemetry::remove_registration(u64 id)
{
    if (m_registrations.remove(id))
        request_flush();
}

NerdTelemetry::Interest NerdTelemetry::register_window_interest(BrowserWindow& window, NerdStatsDemand demand)
{
    return add_registration({ .target = NerdInterestTarget::Window, .window = &window, .tab = {}, .demand = demand, .active = true });
}

NerdTelemetry::Interest NerdTelemetry::register_tab_interest(Tab& tab, NerdStatsDemand demand)
{
    return add_registration({ .target = NerdInterestTarget::Tab, .window = {}, .tab = &tab, .demand = demand, .active = true });
}

NerdTelemetry::Interest NerdTelemetry::register_global_interest(NerdStatsDemand demand)
{
    return add_registration({ .target = NerdInterestTarget::Global, .window = {}, .tab = {}, .demand = demand, .active = true });
}

// NB: Interests change in bursts, as a tab switch withdraws one surface's and adds another's. Each change of a view's
//     demand starts a new collection, which drops what the view held, so they are merged once the burst is over and
//     only the result is sent.
void NerdTelemetry::request_flush()
{
    if (m_flush_pending)
        return;
    m_flush_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_flush_pending = false;
        flush();
    });
}

static bool view_is_visible(Tab const& tab)
{
    return tab.is_loaded() && tab.view().published_system_visibility_state() == Web::HTML::VisibilityState::Visible;
}

// NB: The Hub sends the tab statistics while a surface asks for them, or while the legacy debug monitor runs. Otherwise
//     what the tab holds is the last sample from before, which is no longer true.
bool NerdTelemetry::tab_statistics_are_collected()
{
    return has_flag(BrowserTelemetry::the().demand(), NerdStatsDemand::TabStats)
        || Application::settings().config_variable_as_bool(WebView::ConfigVariableID::ShowTabPerformanceMonitor);
}

static BrowserWindow* window_of(Tab const& tab)
{
    return as_if<BrowserWindow>(tab.window());
}

static u64 window_key(BrowserWindow const* window)
{
    return reinterpret_cast<FlatPtr>(window);
}

// NB: BrowserWindow::update_page_visibility() publishes each view's visibility, which is hidden for all of them while the
//     window is hidden or minimized, and visible for both panes of a shown split view.
void NerdTelemetry::flush()
{
    Vector<NerdViewInput> views;
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = as_if<BrowserWindow>(widget);
        if (!window)
            continue;
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* tab = window->tab_at(i); tab && tab->is_loaded())
                views.append({ .view_id = tab->view().view_id(), .window_key = window_key(window), .is_visible = view_is_visible(*tab) });
        }
    }

    Vector<NerdInterestInput> interests;
    for (auto const& it : m_registrations) {
        auto const& registration = it.value;
        NerdInterestInput input { .target = registration.target, .window_key = 0, .view_id = {}, .demand = registration.demand, .is_active = registration.active };
        switch (registration.target) {
        case NerdInterestTarget::Global:
            break;
        case NerdInterestTarget::Window:
            if (!registration.window)
                continue;
            input.window_key = window_key(registration.window.data());
            break;
        case NerdInterestTarget::Tab:
            if (!registration.tab)
                continue;
            if (registration.tab->is_loaded())
                input.view_id = registration.tab->view().view_id();
            break;
        }
        interests.append(input);
    }

    auto merged = nerd_merge_demand(interests, views, demand_settings());
    BrowserTelemetry::the().set_demand(merged.browser);

    // NB: Once the collection stops, every tab's last sample, its child ID included, describes a time that is gone, and a
    //     later collection must not show it as current until its own first sample arrives (NerdMode.md §4).
    // NB: A sample that was on its way as the collection stopped may still have landed, so a collection that starts again
    //     also starts from nothing.
    auto collected = tab_statistics_are_collected();
    if (m_tab_statistics_were_collected != collected) {
        for (auto* widget : QApplication::topLevelWidgets()) {
            auto* window = as_if<BrowserWindow>(widget);
            if (!window)
                continue;
            for (int i = 0; i < window->tab_count(); ++i) {
                if (auto* tab = window->tab_at(i))
                    tab->clear_performance_stats();
            }
        }
    }
    m_tab_statistics_were_collected = collected;

    if (!HubConnection::the_if_connected())
        return;
    RemoteView::for_each([&](RemoteView& view) {
        view.set_nerd_stats_demand(merged.views.get(view.view_id()).value_or(NerdStatsDemand::None));
    });
}

void NerdTelemetry::tab_stats_did_change(Tab& tab)
{
    if (!s_the || !s_the->is_enabled())
        return;
    if (auto* window = window_of(tab))
        s_the->note_window_changed(*window);
}

void NerdTelemetry::note_window_changed(BrowserWindow& window)
{
    auto it = m_window_notifiers.find(&window);
    if (it == m_window_notifiers.end()) {
        WindowNotifier notifier;
        notifier.window = &window;
        // NB: The timer belongs to the window, so it goes with it.
        notifier.timer = new QTimer(&window);
        notifier.timer->setSingleShot(true);
        QObject::connect(notifier.timer, &QTimer::timeout, this, [this, key = &window] {
            if (auto notifier = m_window_notifiers.get(key); notifier.has_value())
                emit_window_changed(notifier->window.data());
        });
        QObject::connect(&window, &QObject::destroyed, this, [this, key = &window] {
            m_window_notifiers.remove(key);
        });
        m_window_notifiers.set(&window, move(notifier));
        it = m_window_notifiers.find(&window);
    }
    auto& notifier = it->value;
    if (notifier.timer->isActive())
        return;
    Optional<u64> since_last;
    if (notifier.since_last_emission.isValid())
        since_last = static_cast<u64>(notifier.since_last_emission.elapsed());
    notifier.timer->start(static_cast<int>(nerd_emission_delay_ms(since_last, sample_interval_ms())));
}

void NerdTelemetry::emit_window_changed(BrowserWindow* window)
{
    if (!window || !is_enabled())
        return;
    if (auto it = m_window_notifiers.find(window); it != m_window_notifiers.end())
        it->value.since_last_emission.start();
    emit nerd_stats_changed(window);
}

Optional<NerdScope> NerdTelemetry::scope_of(Tab const& tab)
{
    auto* window = window_of(tab);
    if (window && window->is_private() == WebView::IsPrivate::Yes)
        return NerdScope::from(WebView::IsPrivate::Yes, {});
    if (tab.is_loaded()) {
        // NB: The Hub names every session's identity, the default one included, so an empty one is not known yet.
        if (tab.view().is_private() == WebView::IsPrivate::No && tab.view().identity_id().is_empty())
            return {};
        return NerdScope::from(tab.view().is_private(), tab.view().identity_id());
    }
    if (auto const& deferred = tab.deferred_tab(); deferred.has_value() && deferred->identity_id.has_value())
        return NerdScope::from(WebView::IsPrivate::No, *deferred->identity_id);
    return {};
}

Optional<NerdScope> NerdTelemetry::scope_of(BrowserWindow const& window)
{
    if (window.is_private() == WebView::IsPrivate::Yes)
        return NerdScope::from(WebView::IsPrivate::Yes, {});
    // NB: A window of unknown identity may be a named identity's, so it is not taken for the default one, whose policy
    //     shows the most (NerdMode.md §4.1, "omit figures whose scope cannot be established").
    if (auto* tab = window.current_tab())
        return scope_of(*tab);
    return {};
}

Optional<String> NerdTelemetry::identity_name(StringView identity_id)
{
    if (identity_id.is_empty())
        return {};
    // NB: Only a loaded tab knows its identity's name. Tab::view() asserts on one that has not loaded.
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = as_if<BrowserWindow>(widget);
        if (!window || window->is_private() == WebView::IsPrivate::Yes)
            continue;
        for (int i = 0; i < window->tab_count(); ++i) {
            auto* tab = window->tab_at(i);
            if (!tab || !tab->is_loaded() || tab->view().identity_id() != identity_id)
                continue;
            if (auto const& name = tab->view().identity_name(); !name.is_empty())
                return name;
        }
    }
    return {};
}

NerdTabInventory NerdTelemetry::tab_inventory(NerdScope const& scope)
{
    NerdTabInventory inventory;
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = as_if<BrowserWindow>(widget);
        if (!window)
            continue;
        for (int i = 0; i < window->tab_count(); ++i) {
            auto* tab = window->tab_at(i);
            if (!tab || !nerd_scope_includes(scope, scope_of(*tab)))
                continue;
            ++inventory.total;
            if (tab->is_loaded())
                ++inventory.loaded;
            else if (tab->deferred_tab().has_value() && tab->deferred_tab()->discarded_tab_state_id.has_value())
                ++inventory.discarded;
            else
                ++inventory.deferred;
        }
    }
    return inventory;
}

Optional<WebView::BrowserTelemetrySnapshot> NerdTelemetry::scoped_browser_telemetry_for(NerdScopeKind kind)
{
    auto const& snapshot = BrowserTelemetry::the().snapshot();
    if (!snapshot.has_value())
        return {};
    return scoped_browser_telemetry(*snapshot, kind);
}

static String url_without_credentials(URL::URL url)
{
    if (url.includes_credentials()) {
        url.set_username(""sv);
        url.set_password(""sv);
    }
    return url.serialize();
}

TabNerdSnapshot NerdTelemetry::snapshot_for(Tab const& tab)
{
    TabNerdSnapshot snapshot;
    snapshot.title = ak_string_from_qstring(tab.title());
    snapshot.url = url_without_credentials(tab.url());
    snapshot.scope = scope_of(tab);
    snapshot.is_pinned = tab.is_pinned();
    snapshot.memory_limit_bytes = Application::the().web_content_memory_limit_bytes();

    // NB: Tab::view() asserts on a tab that has not loaded, and nothing here may load one.
    if (!tab.is_loaded()) {
        auto const& deferred = tab.deferred_tab();
        snapshot.lifecycle = deferred.has_value() && deferred->discarded_tab_state_id.has_value() ? NerdTabLifecycle::Discarded : NerdTabLifecycle::Deferred;
        return snapshot;
    }

    auto const& view = tab.view();
    snapshot.lifecycle = NerdTabLifecycle::Loaded;
    snapshot.is_visible = view.published_system_visibility_state() == Web::HTML::VisibilityState::Visible;
    snapshot.is_loading = tab.is_loading();
    snapshot.renderer_crashed = view.crash_overlay_active();
    snapshot.device_pixel_ratio = view.device_pixel_ratio();
    snapshot.zoom_level = view.zoom_level();
    if (!snapshot.renderer_crashed && view.web_content_pid() > 0)
        snapshot.pid = view.web_content_pid();

    // NB: A sample is of the process that hosted the tab when it arrived. One from before a crash or a swap to another
    //     process would pair the old child ID with the new PID, and a link would follow it to the wrong process.
    if (nerd_tab_sample_is_current(tab_statistics_are_collected(), snapshot.pid, tab.performance_stats_pid())) {
        auto const& stats = tab.performance_stats();
        if (stats.memory_bytes.has_value() || stats.cpu_percent.has_value())
            snapshot.performance = stats;
        snapshot.child_id = stats.top_level_child_id;
    }

    snapshot.navigation = view.navigation_stats();
    if (auto const& renderer = view.renderer_nerd_stats(); renderer.has_value() && snapshot.is_visible) {
        auto received_at = view.renderer_nerd_stats_received_at();
        if (received_at.has_value() && MonotonicTime::now() - *received_at <= nerd_renderer_stats_max_age)
            snapshot.renderer = renderer;
    }
    snapshot.compositor = view.compositor_frame_stats();

    if (auto blocking = view.content_blocking_snapshot(); blocking.enabled())
        snapshot.blocked_request_count = blocking.blocked_request_count;

    if (snapshot.performance.has_value())
        snapshot.pressure = nerd_pressure_level(*snapshot.performance, snapshot.renderer, snapshot.memory_limit_bytes);
    return snapshot;
}

}
