/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/kmalloc.h>
#include <LibWebView/TabNerdStats.h>

#include <QObject>

namespace Ladybird {

// The browser-wide Nerd Mode figures that the UI holds (NerdMode.md §4.1): the Hub's latest summary, with this process's
// own reading added when the Hub runs apart, and what the UI's surfaces asked the Hub for. Application stores it, and
// surfaces watch browser_telemetry_changed().
class BrowserTelemetry final : public QObject {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    static BrowserTelemetry& the();

    // The latest summary, or nothing while no surface asks for one.
    Optional<WebView::BrowserTelemetrySnapshot> const& snapshot() const { return m_snapshot; }
    void set_snapshot(WebView::BrowserTelemetrySnapshot);

    // What the UI's surfaces want of the Hub, browser-wide: TabStats and BrowserSummary. A change is sent on; turning the
    // summary off drops the one held, so a late one cannot show.
    WebView::NerdStatsDemand demand() const { return m_demand; }
    void set_demand(WebView::NerdStatsDemand);
    // A new connection to the Hub has initialized, and its Hub has heard of no demand yet. What is wanted is sent again,
    // as a change that came while there was no connection could not be.
    void hub_connection_did_initialize();

signals:
    void browser_telemetry_changed();

private:
    BrowserTelemetry() = default;

    Optional<WebView::BrowserTelemetrySnapshot> m_snapshot;
    void send_demand_if_changed();

    // What the surfaces want, and what the Hub was last told, which can lag while there is no connection.
    WebView::NerdStatsDemand m_demand { WebView::NerdStatsDemand::None };
    WebView::NerdStatsDemand m_sent_demand { WebView::NerdStatsDemand::None };
};

}
