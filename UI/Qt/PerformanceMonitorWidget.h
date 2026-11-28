/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Array.h>
#include <AK/Function.h>
#include <AK/kmalloc.h>
#include <LibWebView/TabPerformanceStats.h>
#include <UI/Qt/NerdWindowPresentation.h>

#include <QStringList>
#include <QWidget>

class QAbstractButton;

namespace Ladybird {

class NerdStripSegmentButton;

// The row at the bottom of the page column. With only the legacy debug monitor on, it shows the current tab's six
// columns (CPU, MEM, PEAK, ↓, ↑, FPS). In Nerd Mode it is the telemetry strip (NerdMode.md §5.2): the current tab's
// segments from the start, the browser's summary at the end, each in a slot of its own reserved width. Segments hide in
// priority order on a narrow window, and those that act are focusable buttons with accessible names.
class PerformanceMonitorWidget final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit PerformanceMonitorWidget(QWidget* parent);
    virtual ~PerformanceMonitorWidget() override;

    // The legacy monitor's figures.
    void set_stats(WebView::TabPerformanceStats const&);
    virtual QSize sizeHint() const override;
    virtual QSize minimumSizeHint() const override;

    bool uses_nerd_layout() const { return m_uses_nerd_layout; }
    void set_uses_nerd_layout(bool);
    // What the strip shows. The segments shown follow the strip menu's choice, whatever the input's say.
    void set_nerd_input(NerdStripInput);
    NerdStripInput const& nerd_input() const { return m_nerd_input; }
    // The strip shows another tab now, so even a focused segment takes its new name with the next input.
    void did_change_tab() { m_tab_changed = true; }

    // The segments the person chose, which every window's strip shares.
    static NerdStripSegmentSet enabled_segments();
    static void set_segment_enabled(NerdStripSegmentID, bool);

    Function<void(NerdStripSegmentID)> on_segment_activated;
    // The choice of segments changed, from this strip's menu or another window's.
    Function<void()> on_enabled_segments_changed;

    // The segment's button while the strip has a slot for it and it fits, or nothing.
    QAbstractButton* segment_button(NerdStripSegmentID) const;
    Vector<NerdStripSegmentID> shown_segments() const;
    String snapshot_text() const { return nerd_strip_snapshot_text(m_nerd_input); }

private:
    virtual void paintEvent(QPaintEvent*) override;
    virtual void resizeEvent(QResizeEvent*) override;
    virtual void contextMenuEvent(QContextMenuEvent*) override;
    virtual void changeEvent(QEvent*) override;

    // The legacy monitor's six columns.
    QStringList text_segments() const;
    int label_width(size_t index) const;
    void paint_legacy(QPainter&);
    void paint_sparkline(QPainter&, Vector<double> const& history, int top) const;

    void update_nerd_segments();
    void lay_out_nerd_segments();
    void move_focus_out_of_strip(QWidget& focused);
    NerdStripSegmentButton& button_for(NerdStripSegmentID) const;

    WebView::TabPerformanceStats m_stats;

    bool m_uses_nerd_layout { false };
    NerdStripInput m_nerd_input;
    Vector<NerdStripSegment> m_nerd_segments;
    Vector<NerdStripPlacement> m_placements;
    bool m_tab_changed { false };
    Array<NerdStripSegmentButton*, nerd_strip_segment_count> m_buttons {};
};

}
