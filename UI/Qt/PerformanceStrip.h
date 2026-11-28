/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashMap.h>
#include <AK/kmalloc.h>
#include <UI/Qt/NerdTelemetry.h>
#include <UI/Qt/NerdWindowPresentation.h>

#include <QObject>
#include <QPointer>

namespace Ladybird {

class BrowserWindow;
class PerformanceMonitorWidget;
class Tab;

// Feeds a window's telemetry strip (NerdMode.md §5.2) from the tab the toolbar shows, and carries out what its segments
// do. While the strip shows in Nerd Mode it holds the window's interest in what it shows; while it is hidden, or shows the
// legacy monitor's columns, it asks for nothing, and the legacy monitor's own collection is the Hub's.
class PerformanceStrip final : public QObject {
public:
    AK_ALLOC_WITH_KMALLOC;

    PerformanceStrip(QWidget& toolbar, PerformanceMonitorWidget&);

    // The tab the toolbar shows, or nothing. A tab that has not loaded shows no figures of its own, and is never loaded.
    void bind(Tab*);
    // Whether the row shows, and in which layout, as the toolbar decided.
    void set_visibility(NerdStripVisibility);

private:
    BrowserWindow* browser_window() const;
    bool shows_nerd_strip() const { return m_visibility.row_is_visible && m_visibility.uses_nerd_layout; }
    void refresh();
    void update_interest();
    void activate(NerdStripSegmentID);

    QWidget& m_toolbar;
    PerformanceMonitorWidget& m_widget;
    QPointer<Tab> m_tab;
    // NB: Deleting it drops every connection to the bound tab at once.
    QPointer<QObject> m_tab_connections;
    NerdStripVisibility m_visibility;
    NerdTelemetry::Interest m_interest;
    // For each tab the strip showed, the segments that had a reading for it, which keep their slots from then on.
    HashMap<Tab const*, NerdStripSegmentSet> m_segments_with_readings;
};

}
