/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ScopeGuard.h>
#include <LibTest/TestCase.h>
#include <UI/Qt/PlainText.h>

#include <QApplication>
#include <QHelpEvent>
#include <QWidget>

// The browser installs PlainTextEventFilter on the whole application, so every QEvent::ToolTip goes through it before
// any widget sees it. Nerd Mode's custom-painted surfaces (NerdMode.md §5.1B, §5.3 and §7) only reach the user if their
// tooltips survive that filter.

// The tooltip window is a child of the widget it describes, so one left over from another test is never mistaken for it.
// On Windows it has no parent, so there the first one shown counts.
static QWidget* shown_tooltip_window([[maybe_unused]] QWidget const& owner)
{
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (widget->windowType() != Qt::ToolTip || !widget->isVisible())
            continue;
#if !defined(Q_OS_WINDOWS)
        if (widget->parentWidget() != &owner)
            continue;
#endif
        return widget;
    }
    return nullptr;
}

static void send_tooltip_event(QWidget& widget, QPoint position)
{
    QHelpEvent event(QEvent::ToolTip, position, widget.mapToGlobal(position));
    QApplication::sendEvent(&widget, &event);
}

static void hide_any_tooltip()
{
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (widget->windowType() == Qt::ToolTip && widget->isVisible())
            widget->close();
    }
    QApplication::processEvents();
}

TEST_CASE(widget_tooltip_is_shown_as_plain_text_with_its_accessible_name)
{
    Ladybird::PlainTextEventFilter filter;
    qApp->installEventFilter(&filter);
    ScopeGuard remove_filter = [&] {
        qApp->removeEventFilter(&filter);
        hide_any_tooltip();
    };

    QWidget window;
    window.resize(200, 100);
    auto* child = new QWidget(&window);
    child->setGeometry(10, 10, 100, 40);
    child->setToolTip(QStringLiteral("<b>PID</b> 41202"));
    window.show();

    send_tooltip_event(*child, { 5, 5 });
    auto* tooltip = shown_tooltip_window(*child);
    VERIFY(tooltip);
    // The markup is kept as it was written, and is what assistive technology reads.
    EXPECT_EQ(tooltip->accessibleName(), QStringLiteral("<b>PID</b> 41202"));
}

TEST_CASE(widget_without_a_tooltip_shows_its_parent_s)
{
    Ladybird::PlainTextEventFilter filter;
    qApp->installEventFilter(&filter);
    ScopeGuard remove_filter = [&] {
        qApp->removeEventFilter(&filter);
        hide_any_tooltip();
    };

    QWidget window;
    window.resize(200, 100);
    auto* parent = new QWidget(&window);
    parent->setGeometry(0, 0, 200, 100);
    parent->setToolTip(QStringLiteral("Renderer 41202"));
    auto* child = new QWidget(parent);
    child->setGeometry(10, 10, 100, 40);
    window.show();

    send_tooltip_event(*child, { 5, 5 });
    auto* tooltip = shown_tooltip_window(*parent);
    VERIFY(tooltip);
    EXPECT_EQ(tooltip->accessibleName(), QStringLiteral("Renderer 41202"));
}

TEST_CASE(rows_are_read_out_with_the_accessible_text)
{
    QWidget window;
    window.resize(200, 100);
    window.show();
    ScopeGuard hide = [] { hide_any_tooltip(); };

    Ladybird::ToolTipContent content {
        .text = QStringLiteral("Example"),
        .rect = {},
        .rows = { { QStringLiteral("CPU"), QStringLiteral("2.1%") }, { QStringLiteral("Memory"), QStringLiteral("84 MB") } },
        .accessible_text = QStringLiteral("Example. CPU 2.1%. Memory 84 MB."),
    };
    Ladybird::show_tooltip(window.mapToGlobal(QPoint(5, 5)), content, window);
    auto* tooltip = shown_tooltip_window(window);
    VERIFY(tooltip);
    EXPECT_EQ(tooltip->accessibleName(), QStringLiteral("Example. CPU 2.1%. Memory 84 MB."));
    // A tooltip with rows has room for them under the text.
    EXPECT(tooltip->height() > tooltip->fontMetrics().height() * 2);
}
