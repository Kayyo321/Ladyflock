/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ScopeGuard.h>
#include <LibCore/EventLoop.h>
#include <LibCore/ResourceImplementationFile.h>
#include <LibCore/System.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebView/ProcessManager.h>
#include <LibWebView/ProcessSnapshot.h>
#include <UI/Qt/ProcessManagerWindow.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPalette>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>

#if !defined(AK_OS_WINDOWS)
#    include <fcntl.h>
#    include <signal.h>
#    include <sys/wait.h>
#    include <unistd.h>
#endif

static Ladybird::ProcessManagerWindow::Source source_for(WebView::ProcessManager& manager)
{
    return {
        .take_snapshots = [&manager] { return WebView::process_snapshots(manager); },
        .end_process = [&manager](u64 child_id) { return WebView::end_process(manager, child_id); },
        .favicon_hash = {},
        .favicon_png = {},
    };
}

TEST_CASE(palette_changes_do_not_reenter_style_updates)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    WebView::ProcessManager manager;
    Ladybird::ProcessManagerWindow window(source_for(manager));
    window.ensurePolished();

    for (auto color : { Qt::black, Qt::white, Qt::black }) {
        auto palette = window.palette();
        palette.setColor(QPalette::Window, color);
        window.setPalette(palette);
        EXPECT(window.styleSheet().isEmpty());
        EXPECT_EQ(window.palette().color(QPalette::Window), QColor(color));
    }

    auto* processes = window.findChild<QTreeWidget*>();
    EXPECT(processes);
    EXPECT_EQ(processes->columnCount(), 5);
    EXPECT(processes->headerItem()->textAlignment(0) & Qt::AlignLeft);
    for (int column = 1; column < 5; ++column)
        EXPECT(processes->headerItem()->textAlignment(column) & Qt::AlignRight);
}

TEST_CASE(search_keeps_matching_child_processes_visible)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    WebView::ProcessManager manager;
    Ladybird::ProcessManagerWindow window(source_for(manager));
    auto* processes = window.findChild<QTreeWidget*>();
    auto* search = window.findChild<QLineEdit*>();

    auto* browser = new QTreeWidgetItem(processes, { "Browser", {}, {}, "123" });
    auto* page = new QTreeWidgetItem(processes, { "WebContent - Example", {}, {}, "456" });
    auto* frame = new QTreeWidgetItem(page, { "WebContent - Child frame", {}, {}, "789" });

    search->setText("CHILD");
    EXPECT(browser->isHidden());
    EXPECT(!page->isHidden());
    EXPECT(!frame->isHidden());
    EXPECT(page->isExpanded());

    search->setText("123");
    EXPECT(!browser->isHidden());
    EXPECT(page->isHidden());

    search->setText("  example  ");
    EXPECT(browser->isHidden());
    EXPECT(!page->isHidden());
    EXPECT(frame->isHidden());

    search->setText("no matching process");
    EXPECT(browser->isHidden());
    EXPECT(page->isHidden());
    EXPECT(frame->isHidden());

    search->clear();
    EXPECT(!browser->isHidden());
    EXPECT(!page->isHidden());
    EXPECT(!frame->isHidden());
}

TEST_CASE(sites_group_processes_by_privacy)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    Ladybird::ProcessManagerWindow window({
        .take_snapshots = []() -> Vector<WebView::ProcessSnapshot> {
            using enum WebView::IsPrivate;
            using enum WebView::ProcessType;
            auto site = URL::Parser::basic_parse("https://example.com/"sv);
            Vector<WebView::ProcessSnapshot> snapshots;
            auto add_process = [&](WebView::ProcessType type, WebView::IsPrivate is_private, Optional<URL::URL> const& site_url, Optional<u64> owner = {}) {
                WebView::ProcessSnapshot process;
                process.child_id = snapshots.size() + 1;
                process.type = type;
                process.is_private = is_private;
                process.site_url = site_url;
                process.owner_child_id = owner;
                process.memory_usage_bytes = process.child_id * 1024;
                snapshots.append(move(process));
            };
            add_process(WebContent, No, site);
            add_process(RequestServer, No, site);
            add_process(WebContent, Yes, site);
            add_process(RequestServer, Yes, site);
            add_process(ImageDecoder, Yes, {}, 3);
            add_process(RequestServer, Yes, {});
            return snapshots;
        },
        .end_process = {},
        .favicon_hash = {},
        .favicon_png = {},
    });
    window.show();
    auto* processes = window.findChild<QTreeWidget*>();
    auto find_row = [&](QString const& name) {
        auto rows = processes->findItems(name, Qt::MatchExactly);
        VERIFY(rows.size() == 1);
        return rows.first();
    };
    EXPECT_EQ(processes->topLevelItemCount(), 4);
    auto* regular_site = find_row("example.com");
    auto* private_site = find_row("example.com (Private)");
    auto child_names = [](QTreeWidgetItem const& row) {
        QStringList names;
        for (int i = 0; i < row.childCount(); ++i)
            names.append(row.child(i)->text(0));
        return names;
    };
    EXPECT_EQ(child_names(*regular_site), (QStringList { "RequestServer", "WebContent" }));
    EXPECT_EQ(child_names(*private_site), (QStringList { "ImageDecoder", "RequestServer", "WebContent" }));

    private_site->setExpanded(true);
    processes->setCurrentItem(private_site);
    EXPECT(QMetaObject::invokeMethod(window.findChild<QTimer*>(), "timeout", Qt::DirectConnection));
    regular_site = find_row("example.com");
    private_site = find_row("example.com (Private)");
    auto* ungrouped_request_server = find_row("RequestServer (Private)");
    EXPECT_EQ(processes->currentItem(), private_site);
    EXPECT(!regular_site->isExpanded());
    EXPECT(private_site->isExpanded());

    auto* search = window.findChild<QLineEdit*>();
    search->setText("private");
    EXPECT(regular_site->isHidden());
    EXPECT(!private_site->isHidden());
    EXPECT(!private_site->child(0)->isHidden());
    EXPECT(!ungrouped_request_server->isHidden());
}

TEST_CASE(browser_is_not_terminable_and_can_be_copied)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    WebView::ProcessManager manager;
    Ladybird::ProcessManagerWindow window(source_for(manager));
    window.show();
    auto* processes = window.findChild<QTreeWidget*>();
    auto* button = window.findChild<QPushButton*>();
    EXPECT(!button->isEnabled());
    EXPECT_EQ(processes->topLevelItemCount(), 1);
    auto* browser = processes->topLevelItem(0);
    EXPECT_EQ(browser->text(0), QString("Browser"));
    processes->setCurrentItem(browser);
    EXPECT(!button->isEnabled());
    bool inspected_menu = false;
    QTimer::singleShot(0, &window, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        EXPECT(menu);
        if (!menu)
            return;
        EXPECT_EQ(menu->actions().size(), 1);
        EXPECT_EQ(menu->actions().first()->text(), QString("Copy PID"));
        inspected_menu = true;
        menu->close();
    });
    QContextMenuEvent menu_event(QContextMenuEvent::Keyboard, QPoint(-1, -1), QPoint(-1, -1));
    QApplication::sendEvent(processes->viewport(), &menu_event);
    EXPECT(inspected_menu);
    for (auto* action : processes->actions()) {
        if (action->text() == "Copy PID") {
            EXPECT(action->isEnabled());
            action->trigger();
            EXPECT_EQ(QApplication::clipboard()->text(), browser->text(3));
        }
    }
}

#if !defined(AK_OS_WINDOWS)
TEST_CASE(end_process_terminates_a_child_and_handles_disappearing_selection)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    WebView::ProcessManager manager;
    auto pipe = MUST(Core::System::pipe2(O_CLOEXEC));
    auto child = MUST(Core::Process::spawn({
        .executable = "/bin/cat",
        .file_actions = { Core::FileAction::DupFd { pipe[0], STDIN_FILENO } },
    }));
    auto pid = child.pid();
    bool reaped = false;
    ScopeGuard cleanup = [&] {
        if (!reaped) {
            (void)Core::Process::terminate_process(pid, Core::Process::TerminationMode::Forceful);
            (void)Core::System::waitpid(pid);
        }
        (void)Core::System::close(pipe[0]);
        (void)Core::System::close(pipe[1]);
    };
    auto identity = manager.add_process(WebView::Process(WebView::ProcessType::WebContent, nullptr, move(child)));
    Ladybird::ProcessManagerWindow window(source_for(manager));
    window.show();
    auto* processes = window.findChild<QTreeWidget*>();
    auto* button = window.findChild<QPushButton*>();
    auto* timer = window.findChild<QTimer*>();
    auto find_row = [&](u64 child_id) -> QTreeWidgetItem* {
        for (int i = 0; i < processes->topLevelItemCount(); ++i) {
            if (processes->topLevelItem(i)->data(3, Qt::UserRole + 1).toULongLong() == child_id)
                return processes->topLevelItem(i);
        }
        return nullptr;
    };

    // A page process that shows no site is listed with the browser's own processes.
    EXPECT_EQ(processes->topLevelItemCount(), 2);
    auto* child_item = find_row(identity.child_id);
    EXPECT(child_item);
    EXPECT_EQ(child_item->data(3, Qt::UserRole).toLongLong(), pid);

    // A spare one is listed apart, under a heading of its own.
    manager.find_process(pid)->set_title("(spare)"_utf16);
    EXPECT(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
    EXPECT_EQ(processes->topLevelItemCount(), 3);
    EXPECT_EQ(processes->topLevelItem(1)->text(0), QString("Spare"));
    EXPECT(find_row(identity.child_id));
    manager.find_process(pid)->set_title({});
    EXPECT(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
    EXPECT_EQ(processes->topLevelItemCount(), 2);

    child_item = find_row(identity.child_id);
    processes->setCurrentItem(child_item);
    EXPECT(button->isEnabled());
    EXPECT_EQ(button->text(), QString("End Process"));
    bool inspected_menu = false;
    QTimer::singleShot(0, &window, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        EXPECT(menu);
        if (!menu)
            return;
        EXPECT_EQ(menu->actions().size(), 2);
        EXPECT_EQ(menu->actions().first()->text(), QString("End Process"));
        inspected_menu = true;
        menu->close();
    });
    QContextMenuEvent menu_event(QContextMenuEvent::Keyboard, QPoint(-1, -1), QPoint(-1, -1));
    QApplication::sendEvent(processes->viewport(), &menu_event);
    EXPECT(inspected_menu);
    button->click();
    auto status = MUST(Core::System::waitpid(pid));
    reaped = true;
    EXPECT(WIFSIGNALED(status.status));
    EXPECT_EQ(WTERMSIG(status.status), SIGKILL);
    EXPECT(!button->isEnabled());

    processes->setCurrentItem(find_row(identity.child_id));
    EXPECT(button->isEnabled());
    (void)manager.remove_process(identity.child_id);
    button->click();
    EXPECT(!button->isEnabled());
    EXPECT(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
    EXPECT(!find_row(identity.child_id));
    EXPECT(!button->isEnabled());
    EXPECT(processes->selectedItems().isEmpty());
}

TEST_CASE(helper_processes_are_listed_with_the_site_they_work_for)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    WebView::ProcessManager manager;
    auto pipe = MUST(Core::System::pipe2(O_CLOEXEC));
    Vector<pid_t> pids;
    ScopeGuard cleanup = [&] {
        for (auto pid : pids) {
            (void)Core::Process::terminate_process(pid, Core::Process::TerminationMode::Forceful);
            (void)Core::System::waitpid(pid);
        }
        (void)Core::System::close(pipe[0]);
        (void)Core::System::close(pipe[1]);
    };
    auto add_process = [&](WebView::ProcessType type, Optional<u64> owner_child_id, Optional<StringView> site) {
        auto child = MUST(Core::Process::spawn({
            .executable = "/bin/cat",
            .file_actions = { Core::FileAction::DupFd { pipe[0], STDIN_FILENO } },
        }));
        pids.append(child.pid());
        auto identity = manager.add_process(WebView::Process(type, nullptr, move(child)));
        auto process = manager.find_child(identity.child_id);
        if (owner_child_id.has_value())
            process->set_owner_child_id(*owner_child_id);
        if (site.has_value())
            process->set_site_url(URL::Parser::basic_parse(*site));
        return identity.child_id;
    };

    // A page's helpers are listed with it, also those that work for another of its helpers.
    auto page = add_process(WebView::ProcessType::WebContent, {}, "https://example.com/"sv);
    add_process(WebView::ProcessType::ImageDecoder, page, {});
    auto media_server = add_process(WebView::ProcessType::MediaServer, page, {});
    add_process(WebView::ProcessType::AudioServer, media_server, {});
    // A process runs on without pages for a shared worker, and is then listed with the site of the worker's origin.
    auto worker_host = add_process(WebView::ProcessType::WebContent, {}, "https://example.org"sv);
    add_process(WebView::ProcessType::ImageDecoder, worker_host, {});

    // With top-level site isolation, a cross-site frame's shared worker can have a process to itself.
    auto frame_worker_host = add_process(WebView::ProcessType::WebContent, {}, "https://example.net"sv);
    add_process(WebView::ProcessType::ImageDecoder, frame_worker_host, {});

    Ladybird::ProcessManagerWindow window(source_for(manager));
    window.show();
    auto* processes = window.findChild<QTreeWidget*>();
    auto child_count_of_site = [&](QString const& name) -> Optional<int> {
        for (int i = 0; i < processes->topLevelItemCount(); ++i) {
            if (processes->topLevelItem(i)->text(0) == name)
                return processes->topLevelItem(i)->childCount();
        }
        return {};
    };

    // The browser, the sites heading, and the three sites.
    EXPECT_EQ(processes->topLevelItemCount(), 5);
    EXPECT_EQ(child_count_of_site("example.com"), 4);
    EXPECT_EQ(child_count_of_site("example.org"), 2);
    EXPECT_EQ(child_count_of_site("example.net"), 2);
}
#endif

#if defined(AK_OS_MACOS)
TEST_CASE(pressing_the_title_bar_moves_the_window)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    WebView::ProcessManager manager;
    Ladybird::ProcessManagerWindow window(source_for(manager));
    size_t drag_count = 0;
    window.on_title_bar_drag = [&] {
        ++drag_count;
        return true;
    };
    window.show();
    auto* title_bar = window.findChild<QWidget*>("LadybirdTaskManagerTitleBar");
    auto* title = window.findChild<QWidget*>("LadybirdTaskManagerTitle");
    auto* search = window.findChild<QLineEdit*>();
    auto press = [](QWidget& widget, Qt::MouseButton button) {
        QPointF position(2, 2);
        QMouseEvent event(QEvent::MouseButtonPress, position, widget.mapToGlobal(position), button, button, Qt::NoModifier);
        QApplication::sendEvent(&widget, &event);
    };

    press(*title_bar, Qt::LeftButton);
    EXPECT_EQ(drag_count, 1u);
    press(*title, Qt::LeftButton);
    EXPECT_EQ(drag_count, 2u);
    press(*title_bar, Qt::RightButton);
    press(*search, Qt::LeftButton);
    EXPECT_EQ(drag_count, 2u);
}
#endif

TEST_CASE(site_labels_handle_urls_without_hosts)
{
    EXPECT_EQ(Ladybird::task_manager_site_label(URL::Parser::basic_parse("https://google.com/search?q=test"sv).value()), QString("google.com"));
    EXPECT_EQ(Ladybird::task_manager_site_label(URL::Parser::basic_parse("https://www.reddit.com/r/ladybird"sv).value()), QString("reddit.com"));
    EXPECT_EQ(Ladybird::task_manager_site_label(URL::Parser::basic_parse("https://reddit.com"sv).value()), QString("reddit.com"));
    EXPECT_EQ(Ladybird::task_manager_site_label(URL::Parser::basic_parse("http://localhost:8000/"sv).value()), QString("localhost"));
    EXPECT_EQ(Ladybird::task_manager_site_label(URL::Parser::basic_parse("about:blank"sv).value()), QString {});
    EXPECT_EQ(Ladybird::task_manager_site_label(URL::Parser::basic_parse("file:///tmp/report.html"sv).value()), QString("report.html"));
    EXPECT_EQ(Ladybird::task_manager_site_label(URL::Parser::basic_parse("data:text/plain,hello"sv).value()), QString("data:"));
}

// Nerd Mode (NerdMode.md §5.14).

namespace {

struct FakeProcesses {
    Vector<WebView::ProcessSnapshot> processes;

    WebView::ProcessSnapshot& add(u64 child_id, pid_t pid, WebView::ProcessType type, WebView::IsPrivate is_private = WebView::IsPrivate::No, Optional<u64> view_id = {})
    {
        WebView::ProcessSnapshot process;
        process.child_id = child_id;
        process.pid = pid;
        process.type = type;
        process.is_private = is_private;
        process.memory_usage_bytes = 10'000'000;
        if (type == WebView::ProcessType::WebContent) {
            process.site_url = URL::Parser::basic_parse("https://example.com/"sv);
            if (view_id.has_value()) {
                WebView::ProcessTabSnapshot tab;
                tab.title = "Example"_utf16;
                tab.page = { .view_id = *view_id, .url = *process.site_url, .kind = WebView::ProcessPageKind::TopLevel };
                process.tabs.append(move(tab));
                process.page = WebView::ProcessPageSnapshot { .view_id = *view_id, .url = *process.site_url, .kind = WebView::ProcessPageKind::TopLevel };
            }
        }
        processes.append(move(process));
        return processes.last();
    }
};

}

static Ladybird::ProcessManagerWindow::Source fake_source(FakeProcesses& fake)
{
    return {
        .take_snapshots = [&fake] { return fake.processes; },
        .end_process = [](u64) { return true; },
        .favicon_hash = {},
        .favicon_png = {},
    };
}

static Ladybird::ProcessManagerWindow::NerdSource fake_nerd_source(Vector<bool>* interest_changes = nullptr)
{
    return {
        .view_details = [](u64 view_id) -> Optional<Ladybird::ProcessManagerWindow::ViewDetails> {
            WebView::TabPerformanceStats stats;
            stats.download_bytes_per_second = 1'000;
            stats.upload_bytes_per_second = 10;
            stats.process_count = 1;
            if (view_id == 7)
                return Ladybird::ProcessManagerWindow::ViewDetails { .scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, {}), .performance = stats };
            if (view_id == 8)
                return Ladybird::ProcessManagerWindow::ViewDetails { .scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, "work"sv), .performance = {} };
            return {};
        },
        .web_content_memory_limit_bytes = 4'000'000'000,
        .set_wants_tab_statistics = [interest_changes](bool wants) {
            if (interest_changes)
                interest_changes->append(wants); },
        .identity_name = [](StringView identity_id) -> Optional<String> {
            if (identity_id == "work"sv)
                return "Work Projects"_string;
            return {};
        },
    };
}

static QTreeWidgetItem* row_with_child_id(QTreeWidget& tree, u64 child_id)
{
    QTreeWidgetItem* found = nullptr;
    auto visit = [&](auto& self, QTreeWidgetItem* item) -> void {
        if (item->data(3, Qt::UserRole + 1).isValid() && item->data(3, Qt::UserRole + 1).toULongLong() == child_id)
            found = item;
        for (int i = 0; i < item->childCount(); ++i)
            self(self, item->child(i));
    };
    for (int i = 0; i < tree.topLevelItemCount(); ++i)
        visit(visit, tree.topLevelItem(i));
    return found;
}

TEST_CASE(nerd_mode_adds_and_removes_its_columns)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    FakeProcesses fake;
    fake.add(0, 100, WebView::ProcessType::Browser);
    fake.add(1, 200, WebView::ProcessType::WebContent, WebView::IsPrivate::No, 7).memory_usage_bytes = 80'000'000;
    fake.add(2, 300, WebView::ProcessType::WebContent, WebView::IsPrivate::No, 8);
    fake.add(3, 400, WebView::ProcessType::WebContent, WebView::IsPrivate::Yes);
    Vector<bool> interest_changes;
    Ladybird::ProcessManagerWindow window(fake_source(fake));
    window.set_nerd_source(fake_nerd_source(&interest_changes));
    auto* processes = window.findChild<QTreeWidget*>();
    EXPECT_EQ(processes->columnCount(), 5);

    window.set_nerd_mode(true);
    // The tab statistics are asked for only while the window shows them.
    EXPECT(interest_changes.is_empty());
    window.show();
    EXPECT_EQ(interest_changes, (Vector<bool> { true }));
    EXPECT_EQ(processes->columnCount(), 9);
    EXPECT_EQ(processes->headerItem()->text(5), QString("Child ID"));
    EXPECT_EQ(processes->headerItem()->text(6), QString("Peak / % Limit"));
    EXPECT_EQ(processes->headerItem()->text(7), QString("Net"));
    EXPECT_EQ(processes->headerItem()->text(8), QString("Identity / Session"));

    auto* page = row_with_child_id(*processes, 1);
    VERIFY(page);
    EXPECT_EQ(page->text(5), QString("1"));
    EXPECT(page->text(6).endsWith(QString("(2.0%)")));
    EXPECT_EQ(page->text(7), QStringLiteral("↓ 1 KB/s  ↑ 10 B/s"));
    EXPECT_EQ(page->text(8), QString("Default"));
    EXPECT_EQ(page->child(0)->text(8), QString("Default"));

    // The peak outlasts a lower reading of the same process.
    auto peak_text = page->text(6);
    fake.processes[1].memory_usage_bytes = 40'000'000;
    EXPECT(QMetaObject::invokeMethod(window.findChild<QTimer*>(), "timeout", Qt::DirectConnection));
    page = row_with_child_id(*processes, 1);
    EXPECT_EQ(page->text(6), peak_text);

    // A named identity's tab names its identity by the name the user gave it; without its traffic, its process's Net
    // stays empty, and so does that of the site it shares with the default identity's tab.
    auto* work_page = row_with_child_id(*processes, 2);
    VERIFY(work_page);
    EXPECT_EQ(work_page->text(8), QString("Work Projects"));
    EXPECT(work_page->text(7).isEmpty());
    VERIFY(work_page->parent());
    EXPECT(work_page->parent()->text(7).isEmpty());
    // A private process is private whatever its views say.
    EXPECT_EQ(row_with_child_id(*processes, 3)->text(8), QString("Private"));
    // The browser's own process serves every session, so it names none.
    EXPECT(row_with_child_id(*processes, 0)->text(8).isEmpty());

    window.set_nerd_mode(false);
    EXPECT_EQ(processes->columnCount(), 5);
    EXPECT_EQ(interest_changes, (Vector<bool> { true, false }));
    window.hide();
    EXPECT_EQ(interest_changes, (Vector<bool> { true, false }));
}

TEST_CASE(nerd_site_rows_sum_the_traffic_of_their_tabs)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    FakeProcesses fake;
    fake.add(0, 100, WebView::ProcessType::Browser);
    fake.add(1, 200, WebView::ProcessType::WebContent, WebView::IsPrivate::No, 7);
    fake.add(2, 300, WebView::ProcessType::WebContent, WebView::IsPrivate::No, 7);
    // Two tabs of one site, each in a process of its own.
    fake.processes[1].tabs.first().page.view_id = 9;
    auto nerd_source = fake_nerd_source();
    nerd_source.view_details = [](u64 view_id) -> Optional<Ladybird::ProcessManagerWindow::ViewDetails> {
        if (view_id != 7 && view_id != 9)
            return {};
        WebView::TabPerformanceStats stats;
        stats.download_bytes_per_second = view_id == 7 ? 1'000 : 2'000;
        stats.upload_bytes_per_second = 10;
        stats.process_count = 1;
        return Ladybird::ProcessManagerWindow::ViewDetails { .scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, {}), .performance = stats };
    };
    Ladybird::ProcessManagerWindow window(fake_source(fake));
    window.set_nerd_source(move(nerd_source));
    window.set_nerd_mode(true);
    window.show();
    auto* processes = window.findChild<QTreeWidget*>();

    auto* page = row_with_child_id(*processes, 1);
    VERIFY(page);
    auto* site = page->parent();
    VERIFY(site);
    EXPECT_EQ(site->childCount(), 2);
    EXPECT_EQ(site->text(7), QStringLiteral("↓ 3 KB/s  ↑ 20 B/s"));
    EXPECT_EQ(site->text(8), QString("Default"));

    // A site with a frame in another site's tab has traffic counted with that tab, so it shows none of its own.
    WebView::ProcessFrameSnapshot frame;
    frame.url = URL::Parser::basic_parse("https://example.com/frame"sv).value();
    fake.processes[2].frames.append(move(frame));
    EXPECT(QMetaObject::invokeMethod(window.findChild<QTimer*>(), "timeout", Qt::DirectConnection));
    page = row_with_child_id(*processes, 1);
    VERIFY(page && page->parent());
    EXPECT(page->parent()->text(7).isEmpty());
}

TEST_CASE(minimized_window_stops_sampling)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    FakeProcesses fake;
    fake.add(0, 100, WebView::ProcessType::Browser);
    fake.add(1, 200, WebView::ProcessType::WebContent, WebView::IsPrivate::No, 7);
    Vector<bool> interest_changes;
    Ladybird::ProcessManagerWindow window(fake_source(fake));
    window.set_nerd_source(fake_nerd_source(&interest_changes));
    window.set_nerd_mode(true);
    window.show();
    auto* timer = window.findChild<QTimer*>();
    EXPECT(timer->isActive());
    EXPECT_EQ(interest_changes, (Vector<bool> { true }));

    // A minimized window stays visible to Qt, but shows nothing, so it neither samples nor asks for the tab statistics.
    window.setWindowState(window.windowState() | Qt::WindowMinimized);
    EXPECT(window.isVisible());
    EXPECT(!timer->isActive());
    EXPECT_EQ(interest_changes, (Vector<bool> { true, false }));

    window.setWindowState(window.windowState() & ~Qt::WindowMinimized);
    EXPECT(timer->isActive());
    EXPECT_EQ(interest_changes, (Vector<bool> { true, false, true }));

    window.hide();
    EXPECT(!timer->isActive());
    EXPECT_EQ(interest_changes, (Vector<bool> { true, false, true, false }));
}

TEST_CASE(select_process_goes_by_child_id_and_scope)
{
    Core::EventLoop event_loop;
    Core::ResourceImplementation::install(make<Core::ResourceImplementationFile>(MUST(String::from_utf8(TEST_RESOURCE_ROOT ""sv))));
    FakeProcesses fake;
    fake.add(0, 100, WebView::ProcessType::Browser);
    fake.add(1, 200, WebView::ProcessType::WebContent, WebView::IsPrivate::No, 7);
    fake.add(2, 300, WebView::ProcessType::WebContent, WebView::IsPrivate::Yes);
    fake.add(4, 500, WebView::ProcessType::WebContent, WebView::IsPrivate::No, 8);
    Ladybird::ProcessManagerWindow window(fake_source(fake));
    window.set_nerd_source(fake_nerd_source());
    window.set_nerd_mode(true);
    window.show();
    auto* processes = window.findChild<QTreeWidget*>();
    auto default_scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, {});
    auto private_scope = Ladybird::NerdScope::from(WebView::IsPrivate::Yes, {});
    using Ladybird::TaskManagerSelection;

    // The process is in a collapsed site, which opens to show it.
    EXPECT_EQ(window.select_process(1, default_scope), TaskManagerSelection::Selected);
    auto* selected = processes->currentItem();
    VERIFY(selected);
    EXPECT_EQ(selected->data(3, Qt::UserRole + 1).toULongLong(), 1u);
    EXPECT(selected->isSelected());
    EXPECT(selected->parent() && selected->parent()->isExpanded());

    // A private window's surface may not link into the Task Manager, and a default one may not show another session's.
    processes->clearSelection();
    EXPECT_EQ(window.select_process(1, private_scope), TaskManagerSelection::OutOfScope);
    EXPECT_EQ(window.select_process(2, default_scope), TaskManagerSelection::OutOfScope);
    EXPECT_EQ(window.select_process(4, default_scope), TaskManagerSelection::OutOfScope);

    // The process exits, and a new one takes its PID: the link finds nothing rather than the newcomer.
    fake.processes.remove(1);
    fake.add(3, 200, WebView::ProcessType::WebContent, WebView::IsPrivate::No, 7);
    EXPECT_EQ(window.select_process(1, default_scope), TaskManagerSelection::Unavailable);
    auto* current = processes->currentItem();
    EXPECT(!current || !current->isSelected() || current->data(3, Qt::UserRole + 1).toULongLong() != 3u);

    // A search that hides the process gives way to it.
    auto* search = window.findChild<QLineEdit*>();
    search->setText("no such process");
    EXPECT_EQ(window.select_process(3, default_scope), TaskManagerSelection::Selected);
    EXPECT(search->text().isEmpty());
    EXPECT_EQ(processes->currentItem()->data(3, Qt::UserRole + 1).toULongLong(), 3u);
    EXPECT(!processes->currentItem()->isHidden());
}

TEST_CASE(nerd_summary_counts_each_process_once)
{
    Vector<WebView::ProcessSnapshot> processes;
    auto add = [&](pid_t pid, WebView::ProcessType type, u64 memory, float cpu) {
        WebView::ProcessSnapshot process;
        process.child_id = processes.size();
        process.pid = pid;
        process.type = type;
        process.memory_usage_bytes = memory;
        process.cpu_percent = cpu;
        processes.append(move(process));
    };
    add(1, WebView::ProcessType::Browser, 100 * MiB, 1.0f);
    add(2, WebView::ProcessType::WebContent, 200 * MiB, 2.0f);
    // The same process listed twice counts once.
    add(2, WebView::ProcessType::WebContent, 200 * MiB, 2.0f);
    add(3, WebView::ProcessType::RequestServer, 100 * MiB, 0.5f);

    auto locale = QLocale::c();
    auto text = Ladybird::task_manager_nerd_summary_text(processes, locale);
    EXPECT_EQ(text, QStringLiteral("Total: %1 RAM · 3.5% CPU · 3 processes (1 Browser, 1 WebContent, 1 RequestServer)").arg(locale.formattedDataSize(400 * MiB, 2, QLocale::DataSizeTraditionalFormat)));
}
