/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/HashTable.h>
#include <LibRequests/RequestControlClient.h>
#include <LibWebView/Application.h>
#include <LibWebView/CanonicalNavigable.h>
#include <LibWebView/CanonicalTraversable.h>
#include <LibWebView/ProcessManager.h>
#include <LibWebView/RequestServerManager.h>
#include <LibWebView/TabDiscarder.h>
#include <LibWebView/TabNerdStats.h>
#include <LibWebView/TabPerformanceMonitor.h>
#include <LibWebView/ViewImplementation.h>
#include <LibWebView/WebContentClient.h>
#include <LibWebView/WebContentPage.h>
#include <LibWebView/WorkerAgentManager.h>

namespace WebView {

static TabPerformanceMonitor* s_monitor;

static WebContentClient* process_holding_request_server_client(int client_id)
{
    WebContentClient* process = nullptr;
    WebContentClient::for_each_client([&](WebContentClient& client) {
        if (!client.request_server_site_bindings().has_client(client_id))
            return IterationDecision::Continue;
        process = &client;
        return IterationDecision::Break;
    });
    if (process)
        return process;
    return WorkerAgentManager::the().host_of_request_server_client(client_id);
}

TabPerformanceMonitor& TabPerformanceMonitor::the()
{
    if (!s_monitor)
        s_monitor = new TabPerformanceMonitor;
    return *s_monitor;
}

TabPerformanceMonitor::TabPerformanceMonitor()
    : m_clock([] { return MonotonicTime::now(); })
{
    BrowserNerdStats::the().on_demand_change = [this] { update_demand(); };
    update_demand();
}

void TabPerformanceMonitor::set_clock(Function<MonotonicTime()> clock)
{
    m_clock = move(clock);
    schedule_next_sample();
}

void TabPerformanceMonitor::configure(Requests::RequestControlClient& requests)
{
    if (!s_monitor)
        return;
    auto const& reporting = s_monitor->m_network_usage_reporting;
    requests.async_set_network_attribution_epoch(s_monitor->m_attribution_epoch);
    requests.async_set_performance_monitor_enabled(reporting.is_enabled(), reporting.generation());
    if (!reporting.is_enabled()) {
        requests.on_network_usage = nullptr;
        return;
    }
    requests.on_network_usage = [](Vector<Requests::NetworkUsage> usage, u64 interval_microseconds, u64 generation) {
        // NB: A report that was queued before reporting was turned off and on again belongs to no current sampling.
        if (!s_monitor || !s_monitor->m_network_usage_reporting.accepts(generation))
            return;
        auto now = s_monitor->now();
        for (auto const& entry : usage) {
            // RequestServer names the client and its process names the page, so a process only charges its own pages.
            auto* process = process_holding_request_server_client(entry.client_id);
            if (!process)
                continue;
            Optional<u64> owner;
            // NB: What a worker on a thread of the process uses comes with no page.
            if (auto* page = process->page(entry.page_id)) {
                auto const& view = page->view();
                owner = view.owner_view_id().value_or(view.view_id());
            } else {
                owner = process->exclusive_performance_owner();
            }
            if (owner.has_value())
                s_monitor->tab(*owner).accumulator.add_network_bytes(now, interval_microseconds, entry.download_bytes, entry.upload_bytes, entry.attribution_epoch);
        }
    };
}

void TabPerformanceMonitor::configure_request_servers()
{
    Application::request_server_manager().for_each_instance([](RequestServerInstance& instance) {
        configure(instance.control_client());
        return IterationDecision::Continue;
    });
}

void TabPerformanceMonitor::forget_view(u64 view_id)
{
    // NB: The view is going away, and its navigation listeners with it.
    if (s_monitor)
        s_monitor->m_tabs.remove(view_id);
}

void TabPerformanceMonitor::forget_all_tabs()
{
    for (auto const& [view_id, tab] : m_tabs) {
        if (!tab.navigation_listener_id.has_value())
            continue;
        if (auto view = ViewImplementation::find_view_by_id(view_id); view.has_value())
            view->remove_navigation_listener(*tab.navigation_listener_id);
    }
    m_tabs.clear();
}

void TabPerformanceMonitor::config_variable_changed(ConfigVariableID id)
{
    if (id == ConfigVariableID::ShowTabPerformanceMonitor || id == ConfigVariableID::NerdModeSampleIntervalMs)
        update_demand();
}

void TabPerformanceMonitor::nerd_mode_changed()
{
    update_demand();
}

void TabPerformanceMonitor::update_demand()
{
    auto const& settings = Application::settings();
    auto legacy = settings.config_variable_as_bool(ConfigVariableID::ShowTabPerformanceMonitor);
    // NB: The UI stops asking once Nerd Mode is off, but a demand that arrives late must not keep anything running.
    auto nerd_mode = settings.nerd_mode();
    auto nerd_tab_statistics = nerd_mode && BrowserNerdStats::the().wants(NerdStatsDemand::TabStats);
    auto browser_summary = nerd_mode && BrowserNerdStats::the().wants(NerdStatsDemand::BrowserSummary);

    auto samples_tabs = legacy || nerd_tab_statistics;
    // NB: The two demands are independent: the legacy monitor keeps its own cadence while Nerd Mode also asks.
    Optional<AK::Duration> nerd_interval;
    if (nerd_tab_statistics)
        nerd_interval = AK::Duration::from_milliseconds(settings.nerd_mode_sample_interval_ms());
    auto tab_interval = TelemetrySchedule::tab_interval_for(legacy, nerd_interval);

    // NB: Stopping drops every tab's history and baselines, so that sampling that resumes starts from fresh readings
    //     rather than averaging over the time it was off, and counts the documents' bytes as observed from then on.
    if (!samples_tabs && m_samples_tabs)
        forget_all_tabs();
    m_samples_tabs = samples_tabs;

    if (!browser_summary && m_schedule.runs_browser_summary())
        m_browser_summary.reset();

    auto now = this->now();
    m_schedule.set_tab_interval(now, tab_interval);
    m_schedule.set_browser_summary(now, browser_summary);

    // RequestServer reports network use only for the tab statistics, which the summary does not need.
    if (m_network_usage_reporting.set_enabled(samples_tabs))
        configure_request_servers();

    schedule_next_sample();
}

void TabPerformanceMonitor::schedule_next_sample()
{
    auto deadline = m_schedule.next_deadline();
    if (!deadline.has_value()) {
        m_timer = nullptr;
        return;
    }
    auto delay_microseconds = max<i64>(0, (*deadline - now()).to_microseconds());
    // NB: Rounded up, so that the timer does not fire just before the deadline and find nothing due.
    auto delay = AK::Duration::from_milliseconds((delay_microseconds + 999) / 1000);
    if (!m_timer) {
        m_timer = Core::Timer::create_single_shot(delay, [this] { sample(); });
        m_timer->start();
        return;
    }
    m_timer->restart(delay);
}

void TabPerformanceMonitor::sample()
{
    auto now = this->now();
    auto due = m_schedule.take_due(now);
    if (due.any()) {
        // NB: When both are due, they share one reading of each process.
        auto readings = read_processes();
        if (due.tab_statistics)
            sample_tabs(now, readings);
        if (due.browser_summary)
            sample_browser_summary(now, readings);
    }
    schedule_next_sample();
}

Vector<ProcessUsageReading> TabPerformanceMonitor::read_processes()
{
    auto& process_manager = Application::process_manager();
    Vector<ProcessUsageReading> readings;
    process_manager.for_each_process([&](Process& process) {
        readings.append({
            .child_id = process.child_id(),
            .pid = process.pid(),
            .type = process.type(),
            .usage = process_manager.resource_usage(process.pid()),
        });
    });
    return readings;
}

TabPerformanceMonitor::Tab& TabPerformanceMonitor::tab(u64 view_id)
{
    auto& tab = m_tabs.ensure(view_id);
    if (tab.looked_up_view)
        return tab;
    tab.looked_up_view = true;
    auto view = ViewImplementation::find_view_by_id(view_id);
    if (!view.has_value() || view->owner_view_id().has_value())
        return tab;
    // NB: The listeners only run while the tab is sampled, as forget_all_tabs() removes them.
    tab.navigation_listener_id = view->add_navigation_listener({
        .on_load_start = [this, view_id](URL::URL const&) {
            open_attribution_epoch();
            if (auto tab = m_tabs.get(view_id); tab.has_value())
                tab->accumulator.did_start_top_level_load(m_attribution_epoch); },
        .on_load_finish = [this, view_id](URL::URL const&) {
            // NB: A load that replaced the document is no longer pending by now.
            if (auto tab = m_tabs.get(view_id); tab.has_value())
                tab->accumulator.did_end_top_level_load_without_commit(); },
        .on_active_document_change = [this, view_id](URL::URL const&) {
            // NB: A traversal can replace the document without a load, and its requests start from here.
            open_attribution_epoch();
            if (auto tab = m_tabs.get(view_id); tab.has_value())
                tab->accumulator.did_replace_top_level_document(m_attribution_epoch); },
    });
    return tab;
}

void TabPerformanceMonitor::open_attribution_epoch()
{
    ++m_attribution_epoch;
    Application::request_server_manager().for_each_instance([&](RequestServerInstance& instance) {
        instance.control_client().async_set_network_attribution_epoch(m_attribution_epoch);
        return IterationDecision::Continue;
    });
}

void TabPerformanceMonitor::did_present(u64 view_id)
{
    if (s_monitor && s_monitor->m_samples_tabs)
        s_monitor->tab(view_id).accumulator.did_present(s_monitor->now());
}

void TabPerformanceMonitor::sample_tabs(MonotonicTime now, ReadonlySpan<ProcessUsageReading> readings)
{
    HashMap<u64, Optional<Core::Platform::ProcessResourceUsage>> usage_by_child;
    for (auto const& reading : readings)
        usage_by_child.set(reading.child_id, reading.usage);

    auto& process_manager = Application::process_manager();
    HashMap<u64, HashMap<u64, Core::Platform::ProcessResourceUsage>> processes;
    HashMap<u64, u32> processes_without_reading;
    HashMap<u64, HashTable<u64>> tabs_sharing_processes;
    process_manager.for_each_process([&](Process& process) {
        if (process.type() != ProcessType::WebContent)
            return;
        auto client = process.client<WebContentClient>();
        if (!client)
            return;
        auto owners = client->performance_owners();
        if (owners.is_empty())
            return;
        auto usage = usage_by_child.get(process.child_id()).value_or({});
        // NB: A process that several tabs share counts in full toward each of them. Each tab then reports how
        //     many other tabs share its processes, so the UI can show that the numbers overlap.
        for (auto owner : owners) {
            if (usage.has_value())
                processes.ensure(owner).set(process.child_id(), *usage);
            else
                ++processes_without_reading.ensure(owner);
            for (auto other_owner : owners) {
                if (other_owner != owner)
                    tabs_sharing_processes.ensure(owner).set(other_owner);
            }
        }
    });

    auto minimum_time_hidden = TabDiscarder::minimum_time_hidden_after_inactivity();
    ViewImplementation::for_each_view([&](ViewImplementation& view) {
        if (view.owner_view_id().has_value())
            return IterationDecision::Continue;
        Optional<u64> top_level_process;
        if (auto page = view.traversable().display_page())
            top_level_process = page->client().child_id();
        // NB: A renderer that exited leaves no process to link to, even while the page still names it.
        Optional<u64> top_level_child_id;
        if (top_level_process.has_value() && process_manager.find_child(*top_level_process).has_value())
            top_level_child_id = top_level_process;

        auto const& tab_processes = processes.ensure(view.view_id());
        auto unread = processes_without_reading.get(view.view_id()).value_or(0);
        auto stats = tab(view.view_id()).accumulator.sample(now, tab_processes, top_level_child_id, unread);
        if (auto sharing = tabs_sharing_processes.get(view.view_id()); sharing.has_value())
            stats.other_tabs_sharing_processes = sharing->size();

        stats.top_level_child_id = top_level_child_id;
        stats.process_count = tab_processes.size() + unread;
        view.traversable().for_each_in_subtree([&](CanonicalNavigable const& navigable) {
            if (navigable.has_remote_host() && navigable.replicated_state().has_value()
                && navigable.remote_host().client().child_id() != top_level_process)
                ++stats.subframe_count;
            return IterationDecision::Continue;
        });

        if (minimum_time_hidden.has_value()) {
            auto blockers = view.discard_blockers(ViewImplementation::DiscardReason::Inactivity, now);
            stats.discard_blockers = blockers;
            stats.seconds_until_discarded = seconds_until_discard_eligible(minimum_time_hidden, blockers, view.hidden_since(), view.discard_requested(), now);
        }

        if (view.on_performance_stats)
            view.on_performance_stats(stats);
        return IterationDecision::Continue;
    });
}

void TabPerformanceMonitor::sample_browser_summary(MonotonicTime now, ReadonlySpan<ProcessUsageReading> readings)
{
    auto snapshot = m_browser_summary.sample(now, readings);
    // NB: The first readings after the summary started only set the baseline for CPU.
    if (!snapshot.has_value())
        return;
    snapshot->gpu_painting_enabled = Application::the().compositor_gpu_painting_enabled();
    if (Application::request_server_options().http_disk_cache_mode != HTTPDiskCacheMode::Disabled) {
        auto& request_servers = Application::request_server_manager();
        snapshot->http_disk_cache_bytes = request_servers.measured_disk_cache_size();
        snapshot->http_disk_cache_limit_bytes = request_servers.disk_cache_size_limit();
    }
    BrowserNerdStats::the().publish_browser_telemetry(*snapshot);
}

}
