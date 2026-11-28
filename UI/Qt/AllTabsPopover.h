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
#include <UI/Qt/NerdPresentation.h>
#include <UI/Qt/NerdTelemetry.h>
#include <UI/Qt/PlainText.h>
#include <UI/Qt/Popover.h>

#include <QIcon>
#include <QPointer>

class QLabel;
class QLineEdit;
class QScrollArea;
class QTimer;

namespace Ladybird {

class AllTabsList;

// What the search field of the all-tabs list asks for (NerdMode.md §5.6). In Nerd Mode, a word can filter by a tab's
// figures: "pid:41202" by its WebContent PID, "ram:>100" by memory over 100 MB (decimal, as shown), "cpu:>10" by CPU over
// 10%, and "discarded", "loaded" or "shared" by its state. "<" works for ram: and cpu: too. Every other word, a malformed
// filter included, is text that the title or site must contain, as without Nerd Mode.
struct AllTabsQuery {
    enum class Comparison : u8 {
        GreaterThan,
        LessThan,
    };
    struct Threshold {
        Comparison comparison { Comparison::GreaterThan };
        double value { 0 };

        bool operator==(Threshold const&) const = default;
    };

    Optional<pid_t> pid;
    Optional<Threshold> memory_megabytes;
    Optional<Threshold> cpu_percent;
    bool discarded { false };
    bool loaded { false };
    bool shared { false };
    // The words left, in order and joined by single spaces.
    QString text;

    // Whether any of the figures filters, which only an open tab has.
    bool has_nerd_filter() const { return pid.has_value() || memory_megabytes.has_value() || cpu_percent.has_value() || discarded || loaded || shared; }
};
AllTabsQuery parse_all_tabs_query(QString const& query, bool nerd_mode);
// Whether a tab matches. A tab without the figure a filter asks about, such as one with no memory reading yet, does not.
bool all_tabs_query_matches(AllTabsQuery const&, QString const& title, QString const& detail, TabNerdSnapshot const*);

// The figures of a row in Nerd Mode: "64.2 MB · 3.4% CPU · PID 41202", with "*" on what a shared process counts in full,
// "Discarded · No live renderer" for a discarded tab, or nothing while there is no reading.
Optional<String> all_tabs_nerd_stats_text(TabNerdSnapshot const&);
// The row's whole detail: the figures, then the site, "64.2 MB · 3.4% CPU · PID 41202 · example.com".
String all_tabs_nerd_detail_text(TabNerdSnapshot const&, StringView site);
// A row's tooltip: its detail, then a line for pressure above normal and one for processes shared with other tabs.
String all_tabs_nerd_tooltip_text(TabNerdSnapshot const&, StringView site);
// The widest forms of the figures, which a row reserves room for so that they never push its title about.
ReadonlySpan<StringView> all_tabs_nerd_stats_width_templates();
// The tooltip of a row of an all-tabs list, when the widget is one: its Nerd Mode detail, pressure and shared-process
// note (NerdMode.md §5.6). PlainTextEventFilter takes every tooltip event, so it asks for this one here.
Optional<ToolTipContent> all_tabs_list_tooltip_at(QWidget const&, QPoint);

// How many of the list's tabs are in each state.
struct AllTabsCounts {
    u32 total { 0 };
    u32 loaded { 0 };
    // Restored from an earlier run, and not loaded yet.
    u32 deferred { 0 };
    u32 discarded { 0 };
};
AllTabsCounts all_tabs_counts(ReadonlySpan<TabNerdSnapshot>);
// The header of the list in Nerd Mode: "18 tabs (12 loaded, 6 discarded) · 612 MB WebContent RAM (dedup)". The tabs are
// the list's own, the window's; the memory is every WebContent process of the browser counted once, from the browser
// summary, which is left out when there is none or the scope may not show it.
String all_tabs_summary_text(AllTabsCounts const&, Optional<WebView::BrowserTelemetrySnapshot> const&, NerdScopeKind);

// Every tab in the window, with a field that searches them.
class AllTabsPopover final : public Popover {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit AllTabsPopover(QWidget* parent);
    virtual ~AllTabsPopover() override;

    struct Entry {
        QIcon icon;
        QString title;
        QString detail;
        bool is_current { false };
        // A tab on display beside the current one, as the other side of a split view.
        bool is_visible { false };
        // The tab the entry stands for, so the row picked with the keyboard stays on it as tabs open and close.
        QPointer<QObject> tab;
    };
    void set_tabs(Vector<Entry>);
    void set_recently_closed(Vector<Entry>);
    void update_chrome_style(QPalette const&);

    Function<void(size_t)> on_tab_activated;
    Function<void(size_t)> on_recently_closed_activated;

private:
    virtual void showEvent(QShowEvent*) override;
    virtual void hideEvent(QHideEvent*) override;
    virtual bool eventFilter(QObject*, QEvent*) override;

    void update_search();
    void filter_recently_closed(AllTabsQuery const&);

    // Nerd Mode. The figures are read again once a second while the list is open.
    bool nerd_mode_is_on() const;
    void ensure_nerd_interest();
    void update_nerd_state();
    void refresh_nerd_stats();
    void update_summary();

    QLineEdit* m_search_field { nullptr };
    QLabel* m_summary { nullptr };
    QScrollArea* m_scroll_area { nullptr };
    AllTabsList* m_tab_list { nullptr };
    QWidget* m_recently_closed_section { nullptr };
    AllTabsList* m_recently_closed_list { nullptr };
    QTimer* m_nerd_refresh_timer { nullptr };
    NerdTelemetry::Interest m_nerd_interest;
};

}
