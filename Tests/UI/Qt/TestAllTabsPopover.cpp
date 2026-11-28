/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ScopeGuard.h>
#include <LibTest/TestCase.h>
#include <UI/Qt/AllTabsPopover.h>
#include <UI/Qt/PlainText.h>
#include <UI/Qt/StringUtils.h>

#include <QApplication>
#include <QFont>
#include <QFontMetrics>
#include <QHelpEvent>

using namespace Ladybird;
using Comparison = AllTabsQuery::Comparison;

static TabNerdSnapshot loaded_tab(u64 memory_bytes = 64'200'000, double cpu_percent = 3.4)
{
    TabNerdSnapshot snapshot;
    snapshot.title = "Example"_string;
    snapshot.url = "https://example.com/"_string;
    snapshot.scope = NerdScope::from(WebView::IsPrivate::No, ""sv);
    snapshot.lifecycle = NerdTabLifecycle::Loaded;
    snapshot.pid = 41202;
    snapshot.child_id = 7;
    WebView::TabPerformanceStats performance;
    performance.memory_bytes = memory_bytes;
    performance.cpu_percent = cpu_percent;
    snapshot.performance = performance;
    return snapshot;
}

static TabNerdSnapshot tab_in(NerdTabLifecycle lifecycle)
{
    TabNerdSnapshot snapshot;
    snapshot.title = "Example"_string;
    snapshot.lifecycle = lifecycle;
    return snapshot;
}

TEST_CASE(query_without_nerd_mode_is_plain_text)
{
    auto query = parse_all_tabs_query(QStringLiteral("  pid:41202 loaded  "), false);
    EXPECT(!query.has_nerd_filter());
    EXPECT_EQ(query.text, QStringLiteral("pid:41202 loaded"));
}

TEST_CASE(query_parses_nerd_prefixes)
{
    auto query = parse_all_tabs_query(QStringLiteral("pid:41202"), true);
    EXPECT_EQ(query.pid, 41202);
    EXPECT(query.text.isEmpty());

    query = parse_all_tabs_query(QStringLiteral("ram:>100"), true);
    EXPECT(query.memory_megabytes == AllTabsQuery::Threshold { Comparison::GreaterThan, 100 });
    query = parse_all_tabs_query(QStringLiteral("RAM:<1.5GB"), true);
    EXPECT(query.memory_megabytes == AllTabsQuery::Threshold { Comparison::LessThan, 1500 });
    query = parse_all_tabs_query(QStringLiteral("ram:>250mb"), true);
    EXPECT(query.memory_megabytes == AllTabsQuery::Threshold { Comparison::GreaterThan, 250 });

    query = parse_all_tabs_query(QStringLiteral("cpu:>10"), true);
    EXPECT(query.cpu_percent == AllTabsQuery::Threshold { Comparison::GreaterThan, 10 });
    query = parse_all_tabs_query(QStringLiteral("cpu:<2.5%"), true);
    EXPECT(query.cpu_percent == AllTabsQuery::Threshold { Comparison::LessThan, 2.5 });

    query = parse_all_tabs_query(QStringLiteral("Discarded"), true);
    EXPECT(query.discarded);
    query = parse_all_tabs_query(QStringLiteral("loaded shared"), true);
    EXPECT(query.loaded);
    EXPECT(query.shared);
    EXPECT(query.text.isEmpty());
}

TEST_CASE(query_keeps_malformed_filters_and_other_words_as_text)
{
    for (auto const* text : { "pid:", "pid:abc", "pid:-3", "ram:>x", "ram:100", "ram:>100tb", "cpu:>10s", "cpu:" }) {
        auto query = parse_all_tabs_query(QString::fromUtf8(text), true);
        EXPECT(!query.has_nerd_filter());
        EXPECT_EQ(query.text, QString::fromUtf8(text));
    }

    auto query = parse_all_tabs_query(QStringLiteral("ram:>100   git  hub cpu:>5"), true);
    EXPECT(query.memory_megabytes == AllTabsQuery::Threshold { Comparison::GreaterThan, 100 });
    EXPECT(query.cpu_percent == AllTabsQuery::Threshold { Comparison::GreaterThan, 5 });
    EXPECT_EQ(query.text, QStringLiteral("git hub"));
}

TEST_CASE(query_matches_by_figures)
{
    auto big = loaded_tab(312'000'000, 12);
    auto small = loaded_tab(48'000'000, 0.4);
    auto ram = parse_all_tabs_query(QStringLiteral("ram:>100"), true);
    EXPECT(all_tabs_query_matches(ram, QStringLiteral("Big"), QStringLiteral("example.com"), &big));
    EXPECT(!all_tabs_query_matches(ram, QStringLiteral("Small"), QStringLiteral("example.com"), &small));
    // NB: Memory counts in decimal megabytes, as the rows show it.
    auto exactly = loaded_tab(100'000'001);
    EXPECT(all_tabs_query_matches(ram, QStringLiteral("Tab"), {}, &exactly));

    auto cpu = parse_all_tabs_query(QStringLiteral("cpu:>10"), true);
    EXPECT(all_tabs_query_matches(cpu, QStringLiteral("Big"), {}, &big));
    EXPECT(!all_tabs_query_matches(cpu, QStringLiteral("Small"), {}, &small));

    auto pid = parse_all_tabs_query(QStringLiteral("pid:41202"), true);
    EXPECT(all_tabs_query_matches(pid, QStringLiteral("Big"), {}, &big));
    big.pid = 41203;
    EXPECT(!all_tabs_query_matches(pid, QStringLiteral("Big"), {}, &big));

    // A tab with no reading yet matches no filter by its figures.
    auto unread = loaded_tab();
    unread.performance.clear();
    EXPECT(!all_tabs_query_matches(ram, QStringLiteral("Tab"), {}, &unread));
    EXPECT(!all_tabs_query_matches(cpu, QStringLiteral("Tab"), {}, &unread));
    // Nor does a row without figures, as the recently closed tabs are.
    EXPECT(!all_tabs_query_matches(ram, QStringLiteral("Tab"), {}, nullptr));
    EXPECT(all_tabs_query_matches(parse_all_tabs_query(QStringLiteral("tab"), true), QStringLiteral("Tab"), {}, nullptr));

    // The figures and the text must both match.
    auto mixed = parse_all_tabs_query(QStringLiteral("ram:>100 example"), true);
    auto other_big = loaded_tab(312'000'000);
    EXPECT(all_tabs_query_matches(mixed, QStringLiteral("Big"), QStringLiteral("example.com"), &other_big));
    EXPECT(!all_tabs_query_matches(mixed, QStringLiteral("Big"), QStringLiteral("ladybird.org"), &other_big));
}

TEST_CASE(query_matches_by_lifecycle_and_sharing)
{
    auto loaded = loaded_tab();
    auto discarded = tab_in(NerdTabLifecycle::Discarded);
    auto deferred = tab_in(NerdTabLifecycle::Deferred);
    auto query = parse_all_tabs_query(QStringLiteral("discarded"), true);
    EXPECT(all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &discarded));
    EXPECT(!all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &loaded));
    EXPECT(!all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &deferred));

    query = parse_all_tabs_query(QStringLiteral("loaded"), true);
    EXPECT(all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &loaded));
    EXPECT(!all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &discarded));
    EXPECT(!all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &deferred));

    query = parse_all_tabs_query(QStringLiteral("shared"), true);
    EXPECT(!all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &loaded));
    loaded.performance->other_tabs_sharing_processes = 1;
    EXPECT(all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &loaded));
    // A process that crashed is shared with no one.
    loaded.renderer_crashed = true;
    EXPECT(!all_tabs_query_matches(query, QStringLiteral("Tab"), {}, &loaded));
    EXPECT(!all_tabs_query_matches(parse_all_tabs_query(QStringLiteral("pid:41202"), true), QStringLiteral("Tab"), {}, &loaded));
}

TEST_CASE(row_detail_text)
{
    auto loaded = loaded_tab();
    EXPECT_EQ(all_tabs_nerd_stats_text(loaded), "64.2 MB · 3.4% CPU · PID 41202"_string);
    EXPECT_EQ(all_tabs_nerd_detail_text(loaded, "example.com"sv), "64.2 MB · 3.4% CPU · PID 41202 · example.com"_string);

    loaded.performance->other_tabs_sharing_processes = 2;
    EXPECT_EQ(all_tabs_nerd_stats_text(loaded), "64.2 MB* · 3.4% CPU · PID 41202"_string);
    loaded.performance->is_partial = true;
    EXPECT_EQ(all_tabs_nerd_stats_text(loaded), "≥64.2 MB* · 3.4% CPU · PID 41202"_string);

    auto unread = loaded_tab();
    unread.performance.clear();
    EXPECT_EQ(all_tabs_nerd_stats_text(unread), "PID 41202"_string);
    unread.pid.clear();
    EXPECT(!all_tabs_nerd_stats_text(unread).has_value());
    EXPECT_EQ(all_tabs_nerd_detail_text(unread, "example.com"sv), "example.com"_string);

    EXPECT_EQ(all_tabs_nerd_detail_text(tab_in(NerdTabLifecycle::Discarded), "example.com"sv), "Discarded · No live renderer · example.com"_string);
    EXPECT_EQ(all_tabs_nerd_stats_text(tab_in(NerdTabLifecycle::Deferred)), "Not loaded · No live renderer"_string);
    auto crashed = loaded_tab();
    crashed.renderer_crashed = true;
    EXPECT_EQ(all_tabs_nerd_stats_text(crashed), "Renderer crashed · No live renderer"_string);
}

TEST_CASE(row_tooltip_text)
{
    auto loaded = loaded_tab();
    EXPECT_EQ(all_tabs_nerd_tooltip_text(loaded, "example.com"sv), "64.2 MB · 3.4% CPU · PID 41202 · example.com"_string);

    loaded.pressure = WebView::PressureLevel::High;
    loaded.performance->other_tabs_sharing_processes = 1;
    EXPECT_EQ(all_tabs_nerd_tooltip_text(loaded, "example.com"sv), "64.2 MB* · 3.4% CPU · PID 41202 · example.com\nPressure: High: near the memory limit or CPU saturated\n* Includes processes shared with other tabs"_string);

    // A tab without a live renderer has no pressure or sharing to speak of.
    auto discarded = tab_in(NerdTabLifecycle::Discarded);
    discarded.pressure = WebView::PressureLevel::High;
    EXPECT_EQ(all_tabs_nerd_tooltip_text(discarded, "example.com"sv), "Discarded · No live renderer · example.com"_string);
}

// The browser's PlainTextEventFilter takes every tooltip event before a widget sees it, so a row's tooltip only shows
// if the filter knows the list. Otherwise the event goes on to the list's parents, and the row has no tooltip.
TEST_CASE(row_tooltips_reach_the_list_through_the_plain_text_filter)
{
    AllTabsPopover popover(nullptr);
    EXPECT(!all_tabs_list_tooltip_at(popover, {}).has_value());

    Vector<QWidget*> lists;
    for (auto* child : popover.findChildren<QWidget*>()) {
        if (all_tabs_list_tooltip_at(*child, {}).has_value())
            lists.append(child);
    }
    // The open tabs and the recently closed ones.
    EXPECT_EQ(lists.size(), 2u);
    VERIFY(!lists.is_empty());

    Ladybird::PlainTextEventFilter filter;
    qApp->installEventFilter(&filter);
    ScopeGuard remove_filter = [&] { qApp->removeEventFilter(&filter); };

    // The list answers for its rows, so a parent's tooltip is not shown in their place.
    popover.setToolTip(QStringLiteral("Parent"));
    auto* list = lists.first();
    QHelpEvent event(QEvent::ToolTip, { 4, 4 }, list->mapToGlobal(QPoint(4, 4)));
    QApplication::sendEvent(list, &event);
    EXPECT(event.isAccepted());
    for (auto* widget : QApplication::topLevelWidgets())
        EXPECT(widget->windowType() != Qt::ToolTip || !widget->isVisible());
}

TEST_CASE(row_figures_fit_the_width_reserved_for_them)
{
    QFont font;
    font.setPixelSize(11);
    font.setFeature(QFont::Tag("tnum"), 1);
    QFontMetrics metrics(font);
    int reserved = 0;
    for (auto text : all_tabs_nerd_stats_width_templates())
        reserved = max(reserved, metrics.horizontalAdvance(qstring_from_ak_string(text)));

    auto widest = loaded_tab(999'900'000, 1234.5);
    widest.pid = 4194304;
    widest.performance->other_tabs_sharing_processes = 1;
    widest.performance->is_partial = true;
    for (auto const& snapshot : { widest, loaded_tab(9'900'000'000, 9999.9), tab_in(NerdTabLifecycle::Discarded), tab_in(NerdTabLifecycle::Deferred) })
        EXPECT(metrics.horizontalAdvance(qstring_from_ak_string(*all_tabs_nerd_stats_text(snapshot))) <= reserved);
}

TEST_CASE(header_summary)
{
    Vector<TabNerdSnapshot> tabs;
    for (int i = 0; i < 12; ++i)
        tabs.append(loaded_tab());
    for (int i = 0; i < 6; ++i)
        tabs.append(tab_in(NerdTabLifecycle::Discarded));
    auto counts = all_tabs_counts(tabs);
    EXPECT_EQ(counts.total, 18u);
    EXPECT_EQ(counts.loaded, 12u);
    EXPECT_EQ(counts.discarded, 6u);
    EXPECT_EQ(counts.deferred, 0u);

    WebView::BrowserTelemetrySnapshot browser;
    browser.total_memory_bytes = 1'120'000'000;
    browser.total_process_count = 14;
    browser.by_process_type.append({ .type = WebView::ProcessType::Browser, .count = 1, .memory_bytes = 300'000'000, .cpu_percent = 2 });
    browser.by_process_type.append({ .type = WebView::ProcessType::WebContent, .count = 6, .memory_bytes = 612'000'000, .cpu_percent = 9 });
    EXPECT_EQ(all_tabs_summary_text(counts, browser, NerdScopeKind::Default), "18 tabs (12 loaded, 6 discarded) · 612 MB WebContent RAM (dedup)"_string);
    // The process type breakdown names nothing, so a private window shows it too.
    EXPECT_EQ(all_tabs_summary_text(counts, browser, NerdScopeKind::Private), "18 tabs (12 loaded, 6 discarded) · 612 MB WebContent RAM (dedup)"_string);
    browser.is_partial = true;
    EXPECT_EQ(all_tabs_summary_text(counts, browser, NerdScopeKind::NamedIdentity), "18 tabs (12 loaded, 6 discarded) · ≥612 MB WebContent RAM (dedup)"_string);

    // Without a browser summary, only the list's own counts are shown.
    EXPECT_EQ(all_tabs_summary_text(counts, {}, NerdScopeKind::Default), "18 tabs (12 loaded, 6 discarded)"_string);

    // A restored tab that was never selected is neither loaded nor discarded.
    tabs.append(tab_in(NerdTabLifecycle::Deferred));
    EXPECT_EQ(all_tabs_summary_text(all_tabs_counts(tabs), {}, NerdScopeKind::Default), "19 tabs (12 loaded, 6 discarded, 1 not loaded)"_string);
    EXPECT_EQ(all_tabs_summary_text(all_tabs_counts(Vector { loaded_tab() }), {}, NerdScopeKind::Default), "1 tab (1 loaded, 0 discarded)"_string);
}
