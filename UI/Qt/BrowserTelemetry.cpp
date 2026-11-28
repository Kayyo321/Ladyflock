/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/BrowserTelemetry.h>
#include <UI/Qt/HubConnection.h>

namespace Ladybird {

BrowserTelemetry& BrowserTelemetry::the()
{
    static auto* telemetry = new BrowserTelemetry;
    return *telemetry;
}

void BrowserTelemetry::set_snapshot(WebView::BrowserTelemetrySnapshot snapshot)
{
    // NB: The Hub may have sent a summary before it heard that the UI stopped asking.
    if (!has_flag(m_demand, WebView::NerdStatsDemand::BrowserSummary))
        return;
    m_snapshot = move(snapshot);
    emit browser_telemetry_changed();
}

void BrowserTelemetry::set_demand(WebView::NerdStatsDemand demand)
{
    demand &= WebView::NerdStatsDemand::TabStats | WebView::NerdStatsDemand::BrowserSummary;
    if (m_demand == demand)
        return;
    m_demand = demand;
    send_demand_if_changed();
    if (!has_flag(m_demand, WebView::NerdStatsDemand::BrowserSummary) && m_snapshot.has_value()) {
        m_snapshot.clear();
        emit browser_telemetry_changed();
    }
}

void BrowserTelemetry::send_demand_if_changed()
{
    if (m_sent_demand == m_demand)
        return;
    auto* hub = HubConnection::the_if_connected();
    if (!hub)
        return;
    hub->async_set_nerd_stats_demand(m_demand);
    m_sent_demand = m_demand;
}

void BrowserTelemetry::hub_connection_did_initialize()
{
    m_sent_demand = WebView::NerdStatsDemand::None;
    send_demand_if_changed();
}

}
