/*
 * Copyright (c) 2022-2023, Andreas Kling <andreas@ladybird.org>
 * Copyright (c) 2022, Matthew Costa <ucosty@gmail.com>
 * Copyright (c) 2022, Filiph Sandström <filiph.sandstrom@filfatstudios.com>
 * Copyright (c) 2023, Linus Groh <linusg@serenityos.org>
 * Copyright (c) 2024-2026, Sam Atkins <sam@ladybird.org>
 * Copyright (c) 2025, Simon Farre <simon.farre.cx@gmail.com>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Platform.h>
#include <AK/StdLibExtras.h>
#include <AK/TypeCasts.h>
#include <LibCore/BrowserVersion.h>
#include <LibCore/EventLoop.h>
#include <LibPrivacy/Identity/Types.h>
#include <LibWebView/Application.h>
#include <LibWebView/HistoryStore.h>
#include <LibWebView/URL.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/NerdOverlayPill.h>
#include <UI/Qt/NerdWindowPresentation.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/ChromeLayout.h>
#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/DevToolsBanner.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/InspectorHost.h>
#include <UI/Qt/LadybirdButton.h>
#include <UI/Qt/Menu.h>
#include <UI/Qt/Motion.h>
#include <UI/Qt/PaneBar.h>
#include <UI/Qt/Popover.h>
#include <UI/Qt/RemoteDownloads.h>
#include <UI/Qt/SessionStore.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/SystemAppearance.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/TabBar.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WebContentView.h>
#include <UI/Qt/WindowControlButton.h>

#include <QAbstractButton>
#include <QActionGroup>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlatformSurfaceEvent>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QSurfaceFormat>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidget>
#include <QWindow>

namespace Ladybird {

static constexpr int LADYBIRD_MENU_WIDTH = 280;
static constexpr int WINDOW_RESIZE_BORDER_WIDTH = 6;
static constexpr int WINDOW_RESIZE_CORNER_WIDTH = WINDOW_RESIZE_BORDER_WIDTH * 2;
static constexpr int WINDOW_CORNER_RADIUS = 6;
static constexpr int MENU_BAR_LEADING_ROOM = 8;
#if defined(AK_OS_MACOS)
// NB: AppKit puts the traffic lights 10 px in, so they move this far to sit NATIVE_MACOS_WINDOW_CONTROLS_INSET in.
static constexpr int NATIVE_WINDOW_CONTROL_X_OFFSET = NATIVE_MACOS_WINDOW_CONTROLS_INSET - 10;
static constexpr int NATIVE_WINDOW_CONTROL_Y_OFFSET = NATIVE_MACOS_WINDOW_CONTROLS_INSET - 10;
#endif

// The widget in a tab that takes the focus when the tab is shown: an address being edited, or else whatever had the focus
// in the tab, or else the page.
static QWidget& focus_widget_for_tab(Tab& tab)
{
    if (auto* location_edit = tab.location_edit_with_parked_editing())
        return *location_edit;
    if (auto* tab_focus_widget = tab.focusWidget(); tab_focus_widget && tab.isAncestorOf(tab_focus_widget))
        return *tab_focus_widget;
    return tab.view();
}

// Whether the focus is in the address field of one of the window's tabs, whose focus ring then shows.
static bool focus_is_in_location_edit_of(QWidget const& window)
{
    auto* focus_widget = QApplication::focusWidget();
    return focus_widget && focus_widget->window() == &window && is<LocationEdit>(*focus_widget);
}

static bool is_empty_window_drag_region(QWidget const& widget, QPoint position)
{
    return widget.property(WINDOW_DRAG_REGION_PROPERTY).toBool() && widget.childAt(position) == nullptr;
}

static int visible_browser_window_count()
{
    int count = 0;
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (as_if<BrowserWindow>(widget) && widget->isVisible())
            ++count;
    }
    return count;
}

FullscreenMode::FullscreenMode(BrowserWindow* window, ExitFullscreenButton* exit_button)
    : QObject(window)
    , m_window(window)
    , m_exit_button(exit_button)
{
    connect(m_exit_button, &QPushButton::clicked, this, [this]() {
        exit(ExitInitiatedBy::UI);
    });
}

void FullscreenMode::exit(ExitInitiatedBy initiated_by, Tab const* requesting_tab)
{
    if (!is_api_fullscreen() || (requesting_tab && requesting_tab != m_fullscreen_tab))
        return;

    qApp->removeEventFilter(this);
    // NB: The tab is let go of first, so the window leaving full screen below doesn't end it a second time.
    auto* tab = exchange(m_fullscreen_tab, nullptr);
    m_window->tab_widget().set_page_fullscreen_tab(nullptr);
    // NB: The tab that went full screen is told it left, even when another tab is current by now.
    if (m_window->tab_index(tab) != -1) {
        if (initiated_by == ExitInitiatedBy::UI)
            tab->view().exit_fullscreen();
        tab->view().set_is_fullscreen(Web::ViewportIsFullscreen::No);
    }
    emit on_exit_fullscreen();
}

void FullscreenMode::enter(Tab* tab)
{
    // NB: One tab holds fullscreen at a time, and the window's state is restored for it before the next one takes it.
    if (m_fullscreen_tab && m_fullscreen_tab != tab)
        exit(ExitInitiatedBy::UI);

    // NB: Another request from the tab that holds fullscreen, such as from another of its frames, keeps the window
    //     state saved for the first one.
    if (m_fullscreen_tab == tab) {
        if (m_window->isFullScreen())
            entered_fullscreen();
        return;
    }

    qApp->installEventFilter(this);
    m_fullscreen_tab = tab;
    // NB: A side of a pair fills the whole window, and its partner hides behind it until the page leaves full screen.
    m_window->tab_widget().set_page_fullscreen_tab(tab);
    auto window_was_fullscreen = m_window->isFullScreen();
    m_window->enter_fullscreen();
    // NB: A window the user already made full screen has no state change to report, so the page gets it at once.
    if (window_was_fullscreen)
        entered_fullscreen();
}

void FullscreenMode::entered_fullscreen()
{
    // NB: The toast is only for a page that went full screen: Esc and a click on it leave the page's full screen, and
    //     neither leaves a window the user made full screen.
    if (!m_fullscreen_tab || m_window->tab_index(m_fullscreen_tab) == -1)
        return;
    m_fullscreen_tab->view().set_is_fullscreen(Web::ViewportIsFullscreen::Yes);
    m_exit_button->set_host(m_fullscreen_tab->url().host().has_value() ? qstring_from_ak_string(m_fullscreen_tab->url().serialized_host()) : QString {});
    // Let button float in place for 3 times the time it takes to animate it in place.
    m_debounce.start(*this, button_animation_time() * 3);
    m_exit_button->animate_show();
}

bool FullscreenMode::is_api_fullscreen() const
{
    return m_fullscreen_tab;
}

void FullscreenMode::maybe_animate_show_exit_button(QPointF pos)
{
    u64 const mouse_y = static_cast<u64>(pos.y());
    u64 const threshold = static_cast<u64>(m_window->height() * 0.01);

    if (m_debounce.is_active()) {
        return;
    }

    // Display the button if the mouse is 1% from the top
    if (mouse_y <= threshold) {
        if (!m_exit_button->isVisible()) {
            m_debounce.start(*this, button_animation_time() * 3);
            m_exit_button->animate_show();
        }
    } else if (mouse_y > (threshold * 10) && m_exit_button->isVisible()) {
        // if the button has floated in, we want to hide it when leaving the top 10%
        m_exit_button->hide();
    }
}

bool FullscreenMode::eventFilter(QObject* obj, QEvent* event)
{
    ASSERT(is_api_fullscreen());
    if (event->type() == QEvent::MouseMove) {
        QMouseEvent* mouse_event = static_cast<QMouseEvent*>(event);
        maybe_animate_show_exit_button(m_window->mapFromGlobal(mouse_event->globalPosition().toPoint()));
    }

    return QObject::eventFilter(obj, event);
}

// A toast at the top of the screen says which site went full screen, and how to leave. Clicking it leaves too.
static constexpr int FULLSCREEN_TOAST_HEIGHT = 38;
static constexpr int FULLSCREEN_TOAST_TOP = 28;
static constexpr int FULLSCREEN_TOAST_PADDING = 18;
static constexpr int FULLSCREEN_TOAST_GAP = 10;
static constexpr int FULLSCREEN_TOAST_VISIBLE_MS = 3000;
static constexpr auto FULLSCREEN_TOAST_EXIT_TEXT = "Press Esc to exit"sv;

static QFont fullscreen_toast_font(QFont font, QFont::Weight weight = QFont::Normal)
{
    font.setPixelSize(13);
    font.setWeight(weight);
    return font;
}

ExitFullscreenButton::ExitFullscreenButton(QWidget* parent)
    : QPushButton(parent)
{
#if defined(AK_OS_MACOS)
    // The web content view is a native QRhiWidget on macOS, so this overlay must also be native to remain above it.
    setAttribute(Qt::WA_NativeWindow);
#endif
    setAttribute(Qt::WA_TranslucentBackground);
    setAccessibleName("Exit full screen");
    setCursor(Qt::PointingHandCursor);
    hide();
    cast_floating_shadow(*this, FULLSCREEN_TOAST_HEIGHT / 2.0, FloatingShadowTone::Dark);
    m_widget_animation = new QPropertyAnimation(this, "pos", this);
    m_hide_timer = new QTimer(this);
    m_hide_timer->setSingleShot(true);
    m_hide_timer->setInterval(FULLSCREEN_TOAST_VISIBLE_MS);
    // NB: A toast under the pointer stays until the pointer leaves it, rather than for good.
    QObject::connect(m_hide_timer, &QTimer::timeout, this, [this] {
        if (underMouse())
            m_hide_timer->start();
        else
            hide();
    });
}

void ExitFullscreenButton::set_host(QString host)
{
    m_host = AK::move(host);
    resize(sizeHint());
    update();
}

QSize ExitFullscreenButton::sizeHint() const
{
    auto host_width = m_host.isEmpty() ? 0 : QFontMetrics(fullscreen_toast_font(font(), QFont::DemiBold)).horizontalAdvance(m_host);
    auto message = m_host.isEmpty() ? QStringLiteral("Full screen") : QStringLiteral(" is now full screen");
    auto text_width = host_width + QFontMetrics(fullscreen_toast_font(font())).horizontalAdvance(message);
    auto exit_width = QFontMetrics(fullscreen_toast_font(font())).horizontalAdvance(qstring_from_ak_string(FULLSCREEN_TOAST_EXIT_TEXT));
    return { (2 * FULLSCREEN_TOAST_PADDING) + text_width + (2 * FULLSCREEN_TOAST_GAP) + 1 + exit_width, FULLSCREEN_TOAST_HEIGHT };
}

void ExitFullscreenButton::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    QRectF pill = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(QColor(255, 255, 255, 26), 1));
    painter.setBrush(QColor(28, 28, 30));
    painter.drawRoundedRect(pill, pill.height() / 2, pill.height() / 2);

    auto x = FULLSCREEN_TOAST_PADDING;
    auto draw_text = [&](QString const& text, QFont const& font, QColor const& color) {
        painter.setFont(font);
        painter.setPen(color);
        auto width = QFontMetrics(font).horizontalAdvance(text);
        painter.drawText(QRect(x, 0, width, height()), Qt::AlignVCenter | Qt::AlignLeft, text);
        x += width;
    };
    if (!m_host.isEmpty()) {
        draw_text(m_host, fullscreen_toast_font(font(), QFont::DemiBold), Qt::white);
        draw_text(QStringLiteral(" is now full screen"), fullscreen_toast_font(font()), Qt::white);
    } else {
        draw_text(QStringLiteral("Full screen"), fullscreen_toast_font(font()), Qt::white);
    }

    x += FULLSCREEN_TOAST_GAP;
    painter.fillRect(QRect(x, (height() - 14) / 2, 1, 14), QColor(255, 255, 255, 64));
    x += 1 + FULLSCREEN_TOAST_GAP;
    draw_text(qstring_from_ak_string(FULLSCREEN_TOAST_EXIT_TEXT), fullscreen_toast_font(font()), QColor(0xd0, 0xd0, 0xd6));
}

void ExitFullscreenButton::animate_show()
{
    if (isVisible())
        return;

    resize(sizeHint());
    show();
    raise();
#if defined(AK_OS_MACOS)
    // NB: A native child can't show the page through its corners, so its view is rounded instead.
    round_appkit_view_corners(*this, FULLSCREEN_TOAST_HEIGHT / 2.0, QColor(255, 255, 255, 26));
#endif
    m_hide_timer->start();

    auto const container_size = parentWidget() ? parentWidget()->size() : (screen() ? screen()->geometry().size() : QSize {});
    int const destination_x = (container_size.width() - width()) / 2;

    // The toast slides down into place, unless the system asks for less motion.
    m_widget_animation->stop();
    m_widget_animation->setDuration(SystemAppearance::prefers_reduced_motion() ? 0 : Motion::BASE);
    m_widget_animation->setStartValue(QPoint(destination_x, -height()));
    m_widget_animation->setEndValue(QPoint(destination_x, FULLSCREEN_TOAST_TOP));
    m_widget_animation->setEasingCurve(Motion::enter_easing());
    m_widget_animation->start();
}

// Private windows have a dark icon of their own, so they are easy to tell apart in the taskbar.
static QIcon const& app_icon(WebView::IsPrivate is_private)
{
    static QIcon icon;
    static QIcon private_icon;
    auto& cached_icon = is_private == WebView::IsPrivate::Yes ? private_icon : icon;
    if (cached_icon.isNull()) {
        QPixmap pixmap;
        pixmap.load(is_private == WebView::IsPrivate::Yes ? ":/Icons/ladyflock-private.png" : ":/Icons/ladyflock.png");
        cached_icon = QIcon(pixmap);
    }
    return cached_icon;
}

BrowserWindow::BrowserWindow(Vector<URL::URL> const& initial_urls, IsPopupWindow is_popup_window, WebView::IsPrivate is_private, Optional<u64> hub_view_id, Optional<SessionWindowId> restored_session_window_id)
    : WebView::SettingsObserver(Application::settings())
    , m_is_private(is_private)
    , m_tabs_container(new TabWidget(is_private, this))
    , m_is_popup_window(is_popup_window)
{
    // Runtime window IDs are independent of restored sessions and private windows.
    static u64 next_extension_window_id = 1;
    if (is_private == WebView::IsPrivate::No)
        m_extension_window_id = next_extension_window_id++;
    // NB: The toolbar is made before the rest of the window, so it learns of the session's downloads once it is all here.
    toolbar().update_downloads_button();

    // A restored window keeps the session row the store re-adopted for it.
    if (restored_session_window_id.has_value())
        m_session_window_id = restored_session_window_id;
    else
        register_window_with_session_store();

#if defined(AK_OS_MACOS)
    setWindowFlag(Qt::ExpandedClientAreaHint);
    setWindowFlag(Qt::NoTitleBarBackgroundHint);
    setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
#else
    setWindowFlag(Qt::FramelessWindowHint, uses_client_side_decorations());

    // Wayland uses the window mask for input only, so the corners also need a transparent background.
    if (QGuiApplication::platformName().startsWith("wayland"))
        setAttribute(Qt::WA_TranslucentBackground);
#endif
    setAttribute(Qt::WA_OpaquePaintEvent, !testAttribute(Qt::WA_TranslucentBackground));
#if defined(AK_OS_MACOS)
    // NB: Qt would otherwise keep up to three window-sized surfaces for this window, and copy each whole surface from
    //     the previous one, while the page's own layer covers nearly all of them. With one surface, Qt repaints what
    //     the window server is reading, so the chrome above the page is shown from snapshots of the surface.
    setAttribute(Qt::WA_NativeWindow);
    auto surface_format = windowHandle()->format();
    surface_format.setSwapBehavior(QSurfaceFormat::SingleBuffer);
    windowHandle()->setFormat(surface_format);
    m_window_chrome_snapshots.emplace(*this, [this] {
        auto* tab = current_tab();
        return tab && tab->view().isVisible() ? tab->view().mapTo(this, QPoint {}).y() : 0;
    });
#endif
    setWindowIcon(app_icon(is_private));
    qApp->installEventFilter(this);
    update_window_border();

    update_tabs_display();

    m_screen_observer = new WindowScreenObserver(*this);
    m_screen_observer->on_device_pixel_ratio_change = [this] {
        for_each_tab([this](auto& tab) {
            tab.view().set_device_pixel_ratio(m_screen_observer->device_pixel_ratio());
        });
    };
    m_screen_observer->on_display_metadata_change = [this] {
        for_each_tab([this](auto& tab) {
            tab.view().set_display_metadata(m_screen_observer->display_id(), m_screen_observer->refresh_rate(), m_screen_observer->screen_shows_high_dynamic_range());
        });
    };

    initialize_application_actions();
    initialize_application_menu();
    initialize_ladybird_menu();
    initialize_window_context_menu();
    update_chrome_style();

    m_exit_button = new ExitFullscreenButton { this };
    m_fullscreen_mode = new FullscreenMode { this, m_exit_button };
    connect(m_fullscreen_mode, &FullscreenMode::on_exit_fullscreen, this, &BrowserWindow::exit_fullscreen);
    connect(m_fullscreen_mode, &FullscreenMode::on_exit_fullscreen, m_exit_button, &ExitFullscreenButton::hide);

    QObject::connect(m_tabs_container, &TabWidget::current_tab_changed, this, [this](int index) {
        auto* tab = m_tabs_container->tab(index);
        if (tab)
            update_window_title(tab->title());

        auto focus_was_in_location_edit = focus_is_in_location_edit_of(*this);
        set_current_tab(tab);
        // NB: A side focused by a press in it takes the focus where the press lands, as the press goes on to it.
        if (tab && !m_is_switching_split_view_side) {
            auto& focus_widget = focus_widget_for_tab(*tab);
#if defined(AK_OS_MACOS)
            make_appkit_window_first_responder(focus_widget);
#endif
            focus_widget.setFocus();
            // NB: As the focus moves from one tab's address field to another's, their focus ring stays as it is.
            if (auto* location_edit = as_if<LocationEdit>(focus_widget); location_edit && focus_was_in_location_edit)
                location_edit->show_focus_ring_at_once();
        }
        fullscreen_mode().exit(FullscreenMode::ExitInitiatedBy::UI);
    });
    QObject::connect(m_tabs_container, &TabWidget::tab_close_requested, this, &BrowserWindow::request_to_close_tab);
    // The pages that come on display load, and become visible, as do the pages a pair brings along.
    QObject::connect(m_tabs_container, &TabWidget::displayed_tabs_changed, this, [this] {
        for (auto* tab : m_tabs_container->page_area().displayed_tabs())
            tab->ensure_loaded();
        update_page_visibility();
    });
    QObject::connect(m_tabs_container, &TabWidget::split_pairs_changed, this, [this] {
        update_page_visibility();
        // NB: A pair that moves to another window is separated here and made again there with the same ID, which
        //     extensions never hear of, as the membership is only published once both windows have settled.
        QTimer::singleShot(0, this, [this] {
            publish_split_view_ids();
            save_split_pairs_to_session();
        });
    });
    // NB: A move reorders the tabs a pair saved as start and end.
    QObject::connect(m_tabs_container->tab_bar(), &QTabBar::tabMoved, this, [this](int, int) {
        QTimer::singleShot(0, this, [this] { save_split_pairs_to_session(); });
    });
    QObject::connect(m_tabs_container->tab_bar(), &QTabBar::tabMoved, this, [this](int, int) {
        sync_session_tab_order();
    });

    if (hub_view_id.has_value()) {
        create_new_tab(Web::HTML::ActivateTab::Yes, hub_view_id);
    } else {
        for (size_t i = 0; i < initial_urls.size(); ++i)
            create_new_tab((i == 0) ? Web::HTML::ActivateTab::Yes : Web::HTML::ActivateTab::No, TabLocation::end());
    }

    m_tabs_container->set_new_tab_action(Application::the().new_tab_action());

    auto* main_widget = new QWidget(this);
    auto* main_layout = new QVBoxLayout(main_widget);
    main_layout->setContentsMargins(0, 0, 0, 0);
    main_layout->setSpacing(0);
    main_layout->addWidget(m_tabs_container, 1);

    m_devtools_banner = new DevToolsBanner(main_widget);
    connect(m_devtools_banner, &DevToolsBanner::launch_client_requested, this, [] {
        HubConnection::the().async_launch_devtools_client();
    });
    connect(m_devtools_banner, &DevToolsBanner::disable_requested, this, [] {
        HubConnection::the().async_toggle_devtools_enabled();
    });
    m_devtools_banner->hide();
    main_layout->addWidget(m_devtools_banner);

    setCentralWidget(main_widget);
    setContextMenuPolicy(Qt::PreventContextMenu);

    // The first tab was made current before the tabs were in the window, so its focus never reached the window. Without
    // it, the window would give the focus to its first focusable widget once it is activated, rather than to the page.
    if (m_current_tab)
        focus_widget_for_tab(*m_current_tab).setFocus();

    if (Application::the().devtools_port().has_value())
        on_devtools_enabled();
}

BrowserWindow::~BrowserWindow()
{
    qApp->removeEventFilter(this);

    // NB: A window that goes away while a caller waits on its close check stands in the way of no close.
    if (auto on_complete = AK::move(m_window_close_preflight_on_complete)) {
        Core::deferred_invoke([on_complete = AK::move(on_complete)] {
            on_complete(true);
        });
    }
}

void BrowserWindow::initialize_application_actions()
{
    auto& application = Application::the();

    // Add all actions to the window itself. This allows shortcuts to activate when the system menu bar is not visible.
    addAction(application.new_tab_action());
    addAction(application.new_window_action());
    addAction(application.new_private_window_action());
    addAction(application.reopen_recently_closed_tab_action());
    addAction(application.close_current_tab_action());
    addAction(application.open_next_tab_action());
    addAction(application.open_previous_tab_action());
    addAction(application.search_tabs_action());
    addAction(application.move_focus_action());
    addAction(application.open_file_action());
    addAction(application.open_settings_action());
    addAction(application.open_downloads_action());
    addAction(application.toggle_inspector_action());
    addAction(application.toggle_inspector_picker_action());
    addAction(application.open_inspector_console_action());
    addAction(application.toggle_bookmark_bar_action());
    addAction(application.toggle_sidebar_action());
    addAction(application.toggle_nerd_mode_action());
    addAction(application.open_location_action());
    addAction(application.navigate_back_action());
    addAction(application.navigate_forward_action());
    addAction(application.reload_action());
    addAction(application.reload_bypassing_cache_action());
    addAction(application.find_in_page_action());
    addAction(application.find_next_action());
    addAction(application.find_previous_action());
    addAction(application.zoom_in_action());
    addAction(application.zoom_out_action());
    addAction(application.reset_zoom_action());
    addAction(application.quit_action());

    for (int i = 0; i < 8; ++i) {
        new QShortcut(QKeySequence(Qt::CTRL | static_cast<Qt::Key>(Qt::Key_1 + i)), this, [this, i]() {
            if (m_tabs_container->count() > 1)
                m_tabs_container->set_current_index(min(i, m_tabs_container->count() - 1));
        });
    }

    new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_9), this, [this]() {
        if (m_tabs_container->count() > 1)
            m_tabs_container->set_current_index(m_tabs_container->count() - 1);
    });
}

void BrowserWindow::initialize_application_menu()
{
    setMenuBar(Application::the().create_application_menu_bar(Application::ForBrowserWindow::Yes));
    menuBar()->setObjectName("LadybirdMenuBar");

    create_menu_bar_window_controls();
    update_menu_bar_visibility();
}

// The Ladybird menu holds what a window's own button is for: new tabs and windows, history, bookmarks and downloads,
// settings, and Ladybird itself. On macOS the menu bar holds everything else. Elsewhere the menu holds the rest too.
void BrowserWindow::initialize_ladybird_menu()
{
    auto& application = Application::the();

    m_ladybird_menu = new QMenu(this);
    m_ladybird_menu->setObjectName("LadybirdMenu");
    m_ladybird_menu->setMinimumWidth(LADYBIRD_MENU_WIDTH);

    m_ladybird_menu->addAction(application.new_tab_action());
    m_ladybird_menu->addAction(application.new_window_action());
    m_ladybird_menu->addAction(application.new_private_window_action());
    m_ladybird_menu->addAction(application.reopen_recently_closed_tab_action());
    if (m_is_private == WebView::IsPrivate::Yes) {
        auto* restart_private_session_action = m_ladybird_menu->addAction("Start a Fresh Private Session…");
        QObject::connect(restart_private_session_action, &QAction::triggered, this, [this] {
            if (m_current_tab)
                m_current_tab->show_private_session_popover();
        });
    }
    m_ladybird_menu->addSeparator();

    m_ladybird_menu->addMenu(application.history_menu());
    m_ladybird_menu->addMenu(application.bookmarks_menu());
    auto* downloads_action = m_ladybird_menu->addAction("Downloads");
    downloads_action->setShortcutVisibleInContextMenu(true);
    // NB: The application's own downloads action owns the shortcut. This item only shows it.
#if defined(AK_OS_MACOS)
    downloads_action->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_L));
#else
    downloads_action->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_J));
#endif
    downloads_action->setShortcutContext(Qt::WidgetShortcut);
    QObject::connect(downloads_action, &QAction::triggered, this, [this] {
        toolbar().show_downloads_popover();
    });
    m_ladybird_menu->addSeparator();

    m_ladybird_menu_zoom_row = new MenuZoomRow(*m_ladybird_menu, *application.zoom_out_action(), *application.reset_zoom_action(), *application.zoom_in_action(), toolbar().zoom_level_action());
    m_ladybird_menu->addAction(m_ladybird_menu_zoom_row);
    m_ladybird_menu->addAction(application.find_in_page_action());
    m_ladybird_menu->addAction(application.toggle_nerd_mode_action());
    m_ladybird_menu->addSeparator();

    m_ladybird_menu->addAction(application.open_settings_action());
    m_ladybird_menu->addMenu(application.inspect_menu());
    m_ladybird_menu->addMenu(application.debug_menu());
    m_ladybird_menu->addMenu(application.help_menu());
    // NB: On macOS, the application menu has Quit.
#if !defined(AK_OS_MACOS)
    m_ladybird_menu->addAction(application.quit_action());
#endif

    m_tabs_container->ladybird_button().setMenu(m_ladybird_menu);
}

enum class TabLayoutChoice : u8 {
    AlongTheTop,
    DownTheLeftSide,
    DownTheRightSide,
    InTheSidebar,
};

static TabLayoutChoice tab_layout_choice(WebView::TabSettings const& tab_settings)
{
    if (!tab_settings.vertical_tabs_enabled)
        return TabLayoutChoice::AlongTheTop;
    if (tab_settings.everything_in_sidebar)
        return TabLayoutChoice::InTheSidebar;
    return tab_settings.vertical_tabs_position == WebView::VerticalTabsPosition::Right ? TabLayoutChoice::DownTheRightSide : TabLayoutChoice::DownTheLeftSide;
}

void BrowserWindow::initialize_window_context_menu()
{
    m_window_context_menu = new QMenu(this);

    auto* new_tab_action = m_window_context_menu->addAction("New &Tab");
    QObject::connect(new_tab_action, &QAction::triggered, this, &BrowserWindow::open_new_tab);

    m_reopen_closed_tab_action = m_window_context_menu->addAction("&Reopen Closed Tab");
    QObject::connect(m_reopen_closed_tab_action, &QAction::triggered, this, [this] {
        Application::the().reopen_recently_closed_tab(this);
    });

    m_window_context_menu->addSeparator();

    m_always_on_top_action = m_window_context_menu->addAction("Always on T&op");
    m_always_on_top_action->setCheckable(true);
    QObject::connect(m_always_on_top_action, &QAction::triggered, this, &BrowserWindow::set_always_on_top);

    m_window_context_menu->addSeparator();

    // The tab layouts of Settings, with the sidebar's side made part of the choice.
    auto* tab_layout_menu = m_window_context_menu->addMenu("Tab &Layout");
    m_tab_layout_actions = new QActionGroup(this);
    auto add_tab_layout = [&](char const* text, TabLayoutChoice choice) {
        auto* action = tab_layout_menu->addAction(text);
        action->setCheckable(true);
        action->setData(to_underlying(choice));
        m_tab_layout_actions->addAction(action);
        QObject::connect(action, &QAction::triggered, this, [choice] {
            auto tab_settings = Application::settings().tab_settings();
            tab_settings.vertical_tabs_enabled = choice != TabLayoutChoice::AlongTheTop;
            tab_settings.everything_in_sidebar = choice == TabLayoutChoice::InTheSidebar;
            if (choice == TabLayoutChoice::DownTheLeftSide)
                tab_settings.vertical_tabs_position = WebView::VerticalTabsPosition::Left;
            else if (choice == TabLayoutChoice::DownTheRightSide)
                tab_settings.vertical_tabs_position = WebView::VerticalTabsPosition::Right;
            Application::settings().set_tab_settings(tab_settings);
        });
    };
    add_tab_layout("Along the &Top", TabLayoutChoice::AlongTheTop);
    add_tab_layout("Down the &Left Side", TabLayoutChoice::DownTheLeftSide);
    add_tab_layout("Down the &Right Side", TabLayoutChoice::DownTheRightSide);
    add_tab_layout("In the &Sidebar", TabLayoutChoice::InTheSidebar);
}

void BrowserWindow::show_window_context_menu(QPoint global_position)
{
    m_reopen_closed_tab_action->setEnabled(session().has_closed_units());
    m_always_on_top_action->setChecked(windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    auto current_tab_layout = to_underlying(tab_layout_choice(Application::settings().tab_settings()));
    for (auto* action : m_tab_layout_actions->actions())
        action->setChecked(action->data().toInt() == current_tab_layout);

    execute_context_menu(*m_window_context_menu, global_position);
}

void BrowserWindow::update_tabs_display()
{
    auto const& settings = Application::settings().tab_settings();
    m_tabs_container->set_vertical_tabs_enabled(settings.vertical_tabs_enabled);
    m_tabs_container->set_vertical_tabs_expanded(settings.vertical_tabs_expanded);
    m_tabs_container->set_vertical_tabs_expand_on_hover(settings.vertical_tabs_expand_on_hover);
    // NB: With everything in the sidebar, the sidebar is on the left, beside the traffic lights.
    m_tabs_container->set_vertical_tabs_position(settings.everything_in_sidebar ? WebView::VerticalTabsPosition::Left : settings.vertical_tabs_position);
    m_tabs_container->set_everything_in_sidebar(settings.everything_in_sidebar);
}

void BrowserWindow::rebuild_bookmarks_menu()
{
    m_tabs_container->bookmarks_bar().rebuild();
}

void BrowserWindow::on_devtools_enabled()
{
    m_devtools_banner->set_port(*Application::the().devtools_port());
    m_devtools_banner->show();
}

void BrowserWindow::on_devtools_disabled()
{
    m_devtools_banner->hide();
}

Tab& BrowserWindow::new_tab_from_url(URL::URL const& url, Web::HTML::ActivateTab activate_tab, TabLocation location)
{
    auto& tab = create_new_tab(activate_tab, location);
    tab.navigate(url);
    return tab;
}

void BrowserWindow::open_new_tab()
{
    // NB: With the focus already in the selected tab's address field, its focus ring moves to the new tab's field as it
    //     is, rather than fading in again.
    auto focus_ring_transition = focus_is_in_location_edit_of(*this) ? Tab::FocusRingTransition::Immediate : Tab::FocusRingTransition::FadeIn;
    auto& tab = new_tab_from_url(Application::the().effective_new_tab_page_url(), Web::HTML::ActivateTab::Yes, TabLocation::end());
    tab.set_url_is_hidden(true);
    tab.focus_location_editor(focus_ring_transition);
}

void BrowserWindow::duplicate_tab(Tab& source_tab, Web::HTML::ActivateTab activate_tab, Optional<i32> history_step)
{
    // A tab that hasn't loaded keeps its history in the session store.
    Optional<WebView::SessionHistorySnapshot> history;
    if (source_tab.is_loaded())
        history = source_tab.view().session_history_snapshot();
    else if (auto session_tab_id = source_tab.session_tab_id(); session_tab_id.has_value())
        history = session().load_tab_history(*session_tab_id);
    auto fallback_url = source_tab.url();

    if (history.has_value() && history_step.has_value()) {
        auto step_index = history->used_steps.find_first_index(*history_step);
        if (!step_index.has_value())
            return;
        history->current_used_step_index = *step_index;

        auto top_level_entry = history->entries.last_matching([&](auto const& entry) { return entry.step <= *history_step; });
        if (top_level_entry.has_value())
            fallback_url = WebView::display_url_for_session_history_entry(*top_level_entry);
    }

    auto& duplicate = create_new_tab(activate_tab, TabLocation::after_tab(source_tab));
    if (!history.has_value() || duplicate.view().restore_session_history_from_snapshot(history.release_value()).is_error())
        duplicate.navigate(fallback_url);
}

void BrowserWindow::open_history_entry_in_new_tab(Tab& source_tab, int delta, Web::HTML::ActivateTab activate_tab)
{
    if (auto step = source_tab.view().history_step_at_delta(delta); step.has_value())
        duplicate_tab(source_tab, activate_tab, *step);
}

void BrowserWindow::restore_tabs(Vector<RestoredSessionTab> const& tabs, i64 active_tab_index)
{
    if (tabs.is_empty())
        return;

    // The first tab a strip gets becomes its current tab, so the active tab goes in first, at what's then index 0, and
    // every other tab goes in around it at its own index.
    auto active_index = static_cast<size_t>(clamp<i64>(active_tab_index, 0, static_cast<i64>(tabs.size()) - 1));
    Vector<QPointer<Tab>> restored_tabs;
    restored_tabs.resize(tabs.size());
    restored_tabs[active_index] = &create_restored_tab(tabs[active_index], 0, false);
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (i != active_index)
            restored_tabs[i] = &create_restored_tab(tabs[i], static_cast<int>(i), !tabs[i].pinned);
    }

    // The pairs come back once every tab is in its place, as a pair's tabs must sit next to each other.
    Vector<Optional<SessionSplitMembership>> memberships;
    for (auto const& tab : tabs)
        memberships.append(tab.split);
    rebuild_split_pairs(restored_tabs, memberships);
}

SessionStore& BrowserWindow::session() const
{
    return Application::session_store(m_is_private);
}

Optional<WebView::HistoryEntry> BrowserWindow::history_entry_for_url(URL::URL const& url) const
{
    if (m_is_private == WebView::IsPrivate::Yes)
        return {};
    return Application::history_store().entry_for_url(url);
}

Tab& BrowserWindow::create_restored_tab(RestoredSessionTab const& restored, int index, bool defer)
{
    if (defer) {
        // Until the tab loads, it shows what browsing history knows about its page.
        auto entry = history_entry_for_url(restored.url);
        DeferredTab deferred_tab {
            .session_tab_id = restored.tab_id,
            .url = restored.url,
            .title = entry.has_value() && entry->title.has_value() ? qstring_from_ak_string(*entry->title) : qstring_from_ak_string(restored.url.serialize()),
            .favicon = entry.has_value() && entry->favicon_png.has_value() ? favicon_from_png(entry->favicon_png->bytes(), TAB_ICON_SIZE) : QIcon {},
            .history = {},
            .discarded_tab_state_id = {},
            // NB: A restored tab loads in a new view, and the Hub opens every new view of a window that is not private
            //     in the default identity (WebView::Application::session_for_new_view()). So that is the tab's scope
            //     before it loads, as it is after.
            .identity_id = m_is_private == WebView::IsPrivate::No ? MUST(String::from_utf8(Privacy::DEFAULT_IDENTITY_ID)) : Optional<String> {},
        };
        auto* tab = new Tab(this, AK::move(deferred_tab));
        tab->set_pinned(restored.pinned);
        m_tabs_container->insert_tab(index, tab, tab->title());
        initialize_tab(tab);
        tab_title_changed(m_tabs_container->index_of(tab), tab->title());
        return *tab;
    }

    auto* tab = new Tab(this);
    // The tab already has a row, so initialize_tab() doesn't register a new one.
    tab->set_session_tab_id(restored.tab_id);
    tab->set_pinned(restored.pinned);

    if (!m_current_tab)
        set_current_tab(tab);
    m_tabs_container->insert_tab(index, tab, "New Tab");
    initialize_tab(tab);

    auto history = session().load_tab_history(restored.tab_id);
    if (!history.has_value() || tab->view().restore_session_history_from_snapshot(history.release_value()).is_error())
        tab->navigate(restored.url);
    return *tab;
}

Tab& BrowserWindow::create_new_tab(Web::HTML::ActivateTab activate_tab, Optional<u64> hub_view_id)
{
    cancel_window_close_preflight();
    if (!hub_view_id.has_value())
        return create_new_tab(activate_tab, TabLocation::end());

    auto* tab = new Tab(this, hub_view_id);

    // FIXME: Merge with other overload
    if (m_current_tab == nullptr) {
        set_current_tab(tab);
    }

    m_tabs_container->add_tab(tab, "New Tab");
    if (activate_tab == Web::HTML::ActivateTab::Yes)
        m_tabs_container->set_current_tab(tab);

    initialize_tab(tab);
    return *tab;
}

FullscreenMode& BrowserWindow::fullscreen_mode()
{
    return *m_fullscreen_mode;
}

bool BrowserWindow::uses_client_side_decorations()
{
    return !use_native_macos_window_controls() && Application::settings().config_variable_as_bool(WebView::ConfigVariableID::UseClientSideWindowDecorations);
}

bool BrowserWindow::has_chrome_in_titlebar()
{
    return use_native_macos_window_controls() || uses_client_side_decorations();
}

Tab& BrowserWindow::create_new_tab(Web::HTML::ActivateTab activate_tab, TabLocation location)
{
    cancel_window_close_preflight();

    auto* tab = new Tab(this);

    if (m_current_tab == nullptr) {
        set_current_tab(tab);
    }

    auto insertion_index = m_tabs_container->count();
    switch (location.kind()) {
    case TabLocation::Kind::End:
        break;
    case TabLocation::Kind::AfterCurrentTab:
        insertion_index = constrain_insertion_index(m_tabs_container->current_index() + 1, false);
        // Tabs opened in the background line up after the current tab in the order they were opened.
        if (activate_tab == Web::HTML::ActivateTab::No) {
            while (insertion_index < m_tabs_container->count() && m_background_tabs_from_current_tab.contains([&](auto const& background_tab) { return background_tab == m_tabs_container->tab(insertion_index); }))
                ++insertion_index;
        }
        break;
    case TabLocation::Kind::AfterTab:
        if (auto* source_tab = location.tab(); source_tab) {
            if (auto source_tab_index = tab_index(source_tab); source_tab_index != -1)
                insertion_index = source_tab_index + 1;
        }
        break;
    case TabLocation::Kind::AtIndex:
        insertion_index = location.index();
        break;
    }
    // A new tab is unpinned, so it never lands inside the pinned group.
    m_tabs_container->insert_tab(constrain_insertion_index(insertion_index, false), tab, "New Tab");

    if (activate_tab == Web::HTML::ActivateTab::Yes)
        m_tabs_container->set_current_tab(tab);
    else if (location.kind() == TabLocation::Kind::AfterCurrentTab)
        m_background_tabs_from_current_tab.append(tab);

    initialize_tab(tab);

    return *tab;
}

void BrowserWindow::initialize_tab(Tab* tab)
{
    if (m_session_window_id.has_value() && !tab->session_tab_id().has_value()) {
        auto insertion_index = tab_index(tab);
        SessionStore::TabOpened opened {
            .window_id = m_session_window_id,
            .initial_url = {},
            .insertion_index = insertion_index >= 0 ? Optional<i64> { insertion_index } : Optional<i64> {},
            .is_active = m_current_tab == tab ? SessionStore::IsActive::Yes : SessionStore::IsActive::No,
        };
        auto session_tab_id = session().tab_opened(AK::move(opened));
        if (session_tab_id.is_error())
            dbgln("Unable to register the new tab with the session store: {}", session_tab_id.error());
        else
            tab->set_session_tab_id(session_tab_id.value());
    }

    QObject::connect(tab, &Tab::title_changed, this, &BrowserWindow::tab_title_changed);
    QObject::connect(tab, &Tab::favicon_changed, this, &BrowserWindow::tab_favicon_changed);
    QObject::connect(tab, &Tab::audio_state_changed, this, &BrowserWindow::tab_audio_state_changed);
    QObject::connect(tab, &Tab::microphone_in_use_changed, this, [this] {
        m_tabs_container->tab_bar()->update_microphone_indicators();
    });
    QObject::connect(tab, &Tab::loading_changed, this, [this] {
        m_tabs_container->tab_bar()->update_loading_ring_animation();
    });

    if (tab->is_loaded())
        initialize_tab_view(tab);
    else
        QObject::connect(tab, &Tab::loaded, this, [this, tab] { initialize_tab_view(tab); }, Qt::SingleShotConnection);

    initialize_tab_buttons(tab);
}

void BrowserWindow::initialize_tab_view(Tab* tab)
{
    // NB: A tab that loads after joining a pair tells the Hub of its split view now that it has a view.
    if (m_tabs_container->split_pair_of(tab))
        QTimer::singleShot(0, this, [this] { publish_split_view_ids(); });

    // NB: A drop loads in the page it landed on, which in a split view need not be the current tab's.
    QObject::connect(&tab->view(), &WebContentView::urls_dropped, this, [this, tab = QPointer<Tab>(tab)](auto& urls) {
        VERIFY(urls.size());
        if (!tab || tab_index(tab) < 0)
            return;
        tab->view().load_from_user_input(ak_url_from_qurl(urls[0]));

        for (qsizetype i = 1; i < urls.size(); ++i) {
            auto url = ak_url_from_qurl(urls[i]);
            if (WebView::is_url_handled_internally(url))
                new_tab_from_url(url, Web::HTML::ActivateTab::No, TabLocation::end());
            else
                tab->view().open_url_in_new_tab(url, Web::HTML::ActivateTab::No);
        }
    });

    tab->view().on_open_new_view = [this, opener = QPointer<Tab>(tab)](auto activate_tab, Web::HTML::WebViewHints hints, u64 hub_view_id) {
        // A link opened in split view comes back as a new view, which becomes the end side beside the page it came from.
        if (opener && !hints.popup && opener->take_opens_next_view_in_split_view()) {
            auto& new_tab = create_new_tab(Web::HTML::ActivateTab::No, hub_view_id);
            pair_new_tab_beside(*opener, new_tab);
            return;
        }
        if (hints.popup) {
            auto cascaded_configuration = Application::the().configuration_for_new_window();
            WindowConfiguration configuration {
                .x = hints.screen_x.has_value() ? hints.screen_x : cascaded_configuration.x,
                .y = hints.screen_y.has_value() ? hints.screen_y : cascaded_configuration.y,
            };
            auto& window = Application::the().new_window({}, configuration, IsPopupWindow::Yes, m_is_private, hub_view_id);
            window.place_popup_window(hints, *screen());
            return;
        }
        create_new_tab(activate_tab, hub_view_id);
    };
}

void BrowserWindow::uninitialize_tab(Tab* tab)
{
    QObject::disconnect(tab, nullptr, this, nullptr);
    if (tab->is_loaded())
        QObject::disconnect(&tab->view(), nullptr, this, nullptr);
}

void BrowserWindow::adopt_tab(Tab& tab, int index)
{
    cancel_window_close_preflight();

    // A tab keeps its pin in its new window, inside that window's matching group.
    index = constrain_insertion_index(index, tab.is_pinned());

    tab.set_window(*this);
    m_tabs_container->insert_tab(index, &tab, "New Tab");
    if (tab.is_loaded())
        tab.view().finish_window_move();
    if (!m_session_window_id.has_value())
        register_window_with_session_store();
    auto moved_tab_id = tab.session_tab_id();
    initialize_tab(&tab);
    tab_title_changed(index, tab.title());

    if (moved_tab_id.has_value()) {
        if (m_session_window_id.has_value()) {
            SessionStore::TabMoved moved {
                .tab_id = *moved_tab_id,
                .new_window_id = *m_session_window_id,
                .ordinal = index,
            };
            session().tab_moved(AK::move(moved));
            sync_session_tab_order();
        } else {
            // The source window's reported order no longer includes this tab; it must leave
            // tracking rather than stay mapped there.
            session().tab_detached(*moved_tab_id);
            tab.clear_session_tab_id();
        }
    }

    if (tab.is_loaded()) {
        tab.view().set_device_pixel_ratio(m_screen_observer->device_pixel_ratio());
        tab.view().set_display_metadata(m_screen_observer->display_id(), m_screen_observer->refresh_rate(), m_screen_observer->screen_shows_high_dynamic_range());
    }

    m_tabs_container->set_current_tab(&tab);
}

void BrowserWindow::move_tab_to_window(int index, BrowserWindow& target_window, int target_index)
{
    if (index < 0 || index >= m_tabs_container->count())
        return;

    // A tab of a pair takes its pair along.
    if (auto const* pair = m_tabs_container->split_pair_of(m_tabs_container->tab(index)); pair && &target_window != this) {
        move_split_pair_to_window(pair->id, target_window, target_index);
        return;
    }

    if (&target_window == this) {
        if (target_index > index)
            --target_index;
        target_index = clamp(target_index, 0, m_tabs_container->count() - 1);
        move_tab(index, target_index);
        return;
    }

    if (is_private() != target_window.is_private())
        return;

    cancel_window_close_preflight();

    auto* tab = m_tabs_container->tab(index);
    if (tab->is_loaded())
        tab->view().prepare_for_window_move();
    uninitialize_tab(tab);
    m_tabs_container->take_tab(index);
    if (m_current_tab == tab)
        set_current_tab(m_tabs_container->count() > 0 ? m_tabs_container->tab(m_tabs_container->current_index()) : nullptr);

    target_window.adopt_tab(*tab, target_index);
    sync_session_tab_order();

    if (m_tabs_container->count() == 0)
        close();
}

BrowserWindow& BrowserWindow::detach_tab_to_new_window(int index, QPoint global_position, DetachedWindowFollowsPointer follows_pointer)
{
    VERIFY(index >= 0 && index < m_tabs_container->count());

    // NB: A window that follows the pointer can't be maximized, so it takes the size this window has when restored.
    auto size = follows_pointer == DetachedWindowFollowsPointer::Yes && isMaximized() ? normalGeometry().size() : this->size();
    WindowConfiguration configuration {
        .x = Web::DevicePixels { global_position.x() - 160 },
        .y = Web::DevicePixels { global_position.y() - 18 },
        .width = Web::DevicePixels { size.width() },
        .height = Web::DevicePixels { size.height() },
        .maximized = follows_pointer == DetachedWindowFollowsPointer::No && isMaximized(),
    };

    auto& window = Application::the().new_window({}, configuration, IsPopupWindow::No, m_is_private, {}, ShowWindow::No);
    move_tab_to_window(index, window, 0);

    if (configuration.maximized == true)
        window.showMaximized();
    else
        window.show();

    window.activateWindow();
    window.raise();
    return window;
}

void BrowserWindow::set_failed_download_count(size_t count)
{
    // Failed downloads that are cleared or retried are no longer looked at.
    m_failed_download_count = count;
    m_acknowledged_failed_download_count = min(m_acknowledged_failed_download_count, count);
}

void BrowserWindow::acknowledge_failed_downloads()
{
    m_acknowledged_failed_download_count = m_failed_download_count;
    toolbar().update_downloads_button();
}

void BrowserWindow::set_current_tab(Tab* tab)
{
    if (tab == m_current_tab)
        return;

    // A restored tab loads only once it's selected.
    if (tab)
        tab->ensure_loaded();

    // What a tab's toolbar showed belongs to that tab, so it goes away with it however another tab is selected.
    // NB: The page's visibility follows what the window displays, which update_page_visibility() sees to. Of the two
    //     sides of a shown pair, the one that's no longer current stays visible.
    auto* previous_tab = m_current_tab;
    if (m_current_tab) {
        m_current_tab->close_popovers();
        m_current_tab->view().set_current_tab_of_window(false);
    }

    m_current_tab = tab;
    m_background_tabs_from_current_tab.clear();

    if (m_current_tab) {
        m_current_tab->clear_attention();
        m_current_tab->view().set_current_tab_of_window(true);

        if (auto session_tab_id = m_current_tab->session_tab_id(); session_tab_id.has_value())
            session().active_tab_changed(*session_tab_id);
    }

    // The pages a pair shows beside the current one load, and only then is visibility published.
    for (auto* displayed : m_tabs_container->page_area().displayed_tabs())
        displayed->ensure_loaded();
    update_page_visibility();

    // NB: A prompt shows only for the current tab, so the tab left and the tab selected each check theirs again.
    if (previous_tab && tab_index(previous_tab) >= 0)
        previous_tab->update_permission_prompts();
    if (m_current_tab) {
        m_current_tab->update_permission_prompts();
        m_current_tab->update_split_view_side_state();
    }

    reposition_page_cards();
    Application::the().report_active_view();
}

void BrowserWindow::show_page_card(PageCardSlot slot, QString const& title, QString const& text, Vector<PageCard::Button> buttons)
{
    auto& card = m_page_cards[to_underlying(slot)];
    if (card)
        card->deleteLater();
    card = new PageCard(*m_tabs_container, title, text, AK::move(buttons));
    QObject::connect(card, &QObject::destroyed, this, [this] {
        QTimer::singleShot(0, this, [this] { reposition_page_cards(); });
    });
    if (m_page_cards_view)
        m_page_cards_view->add_floating_surface(*card);
    card->show();
    // The shadow of a card follows where the card moves while it is shown, so the card only moves once it is.
    reposition_page_cards();
}

// The cards stack from the top of the page down, in the order of their slots.
void BrowserWindow::reposition_page_cards()
{
    static constexpr int CARD_SPACING = 10;

    // The cards float over the page of the current tab alone.
    auto* view = m_current_tab ? &m_current_tab->view() : nullptr;
    if (m_page_cards_view != view) {
        for (auto& card : m_page_cards) {
            if (card && m_page_cards_view)
                m_page_cards_view->remove_floating_surface(*card);
            if (card && view)
                view->add_floating_surface(*card);
        }
        m_page_cards_view = view;
    }

    int top_offset = 0;
    for (auto& card : m_page_cards) {
        if (!card || !view)
            continue;
        card->reposition(*view, top_offset);
        top_offset += card->height() + CARD_SPACING;
    }
}

void BrowserWindow::activate_tab(int index)
{
    m_tabs_container->set_current_index(index);
}

Tab* BrowserWindow::activate_tab_with_url(URL::URL const& url, URL::ExcludeFragment exclude_fragment)
{
    for (int index = 0; index < m_tabs_container->count(); ++index) {
        auto* tab = m_tabs_container->tab(index);
        if (tab && tab->url().equals(url, exclude_fragment)) {
            m_tabs_container->set_current_index(index);
            return tab;
        }
    }
    return nullptr;
}

bool BrowserWindow::definitely_close_tab(int index)
{
    return close_tab(index, SessionStore::KeepForReopening::Yes);
}

void BrowserWindow::close_tab_without_keeping_it(int index)
{
    (void)close_tab(index, SessionStore::KeepForReopening::No);
}

bool BrowserWindow::close_tab(int index, SessionStore::KeepForReopening keep_for_reopening)
{
    cancel_window_close_preflight();

    if (m_tabs_container->count() == 1 && RemoteDownloads::the().has_active_downloads() && visible_browser_window_count() <= 1) {
        if (!Application::the().confirm_stop_active_downloads(this))
            return false;
    }

    auto* tab = m_tabs_container->tab(index);

    // Closing one side of a pair gives the window to the other side. The current side's partner is selected first, so no
    // neighbor is selected, and loaded, in between.
    Optional<ClosedSplitSide> closed_split_side;
    if (auto const* pair = m_tabs_container->split_pair_of(tab)) {
        QPointer<Tab> partner = pair->partner_of(tab);
        auto pair_id = pair->id;
        auto closed_was_current = tab == m_current_tab;
        // NB: What Reopen Closed Tab needs to bring the pair back is taken before the pair is separated.
        if (auto survivor_id = partner ? partner->session_tab_id() : Optional<SessionTabId> {}; survivor_id.has_value()) {
            auto selected = ClosedSplitSide::Selected::Neither;
            if (closed_was_current)
                selected = ClosedSplitSide::Selected::ClosedSide;
            else if (partner == m_current_tab)
                selected = ClosedSplitSide::Selected::Survivor;
            closed_split_side = ClosedSplitSide {
                .survivor_tab_id = *survivor_id,
                .closed_side_was_start = pair->start == tab,
                .start_fraction = pair->start_fraction,
                .selected = selected,
            };
        }
        m_tabs_container->dissolve_split_pair(pair_id);
        if (closed_was_current && partner) {
            m_tabs_container->set_current_tab(partner);
            if (partner->is_loaded())
                focus_widget_for_tab(*partner).setFocus();
        }
        index = m_tabs_container->index_of(tab);
    }

    m_tabs_container->remove_tab(index);
    if (auto session_tab_id = tab->session_tab_id(); session_tab_id.has_value()) {
        SessionStore::TabClosed closed {
            .tab_id = *session_tab_id,
            .closed_at = UnixDateTime::now(),
            .keep_for_reopening = keep_for_reopening,
            .split_side = closed_split_side,
        };
        // NB: The store clears both sides' memberships along with the close.
        m_saved_split_memberships.remove(*session_tab_id);
        if (closed_split_side.has_value())
            m_saved_split_memberships.set(closed_split_side->survivor_tab_id, {});
        if (auto result = session().tab_closed(AK::move(closed)); result.is_error())
            dbgln("Unable to record the closed tab in the session store: {}", result.error());
    }
    Application::the().update_reopen_recently_closed_actions();
    tab->deleteLater();

    if (m_tabs_container->count() == 0)
        close();

    return true;
}

// A discarded tab stands in the tab strip as one that a restored session hasn't loaded yet, which it is replaced with.
// Closing the tab's view closes its pages, and so lets the processes that hosted them exit if they host nothing else.
void BrowserWindow::discard_tab(Tab& tab)
{
    // NB: The Hub decides which tabs to discard. The user may have selected or pinned the tab while the request was on
    //     its way, or its window may have stopped keeping its history, which the Hub learns of soon after. A tab that
    //     reviews a report would lose the report, which only its page holds, and one with an unfinished edit of its
    //     address would lose the edit.
    auto index = tab_index(&tab);
    // NB: A page on display, such as the other side of a shown pair, is in use even when its tab isn't current.
    if (index < 0 || &tab == m_current_tab || m_tabs_container->page_area().is_displayed(&tab) || tab.is_pinned() || tab.is_in_report_review() || tab.has_open_inspector() || tab.location_edit_with_parked_editing()) {
        tab.view().decline_discard();
        return;
    }
    if (!tab.is_loaded() || !tab.session_tab_id().has_value()) {
        dbgln("Unable to discard tab {}", tab.url());
        if (tab.is_loaded())
            tab.view().decline_discard();
        return;
    }

    // NB: The Hub has the final say, as the tab may have started to do something the user would miss since it asked.
    auto discarded_tab_state_id = tab.view().keep_state_for_discarding();
    if (!discarded_tab_state_id.has_value())
        return;

    DeferredTab deferred_tab {
        .session_tab_id = *tab.session_tab_id(),
        .url = tab.url(),
        .title = tab.title(),
        .favicon = tab.favicon(),
        .history = tab.view().session_history_snapshot(),
        .discarded_tab_state_id = discarded_tab_state_id,
        .identity_id = tab.view().identity_id(),
    };
    auto* discarded_tab = new Tab(this, AK::move(deferred_tab));
    discarded_tab->set_needs_attention(tab.needs_attention());
    // NB: The tab that stands in for the discarded one takes its place among the tabs that the window and other tabs
    //     refer to, such as the background tabs opened from the current tab, which new ones open after.
    for (auto& background_tab : m_background_tabs_from_current_tab) {
        if (background_tab == &tab)
            background_tab = discarded_tab;
    }
    for (int i = 0; i < m_tabs_container->count(); ++i) {
        if (auto* other_tab = m_tabs_container->tab(i))
            other_tab->did_replace_tab(tab, *discarded_tab);
    }

    uninitialize_tab(&tab);
    m_tabs_container->replace_tab(index, discarded_tab);
    initialize_tab(discarded_tab);
    tab_title_changed(index, discarded_tab->title());
    tab_favicon_changed(index, discarded_tab->favicon());
    tab.deleteLater();
}

void BrowserWindow::move_tab(int old_index, int new_index)
{
    auto* tab = m_tabs_container->tab(old_index);
    if (!tab)
        return;

    // The two tabs of a pair move as one, and a tab never lands between the tabs of another pair.
    if (auto const* pair = m_tabs_container->split_pair_of(tab)) {
        QPointer<Tab> start = pair->start;
        QPointer<Tab> end = pair->end;
        auto start_index = tab_index(start);
        auto count = m_tabs_container->count();
        // The place the pair's start lands at, among the tabs without the pair.
        auto target = clamp(new_index, pinned_tab_count(), count - 2);
        if (new_index > old_index && tab == start)
            target = clamp(new_index - 1, pinned_tab_count(), count - 2);
        if (target == start_index)
            return;
        auto checks = m_tabs_container->defer_split_pair_checks();
        if (target < start_index) {
            // NB: Skip back over a whole pair rather than into it.
            if (auto const* other = m_tabs_container->split_pair_of(m_tabs_container->tab(target)); other && m_tabs_container->tab(target) == other->end)
                --target;
            m_tabs_container->tab_bar()->moveTab(start_index, target);
            m_tabs_container->tab_bar()->moveTab(tab_index(end), target + 1);
        } else {
            if (auto const* other = m_tabs_container->split_pair_of(m_tabs_container->tab(target + 1)); other && m_tabs_container->tab(target + 1) == other->start)
                ++target;
            target = min(target, count - 2);
            m_tabs_container->tab_bar()->moveTab(tab_index(end), target + 1);
            m_tabs_container->tab_bar()->moveTab(tab_index(start), target);
        }
        return;
    }

    auto pinned_count = pinned_tab_count();
    if (tab->is_pinned())
        new_index = clamp(new_index, 0, pinned_count - 1);
    else
        new_index = clamp(new_index, pinned_count, m_tabs_container->count() - 1);
    // A tab never lands between the two tabs of a pair. It goes past the pair, the way it was moving.
    if (!tab->is_pinned() && new_index != old_index) {
        Vector<Tab*> others;
        for (int i = 0; i < m_tabs_container->count(); ++i) {
            if (i != old_index)
                others.append(m_tabs_container->tab(i));
        }
        if (new_index > 0 && new_index < static_cast<int>(others.size())) {
            if (auto const* pair = m_tabs_container->split_pair_of(others[new_index - 1]); pair && pair->start == others[new_index - 1] && pair->end == others[new_index])
                new_index += new_index > old_index ? 1 : -1;
        }
        new_index = clamp(new_index, pinned_count, m_tabs_container->count() - 1);
    }
    if (new_index != old_index)
        m_tabs_container->tab_bar()->moveTab(old_index, new_index);
}

int BrowserWindow::pinned_tab_count() const
{
    return m_tabs_container->tab_bar()->pinned_tab_count();
}

int BrowserWindow::constrain_insertion_index(int index, bool pinned) const
{
    auto pinned_count = pinned_tab_count();
    if (pinned)
        return clamp(index, 0, pinned_count);
    index = clamp(index, pinned_count, m_tabs_container->count());
    // A new tab never lands between the two tabs of a pair. It goes after the pair.
    if (index > 0 && index < m_tabs_container->count()) {
        if (auto const* pair = m_tabs_container->split_pair_of(m_tabs_container->tab(index)); pair && m_tabs_container->tab(index) == pair->end)
            ++index;
    }
    return index;
}

void BrowserWindow::pin_tab(Tab& tab, Optional<int> pinned_index)
{
    auto index = tab_index(&tab);
    if (index < 0 || tab.is_pinned())
        return;

    // A pinned tab can't be one side of a pair, so its pair is separated first.
    if (auto const* pair = m_tabs_container->split_pair_of(&tab))
        m_tabs_container->dissolve_split_pair(pair->id);
    index = tab_index(&tab);

    auto pinned_count = pinned_tab_count();
    auto destination = clamp(pinned_index.value_or(pinned_count), 0, pinned_count);
    tab.set_pinned(true);
    if (index != destination)
        m_tabs_container->tab_bar()->moveTab(index, destination);
    pinned_state_changed(tab);
}

void BrowserWindow::unpin_tab(Tab& tab)
{
    auto index = tab_index(&tab);
    if (index < 0 || !tab.is_pinned())
        return;

    auto destination = pinned_tab_count() - 1;
    tab.set_pinned(false);
    if (index != destination)
        m_tabs_container->tab_bar()->moveTab(index, destination);
    pinned_state_changed(tab);
}

void BrowserWindow::pinned_state_changed(Tab& tab)
{
    // A move already reported the new order, through the tab bar's tabMoved signal.
    if (auto session_tab_id = tab.session_tab_id(); session_tab_id.has_value()) {
        if (auto result = session().tab_pinned_changed(*session_tab_id, tab.is_pinned()); result.is_error())
            dbgln("Unable to record the tab's pin in the session store: {}", result.error());
    }
    update_tab_close_button(tab);
    m_tabs_container->update_tab_layout();
}

void BrowserWindow::activate_first_unpinned_tab()
{
    if (auto first_unpinned = pinned_tab_count(); first_unpinned < m_tabs_container->count())
        activate_tab(first_unpinned);
}

void BrowserWindow::register_window_with_session_store()
{
    if (auto session_window_id = session().window_opened(); session_window_id.is_error())
        dbgln("Unable to register the new window with the session store: {}", session_window_id.error());
    else
        m_session_window_id = session_window_id.value();
}

void BrowserWindow::sync_session_tab_order()
{
    if (!m_session_window_id.has_value())
        return;

    Vector<SessionTabId> tab_order;
    tab_order.ensure_capacity(m_tabs_container->count());
    for (int i = 0; i < m_tabs_container->count(); ++i) {
        if (auto session_tab_id = m_tabs_container->tab(i)->session_tab_id(); session_tab_id.has_value())
            tab_order.append(*session_tab_id);
    }

    SessionStore::TabOrderChanged changed {
        .window_id = *m_session_window_id,
        .ordered_tabs = AK::move(tab_order),
    };
    session().tab_order_changed(AK::move(changed));
}

void BrowserWindow::open_file()
{
    m_current_tab->open_file();
}

void BrowserWindow::request_to_close_tab(int index)
{
    auto* tab = m_tabs_container->tab(index);
    tab->request_close();
}

int BrowserWindow::tab_index(Tab* tab)
{
    return m_tabs_container->index_of(tab);
}

void BrowserWindow::update_window_title(QString const& title)
{
    char const* format = is_private() == WebView::IsPrivate::Yes
        ? "%1 - " BROWSER_PRODUCT_NAME " (Private)"
        : "%1 - " BROWSER_PRODUCT_NAME;
    setWindowTitle(QString(format).arg(title));
}

void BrowserWindow::tab_title_changed(int index, QString const& title)
{
    m_tabs_container->set_tab_text(index, title);
    m_tabs_container->set_tab_tooltip(index, title);

    if (m_tabs_container->current_index() == index)
        update_window_title(title);
}

void BrowserWindow::tab_favicon_changed(int index, QIcon const& icon)
{
    if (index < 0)
        return;
    m_tabs_container->set_tab_icon(index, icon);
}

void BrowserWindow::update_chrome_style()
{
    menuBar()->setStyleSheet(ChromeStyle::menu_bar_style_sheet(Theme::chrome_palette(*this)));
    if (m_ladybird_menu_zoom_row)
        m_ladybird_menu_zoom_row->update_style();
}

TabBarButton* BrowserWindow::create_tab_close_button(Tab& tab)
{
    auto* close_button = new TabBarButton(create_chrome_icon(ChromeIcon::TabClose, Theme::chrome_palette(*this)), TabBarButton::Role::Close);
    close_button->setToolTip("Close Tab");
    connect(close_button, &QPushButton::clicked, this, [this, tab = &tab]() {
        m_tabs_container->tab_bar()->lock_tab_widths();
        request_to_close_tab(m_tabs_container->index_of(tab));
    });
    return close_button;
}

void BrowserWindow::initialize_tab_buttons(Tab* tab)
{
    auto index = m_tabs_container->index_of(tab);
    m_tabs_container->set_tab_icon(index, tab->tab_icon());

    // A pinned tab has no close button.
    m_tabs_container->tab_bar()->set_tab_close_button(index, tab->is_pinned() ? nullptr : create_tab_close_button(*tab));
    m_tabs_container->update_tab_button_visibility();
    update_tab_audio_button(*tab);
}

void BrowserWindow::update_tab_close_button(Tab& tab)
{
    auto index = m_tabs_container->index_of(&tab);
    if (index < 0)
        return;

    m_tabs_container->tab_bar()->set_tab_close_button(index, tab.is_pinned() ? nullptr : create_tab_close_button(tab));
    m_tabs_container->update_tab_button_visibility();
}

void BrowserWindow::update_tab_button_icons()
{
    for (int index = 0; index < m_tabs_container->count(); ++index) {
        if (auto* button = m_tabs_container->tab_bar()->tab_close_button(index))
            button->setIcon(create_chrome_icon(ChromeIcon::TabClose, Theme::chrome_palette(*this)));

        if (auto* button = m_tabs_container->tab_bar()->tab_audio_button(index))
            button->setIcon(icon_for_page_mute_state(*m_tabs_container->tab(index)));
    }
}

void BrowserWindow::create_menu_bar_window_controls()
{
    if constexpr (!use_native_macos_window_controls()) {
        auto window_control_buttons = create_window_control_buttons(*menuBar(), "LadybirdMenuBarWindowControls", { 16, 16 }, { 34, 30 });
        m_menu_bar_window_controls = window_control_buttons.container;
        m_menu_bar_minimize_window_button = window_control_buttons.minimize;
        m_menu_bar_maximize_window_button = window_control_buttons.maximize;
        m_menu_bar_close_window_button = window_control_buttons.close;
        auto on_left = window_controls_on_left();
        if (!on_left)
            menuBar()->setCornerWidget(m_menu_bar_window_controls, Qt::TopRightCorner);

        // NB: A menu bar insets its corner widgets by its leading padding, so the room before the first menu comes from
        //     a corner widget of its own, and the window controls can reach the window's edge.
        auto* leading_room = new QWidget(menuBar());
        auto* leading_room_layout = new QHBoxLayout(leading_room);
        leading_room_layout->setContentsMargins(on_left ? 0 : MENU_BAR_LEADING_ROOM, 0, 0, 0);
        if (on_left) {
            leading_room_layout->setSpacing(0);
            leading_room_layout->addWidget(m_menu_bar_window_controls);
            leading_room_layout->addSpacing(MENU_BAR_LEADING_ROOM);
        }
        menuBar()->setCornerWidget(leading_room, Qt::TopLeftCorner);

        connect(m_menu_bar_minimize_window_button, &QToolButton::clicked, this, [this] {
            showMinimized();
        });
        connect(m_menu_bar_maximize_window_button, &QToolButton::clicked, this, [this] {
            toggle_window_maximized();
        });
        connect(m_menu_bar_close_window_button, &QToolButton::clicked, this, [this] {
            close();
        });

        update_menu_bar_window_control_icons();
    }
}

void BrowserWindow::update_menu_bar_visibility()
{
    auto show_menu_bar = show_menu_bar_option_available() && Application::settings().appearance().show_menu_bar;

    // Update the controls first so the menu bar measures its corner widgets with the controls visible when shown.
    if (m_menu_bar_window_controls)
        m_menu_bar_window_controls->setVisible(show_menu_bar && uses_client_side_decorations());

    menuBar()->setVisible(show_menu_bar);

    // A full-screen window has no window controls of its own on display, so the chrome leaves no room for them.
    m_tabs_container->set_window_controls_visible(!show_menu_bar && has_chrome_in_titlebar() && !isFullScreen());
}

void BrowserWindow::update_menu_bar_window_control_icons()
{
    if (!m_menu_bar_minimize_window_button || !m_menu_bar_maximize_window_button || !m_menu_bar_close_window_button)
        return;

    auto is_maximized = this->isMaximized();
    m_menu_bar_minimize_window_button->setIcon(create_chrome_icon(ChromeIcon::WindowMinimize, Theme::chrome_palette(*this)));
    m_menu_bar_maximize_window_button->setIcon(create_chrome_icon(is_maximized ? ChromeIcon::WindowRestore : ChromeIcon::WindowMaximize, Theme::chrome_palette(*this)));
    m_menu_bar_maximize_window_button->setToolTip(is_maximized ? "Restore" : "Maximize");
    m_menu_bar_close_window_button->setIcon(create_chrome_icon(ChromeIcon::WindowClose, Theme::chrome_palette(*this)));
}

void BrowserWindow::window_control_buttons_changed()
{
    // A menu bar measures its corner widgets only when they are set, shown or hidden.
    if (m_menu_bar_window_controls) {
        for (auto corner : { Qt::TopLeftCorner, Qt::TopRightCorner })
            menuBar()->setCornerWidget(menuBar()->cornerWidget(corner), corner);
    }
    m_tabs_container->window_control_buttons_changed();
}

void BrowserWindow::update_window_decoration_state()
{
    clear_resize_cursor();

    auto should_be_frameless = uses_client_side_decorations();
    auto is_frameless = windowFlags().testFlag(Qt::FramelessWindowHint);

    if (is_frameless != should_be_frameless) {
        auto was_visible = isVisible();
        auto was_fullscreen = isFullScreen();
        auto was_maximized = isMaximized();

        setWindowFlag(Qt::FramelessWindowHint, should_be_frameless);

        if (was_visible) {
            if (was_fullscreen)
                showFullScreen();
            else if (was_maximized)
                showMaximized();
            else
                show();
        }
    }

    update_menu_bar_visibility();
    update_window_border();
}

void BrowserWindow::toggle_window_maximized()
{
    if (isMaximized())
        showNormal();
    else
        showMaximized();
    update_menu_bar_window_control_icons();
}

bool BrowserWindow::start_window_move()
{
    auto* handle = windowHandle();
    if (!handle)
        return false;
#if defined(AK_OS_MACOS)
    if (start_appkit_window_drag(*this))
        return true;
#endif
    return handle->startSystemMove();
}

void BrowserWindow::set_always_on_top(bool always_on_top)
{
    auto flags = windowFlags();
    flags.setFlag(Qt::WindowStaysOnTopHint, always_on_top);

    // NB: setWindowFlags() hides the window, so update the flags of the existing native window instead.
    overrideWindowFlags(flags);
    if (auto* handle = windowHandle())
        handle->setFlags(flags);
}

void BrowserWindow::tab_audio_state_changed(int index)
{
    if (index < 0)
        return;
    update_tab_audio_button(*m_tabs_container->tab(index));
}

// The tab is shown playing audio, muted or not, while the view shows it playing audio. A muted tab keeps its button, as
// that is the only way to unmute it.
void BrowserWindow::update_tab_audio_button(Tab& tab)
{
    auto index = tab_index(&tab);
    auto* tab_bar = m_tabs_container->tab_bar();
    auto shows_playing_audio = tab.is_loaded() && tab.view().tab_indicator_visible(WebView::TabIndicator::PlayingAudio);

    auto* button = tab_bar->tab_audio_button(index);
    if (!tab.is_loaded() || (!shows_playing_audio && tab.view().page_mute_state() == Web::HTML::MuteState::Unmuted)) {
        if (button) {
            tab_bar->set_tab_audio_button(index, nullptr);
            m_tabs_container->update_tab_button_visibility();
        }
        return;
    }

    if (!button) {
        button = new TabBarButton(icon_for_page_mute_state(tab), TabBarButton::Role::Audio);
        button->setObjectName("LadybirdAudioState");
        connect(button, &QPushButton::clicked, this, [&tab]() {
            tab.view().toggle_page_mute_state();
        });
        tab_bar->set_tab_audio_button(index, button);
        m_tabs_container->update_tab_button_visibility();
    }
    button->setIcon(icon_for_page_mute_state(tab));
    button->setToolTip(tool_tip_for_page_mute_state(tab));
}

QIcon BrowserWindow::icon_for_page_mute_state(Tab& tab) const
{
    switch (tab.view().page_mute_state()) {
    case Web::HTML::MuteState::Muted:
        return create_chrome_icon(ChromeIcon::VolumeMuted, Theme::chrome_palette(*this));
    case Web::HTML::MuteState::Unmuted:
        return create_chrome_icon(ChromeIcon::Volume, Theme::chrome_palette(*this));
    }

    VERIFY_NOT_REACHED();
}

QString BrowserWindow::tool_tip_for_page_mute_state(Tab& tab) const
{
    switch (tab.view().page_mute_state()) {
    case Web::HTML::MuteState::Muted:
        return "Unmute tab";
    case Web::HTML::MuteState::Unmuted:
        return "Mute tab";
    }

    VERIFY_NOT_REACHED();
}

void BrowserWindow::show_all_tabs()
{
    m_tabs_container->show_all_tabs();
}

void BrowserWindow::move_focus_between_chrome_and_page()
{
    if (!m_current_tab)
        return;
    // Keep the focus order stable when moving through a split changes the current tab.
    struct FocusRegion {
        Tab* tab;
        QWidget* widget;
        InspectorHost* inspector;
    };
    Vector<FocusRegion, 5> regions;
    regions.append({ nullptr, nullptr, nullptr });

    auto const* pair = m_tabs_container->split_pair_of(m_current_tab);
    auto showing_split = pair && m_tabs_container->page_area().shows_side_by_side();
    auto append_regions = [&](Tab& tab) {
        regions.append({ &tab, &tab.view(), nullptr });
        if (auto* inspector = tab.inspector_host(); tab.has_open_inspector() && (!showing_split || inspector->dock_mode() != InspectorHost::DockMode::Window))
            regions.append({ &tab, inspector->inspector_view(), inspector });
    };
    if (showing_split) {
        append_regions(*pair->start);
        append_regions(*pair->end);
    } else {
        append_regions(*m_current_tab);
    }

    size_t current_region = 0;
    auto* focused = QApplication::focusWidget();
    for (size_t i = 1; i < regions.size(); ++i) {
        auto* widget = regions[i].widget;
        if (focused && (widget == focused || widget->isAncestorOf(focused))) {
            current_region = i;
            break;
        }
    }

    auto backward = QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
    auto const& next = regions[(current_region + (backward ? regions.size() - 1 : 1)) % regions.size()];
    if (!next.tab) {
        m_current_tab->focus_location_editor();
        return;
    }
    if (next.tab != m_current_tab) {
        // Select the side without restoring its parked address edit before moving to the page or Inspector.
        m_is_switching_split_view_side = true;
        m_tabs_container->set_current_tab(next.tab);
        m_is_switching_split_view_side = false;
#if defined(AK_OS_MACOS)
        make_appkit_window_first_responder(*next.widget);
#endif
    }
    if (next.inspector)
        next.inspector->focus_inspector();
    else
        next.widget->setFocus(Qt::ShortcutFocusReason);
}

void BrowserWindow::open_next_tab()
{
    if (m_tabs_container->count() <= 1)
        return;

    auto next_index = m_tabs_container->current_index() + 1;
    if (next_index >= m_tabs_container->count())
        next_index = 0;
    m_tabs_container->set_current_index(next_index);
}

void BrowserWindow::open_previous_tab()
{
    if (m_tabs_container->count() <= 1)
        return;

    auto next_index = m_tabs_container->current_index() - 1;
    if (next_index < 0)
        next_index = m_tabs_container->count() - 1;
    m_tabs_container->set_current_index(next_index);
}

void BrowserWindow::show_find_in_page()
{
    if (!m_current_tab)
        return;

    m_current_tab->show_find_in_page();
}

void BrowserWindow::set_window_rect(Optional<Web::DevicePixels> x, Optional<Web::DevicePixels> y, Optional<Web::DevicePixels> width, Optional<Web::DevicePixels> height)
{
    x = x.value_or(0);
    y = y.value_or(0);
    if (!width.has_value() || width.value() == 0)
        width = 800;
    if (!height.has_value() || height.value() == 0)
        height = 600;

    setGeometry(x.value().value(), y.value().value(), width.value().value(), height.value().value());
}

QRect BrowserWindow::rect_fitted_into(QRect rect, QRect const& bounds)
{
    rect.setSize(rect.size().boundedTo(bounds.size()));
    rect.moveLeft(clamp(rect.left(), bounds.left(), bounds.right() - rect.width() + 1));
    rect.moveTop(clamp(rect.top(), bounds.top(), bounds.bottom() - rect.height() + 1));
    return rect;
}

void BrowserWindow::place_popup_window(Web::HTML::WebViewHints const& hints, QScreen const& opener_screen)
{
    // NB: The window must be shown, as Qt does not lay out a hidden window, so the size of the tab bar and toolbar is not
    //     known before that.
    VERIFY(isVisible());

    // A page asks for the position of the window's frame, as that is the position it sees.
    auto position = pos();
    if (hints.screen_x.has_value())
        position.setX(hints.screen_x->value());
    if (hints.screen_y.has_value())
        position.setY(hints.screen_y->value());

    // NB: A Wayland compositor decides where a window goes and does not tell where that is. The window is then taken to
    //     be on the screen of the window it was opened from.
    static bool const is_wayland = QGuiApplication::platformName().startsWith(QStringLiteral("wayland"));
    auto const* target_screen = is_wayland ? nullptr : QGuiApplication::screenAt(position);
    if (!target_screen)
        target_screen = &opener_screen;
    auto available_geometry = target_screen->availableGeometry();

    // A page asks for the size of its viewport, so the window is larger than that by the size of what is around the
    // viewport. A size of 0 leaves the size of the window as it is.
    auto size_around_viewport = size() - view().size();
    auto frame_size = frameGeometry().size() - size();
    auto window_size = size();
    if (hints.width.has_value() && hints.width->value() > 0)
        window_size.setWidth(min(hints.width->value(), available_geometry.width()) + size_around_viewport.width());
    if (hints.height.has_value() && hints.height->value() > 0)
        window_size.setHeight(min(hints.height->value(), available_geometry.height()) + size_around_viewport.height());
    resize(window_size.boundedTo(available_geometry.size() - frame_size));

    move(rect_fitted_into({ position, frameGeometry().size() }, available_geometry).topLeft());
}

void BrowserWindow::enter_fullscreen()
{
    m_tabs_container->set_tab_bar_visible(false);

    // The window comes back in the state it had: A window the user already made full screen stays so after the page
    // leaves full screen, and a maximized one is maximized again.
    m_window_was_fullscreen_before_page = isFullScreen();
    m_window_was_maximized_before_page = isMaximized();
    setWindowState(windowState() | Qt::WindowFullScreen);

    m_tabs_container->update_bookmarks_bar_visibility();
}

void BrowserWindow::exit_fullscreen()
{
    if (!current_tab())
        return;

    m_tabs_container->set_tab_bar_visible(true);

    // A full-screen window is no longer maximized, so it has to ask to be maximized again. On macOS, the window is
    // zoomed again as it leaves full screen, and asking for the normal state would then unzoom it.
    if (!m_window_was_fullscreen_before_page) {
        auto state = windowState() & ~Qt::WindowFullScreen;
        if (m_window_was_maximized_before_page)
            state |= Qt::WindowMaximized;
        setWindowState(state);
    }

    m_tabs_container->update_bookmarks_bar_visibility();
}

bool BrowserWindow::event(QEvent* event)
{
#if defined(AK_OS_MACOS)
    // NB: Qt sends the show event before the native window appears, so it never shows with its controls unmoved.
    if (event->type() == QEvent::Show) {
        hide_appkit_window_title(*this);
        offset_appkit_window_controls(*this, NATIVE_WINDOW_CONTROL_X_OFFSET, NATIVE_WINDOW_CONTROL_Y_OFFSET);
    }
    // NB: Qt sends this right after it sets the native title, which also puts the controls back in their default place.
    if (event->type() == QEvent::WindowTitleChange)
        reapply_appkit_window_control_offsets(*this);
    if (event->type() == QEvent::PlatformSurface) {
        auto* platform_surface_event = static_cast<QPlatformSurfaceEvent*>(event);
        if (platform_surface_event->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
            QTimer::singleShot(0, this, [this] {
                hide_appkit_window_title(*this);
                offset_appkit_window_controls(*this, NATIVE_WINDOW_CONTROL_X_OFFSET, NATIVE_WINDOW_CONTROL_Y_OFFSET);
            });
        }
    }
#endif

    if (event->type() == QEvent::WindowActivate) {
        Application::the().set_active_window(*this);
        Application::the().report_active_view();
        // A quit raises and closes windows in its own order, so the restore order keeps how they were used before it.
        if (!Application::the().is_quit_in_progress())
            report_activation_to_session_store();
        QTimer::singleShot(0, this, [this] {
            refresh_resize_cursor_at_current_position(true);
        });
        QTimer::singleShot(50, this, [this] {
            refresh_resize_cursor_at_current_position(true);
        });
    } else if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::Hide) {
        clear_resize_cursor();
    }

    // NB: The pages follow whether the window shows them, which a spontaneous hide, such as minimizing, changes without
    //     the window being hidden.
    if (event->type() == QEvent::Hide || event->type() == QEvent::Show) {
        m_window_spontaneously_hidden = event->type() == QEvent::Hide && event->spontaneous();
        QTimer::singleShot(0, this, [this] { update_page_visibility(); });
    }

    return QMainWindow::event(event);
}

bool BrowserWindow::eventFilter(QObject* object, QEvent* event)
{
    // A press in the other side of a shown pair focuses that side before the press reaches its page, so the toolbar
    // already describes the page the press acts on.
    // NB: Qt moves the focus to the pressed widget before the widget, or any filter of the application's, sees the press,
    //     which would end an address being edited in the side the press leaves before that side could keep it. So the
    //     side is focused as the press reaches the window, before Qt finds the widget under it.
    if (auto* qwindow = qobject_cast<QWindow*>(object); qwindow && event->type() == QEvent::MouseButtonPress) {
        auto* top_level = qwindow;
        while (top_level->parent())
            top_level = top_level->parent();
        if (top_level == windowHandle() && m_tabs_container) {
            auto global_position = static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
            if (auto* pressed = QApplication::widgetAt(global_position); pressed && pressed->window() == this) {
                if (auto* tab = tab_containing(*pressed); tab && tab != m_current_tab && m_tabs_container->page_area().is_displayed(tab)) {
                    m_is_switching_split_view_side = true;
                    m_tabs_container->set_current_tab(tab);
                    m_is_switching_split_view_side = false;
                    // NB: A press that gives no focus, such as on a button that takes none or with a button that
                    //     doesn't focus, leaves the keyboard where it was. It follows the side once the press is done.
                    QTimer::singleShot(0, this, [this, tab = QPointer<Tab>(tab)] {
                        auto* focus = focusWidget();
                        if (tab && tab == m_current_tab && tab->is_loaded() && !(focus && tab->isAncestorOf(focus)))
                            focus_widget_for_tab(*tab).setFocus(Qt::OtherFocusReason);
                    });
                }
            }
        }
        return QMainWindow::eventFilter(object, event);
    }

    auto* widget = as_if<QWidget>(object);
    if (!widget || widget->window() != this)
        return QMainWindow::eventFilter(object, event);

    // A keyboard move into the other side of a shown pair focuses that side too.
    // NB: The page's own focus moves, such as a script's, don't count. They never take the focus from the other side.
    if (event->type() == QEvent::FocusIn && (static_cast<QFocusEvent*>(event)->reason() == Qt::TabFocusReason || static_cast<QFocusEvent*>(event)->reason() == Qt::BacktabFocusReason)) {
        if (auto* tab = tab_containing(*widget); tab && tab != m_current_tab && m_tabs_container->page_area().is_displayed(tab)) {
            m_is_switching_split_view_side = true;
            m_tabs_container->set_current_tab(tab);
            m_is_switching_split_view_side = false;
        }
    }
    if (!has_chrome_in_titlebar())
        return QMainWindow::eventFilter(object, event);

    // A double click whose first click landed on another widget, such as the sidebar's toggle, which then moved away
    // from under the pointer, is no double click on what is under the pointer now. On the empty chrome, it does not
    // toggle whether the window is maximized. Other widgets still get it, as it is their only event for that click.
    // NB: Widgets get the second click of a double click only as a double click, not as a press. An event that a
    //     widget ignores goes on to its parent, and is seen here again with the same timestamp. Only the widget it
    //     first went to counts.
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
        auto* mouse_event = static_cast<QMouseEvent*>(event);
        if (mouse_event->button() == Qt::LeftButton) {
            if (event->type() == QEvent::MouseButtonPress && mouse_event->timestamp() != m_last_left_press_timestamp) {
                m_last_left_press_widget = widget;
                m_last_left_press_timestamp = mouse_event->timestamp();
            } else if (event->type() == QEvent::MouseButtonDblClick && mouse_event->timestamp() != m_last_double_click_timestamp) {
                m_last_double_click_timestamp = mouse_event->timestamp();
                m_double_click_started_elsewhere = m_last_left_press_widget != widget;
                m_last_left_press_widget = widget;
                m_last_left_press_timestamp = mouse_event->timestamp();
            }
        }
    }

    if (event->type() == QEvent::ContextMenu) {
        if (widget->contextMenuPolicy() == Qt::PreventContextMenu)
            return QMainWindow::eventFilter(object, event);

        auto* context_menu_event = static_cast<QContextMenuEvent*>(event);
        auto position = context_menu_event->pos();
        auto is_empty_menu_bar_area = widget == menuBar() && menuBar()->actionAt(position) == nullptr;
        if (!is_empty_window_drag_region(*widget, position) && !is_empty_menu_bar_area)
            return QMainWindow::eventFilter(object, event);

        show_window_context_menu(context_menu_event->globalPos());
        return true;
    }

    auto is_button = qobject_cast<QAbstractButton*>(object) != nullptr;

    // The window controls run to the window's edge. While the window can be resized, that edge still resizes it.
    if (is_button && uses_client_side_decorations() && !isMaximized() && !isFullScreen()) {
        auto is_press = event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick;
        auto is_mouse_event = is_press || event->type() == QEvent::MouseMove;
        auto position = is_mouse_event ? widget->mapTo(this, static_cast<QMouseEvent*>(event)->position().toPoint()) : mapFromGlobal(QCursor::pos());
        if (auto edges = resize_edges_for_position(position); edges & (Qt::LeftEdge | Qt::RightEdge)) {
            // NB: Even if the resize does not start, a press here must not reach the button and close the window.
            if (is_press) {
                auto* handle = windowHandle();
                if (handle && event->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton)
                    handle->startSystemResize(edges);
                return true;
            }
            is_button = false;
        }
    }

    if (is_button && (event->type() == QEvent::Enter || event->type() == QEvent::MouseMove || event->type() == QEvent::Leave)) {
        clear_resize_cursor();
    } else if (event->type() == QEvent::Enter) {
        update_resize_cursor(mapFromGlobal(QCursor::pos()));
    } else if (event->type() == QEvent::MouseMove) {
        auto* mouse_event = static_cast<QMouseEvent*>(event);
        update_resize_cursor(widget->mapTo(this, mouse_event->position().toPoint()));
    } else if (event->type() == QEvent::Leave) {
        auto position = mapFromGlobal(QCursor::pos());
        if (rect().contains(position))
            update_resize_cursor(position);
        else
            clear_resize_cursor();
    } else if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseButtonDblClick) {
        return QMainWindow::eventFilter(object, event);
    }

    if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseButtonDblClick)
        return QMainWindow::eventFilter(object, event);

    if (is_button)
        return QMainWindow::eventFilter(object, event);

    auto* mouse_event = static_cast<QMouseEvent*>(event);
    if (mouse_event->button() != Qt::LeftButton)
        return QMainWindow::eventFilter(object, event);

    auto position = widget->mapTo(this, mouse_event->position().toPoint());
    auto edges = uses_client_side_decorations() ? resize_edges_for_position(position) : Qt::Edges {};
    if (event->type() == QEvent::MouseButtonPress && !isMaximized() && !isFullScreen()) {
        if (edges != Qt::Edges {}) {
            auto* handle = windowHandle();
            if (handle && handle->startSystemResize(edges))
                return true;
        }
    }

    if (is_empty_window_drag_region(*widget, mouse_event->position().toPoint()) && !isFullScreen()) {
        if (event->type() == QEvent::MouseButtonDblClick) {
            if (!m_double_click_started_elsewhere)
                toggle_window_maximized();
            return true;
        }

        if (start_window_move())
            return true;
    }

    if (isFullScreen() || widget != menuBar() || menuBar()->actionAt(mouse_event->position().toPoint()) != nullptr)
        return QMainWindow::eventFilter(object, event);

    if (event->type() == QEvent::MouseButtonDblClick) {
        if (!m_double_click_started_elsewhere)
            toggle_window_maximized();
        return true;
    }

    if (start_window_move())
        return true;

    return QMainWindow::eventFilter(object, event);
}

Qt::Edges BrowserWindow::resize_edges_for_position(QPoint const& position) const
{
    Qt::Edges edges;
    auto in_left_resize_edge = position.x() <= WINDOW_RESIZE_BORDER_WIDTH;
    auto in_right_resize_edge = position.x() >= width() - WINDOW_RESIZE_BORDER_WIDTH;
    auto in_top_resize_edge = position.y() <= WINDOW_RESIZE_BORDER_WIDTH;
    auto in_bottom_resize_edge = position.y() >= height() - WINDOW_RESIZE_BORDER_WIDTH;
    auto in_left_resize_corner = position.x() <= WINDOW_RESIZE_CORNER_WIDTH;
    auto in_right_resize_corner = position.x() >= width() - WINDOW_RESIZE_CORNER_WIDTH;
    auto in_top_resize_corner = position.y() <= WINDOW_RESIZE_CORNER_WIDTH;
    auto in_bottom_resize_corner = position.y() >= height() - WINDOW_RESIZE_CORNER_WIDTH;

    if (in_left_resize_edge || (in_left_resize_corner && (in_top_resize_corner || in_bottom_resize_corner)))
        edges |= Qt::LeftEdge;
    if (in_right_resize_edge || (in_right_resize_corner && (in_top_resize_corner || in_bottom_resize_corner)))
        edges |= Qt::RightEdge;
    if (in_top_resize_edge || (in_top_resize_corner && (in_left_resize_corner || in_right_resize_corner)))
        edges |= Qt::TopEdge;
    if (in_bottom_resize_edge || (in_bottom_resize_corner && (in_left_resize_corner || in_right_resize_corner)))
        edges |= Qt::BottomEdge;

    return edges;
}

Optional<Qt::CursorShape> BrowserWindow::resize_cursor_for_edges(Qt::Edges edges) const
{
    if (edges == Qt::Edges {})
        return {};

    if ((edges & Qt::TopEdge && edges & Qt::LeftEdge) || (edges & Qt::BottomEdge && edges & Qt::RightEdge))
        return Qt::SizeFDiagCursor;
    if ((edges & Qt::TopEdge && edges & Qt::RightEdge) || (edges & Qt::BottomEdge && edges & Qt::LeftEdge))
        return Qt::SizeBDiagCursor;
    if (edges & Qt::LeftEdge || edges & Qt::RightEdge)
        return Qt::SizeHorCursor;
    if (edges & Qt::TopEdge || edges & Qt::BottomEdge)
        return Qt::SizeVerCursor;

    return {};
}

void BrowserWindow::update_resize_cursor(QPoint const& position)
{
    if (!uses_client_side_decorations() || isMaximized() || isFullScreen() || !rect().contains(position)) {
        clear_resize_cursor();
        return;
    }

    auto cursor_shape = resize_cursor_for_edges(resize_edges_for_position(position));
    if (!cursor_shape.has_value()) {
        clear_resize_cursor();
        return;
    }

    if (m_resize_cursor_active)
        QApplication::changeOverrideCursor(*cursor_shape);
    else {
        QApplication::setOverrideCursor(*cursor_shape);
        m_resize_cursor_active = true;
    }
}

void BrowserWindow::refresh_resize_cursor_at_current_position(bool force_reapply)
{
    auto position = mapFromGlobal(QCursor::pos());
    auto* child = childAt(position);
    for (auto* object = child; object; object = qobject_cast<QWidget*>(object->parent())) {
        if (qobject_cast<QAbstractButton*>(object)) {
            clear_resize_cursor();
            return;
        }
    }

    if (force_reapply && m_resize_cursor_active) {
        QApplication::restoreOverrideCursor();
        m_resize_cursor_active = false;
    }

    update_resize_cursor(position);
}

void BrowserWindow::clear_resize_cursor()
{
    if (!m_resize_cursor_active)
        return;

    QApplication::restoreOverrideCursor();
    m_resize_cursor_active = false;
}

void BrowserWindow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    update_window_border();

    for_each_tab([&](auto& tab) {
        tab.view().set_window_size({ width(), height() });
    });

    report_session_window_geometry();

    // NB: The page takes its new size once the window's layout has run, so the readout waits for that.
    if (event->oldSize().isValid() && event->oldSize() != event->size() && !m_viewport_readout_update_pending && Application::settings().nerd_mode()) {
        m_viewport_readout_update_pending = true;
        QTimer::singleShot(0, this, [this] { update_viewport_readout(); });
    }
}

static constexpr int VIEWPORT_READOUT_INSET = 12;
static constexpr int VIEWPORT_READOUT_FADE_DELAY_MS = 600;

void BrowserWindow::update_viewport_readout()
{
    m_viewport_readout_update_pending = false;
    auto hide_readout = [this] {
        if (m_viewport_readout)
            m_viewport_readout->hide_now();
    };
    if (!Application::settings().nerd_mode() || !isVisible() || isMinimized() || !m_current_tab || !m_current_tab->is_loaded()) {
        hide_readout();
        return;
    }
    auto& view = m_current_tab->view();
    if (!view.isVisible() || view.width() <= 0 || view.height() <= 0) {
        hide_readout();
        return;
    }

    auto ratio = view.device_pixel_ratio();
    NerdViewportReadout readout;
    readout.css_size = nerd_css_size({ view.width(), view.height() }, view.zoom_level());
    readout.device_size = { static_cast<int>(view.width() * ratio + 0.5), static_cast<int>(view.height() * ratio + 0.5) };
    readout.device_pixel_ratio = ratio;
    if (m_screen_observer) {
        readout.refresh_rate = m_screen_observer->refresh_rate();
        readout.shows_high_dynamic_range = m_screen_observer->screen_shows_high_dynamic_range();
    }

    if (!m_viewport_readout)
        m_viewport_readout = new NerdOverlayPill(*this);
    m_viewport_readout->show_text(qstring_from_ak_string(nerd_viewport_readout_text(readout)), view.mapToGlobal(QPoint(VIEWPORT_READOUT_INSET, VIEWPORT_READOUT_INSET)));
    m_viewport_readout->fade_out_after(VIEWPORT_READOUT_FADE_DELAY_MS);
}

void BrowserWindow::changeEvent(QEvent* event)
{
    // NB: The chrome's colors follow the color scheme as well as the palette, and a color scheme change can leave the
    //     palette as it was, so that only a ThemeChange arrives.
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::ThemeChange) {
        update_chrome_style();
        update_menu_bar_window_control_icons();
        update_tab_button_icons();
    } else if (event->type() == QEvent::WindowStateChange) {
        update_page_visibility();
        update_menu_bar_visibility();
        update_menu_bar_window_control_icons();
        m_tabs_container->update_window_button_icons();
        update_window_border();
        report_session_window_geometry();

        QWindowStateChangeEvent* stateChangeEvent = static_cast<QWindowStateChangeEvent*>(event);
        bool was_fullscreen = stateChangeEvent->oldState() & Qt::WindowFullScreen;
        bool is_fullscreen = windowState() & Qt::WindowFullScreen;

        if (is_fullscreen && !was_fullscreen) {
            m_fullscreen_mode->entered_fullscreen();
        } else if (!is_fullscreen && was_fullscreen) {
            // NB: A window that leaves full screen without the page asking, such as from the window's own controls,
            //     takes the page out of full screen too.
            m_fullscreen_mode->exit(FullscreenMode::ExitInitiatedBy::UI);
        }
    }
    QWidget::changeEvent(event);
}

void BrowserWindow::appearance_changed()
{
    SystemAppearance::the().apply_interface_theme(Application::settings().appearance().interface_theme);
    SystemAppearance::the().apply_color_theme(Application::settings().appearance().color_theme);
    update_menu_bar_visibility();

    m_tabs_container->update_bookmarks_bar_visibility();
    for_each_tab([](Tab& tab) {
        tab.view().update_palette();
    });
}

void BrowserWindow::config_variable_changed(WebView::ConfigVariableID variable)
{
    if (variable == WebView::ConfigVariableID::UseClientSideWindowDecorations)
        update_window_decoration_state();
}

bool BrowserWindow::should_draw_window_border() const
{
    return windowFlags().testFlag(Qt::FramelessWindowHint) && !isFullScreen() && !isMaximized();
}

void BrowserWindow::update_window_border()
{
    auto draw_border = should_draw_window_border();

    // The rectangular contents must fit inside the inner edge of the rounded outline. Child widgets paint after us,
    // and native page surfaces on Wayland are not clipped by the window mask.
    auto contents_inset = draw_border ? qCeil(WINDOW_CORNER_RADIUS - ((WINDOW_CORNER_RADIUS - 1) / AK::sqrt(2.0))) : 0;
    setContentsMargins(contents_inset, contents_inset, contents_inset, contents_inset);

    if (draw_border) {
        QPainterPath outline;
        outline.addRoundedRect(QRectF(rect()), WINDOW_CORNER_RADIUS, WINDOW_CORNER_RADIUS);
        setMask(QRegion(outline.toFillPolygon().toPolygon()));
    } else {
        clearMask();
    }

    update();
}

void BrowserWindow::paintEvent(QPaintEvent* event)
{
    QMainWindow::paintEvent(event);

    QPainter painter(this);
    if (!should_draw_window_border()) {
#if !defined(AK_OS_MACOS)
        painter.fillRect(rect(), palette().window());
#endif
        return;
    }

    if (testAttribute(Qt::WA_OpaquePaintEvent))
        painter.fillRect(rect(), palette().window());
    painter.setRenderHint(QPainter::Antialiasing);

    auto color = ChromeStyle::chrome_window_outline(Theme::chrome_palette(*this));
    painter.setPen(QPen(color, 1));
    painter.setBrush(palette().window());
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), WINDOW_CORNER_RADIUS - 0.5, WINDOW_CORNER_RADIUS - 0.5);
}

void BrowserWindow::moveEvent(QMoveEvent* event)
{
    QWidget::moveEvent(event);

    for_each_tab([&](auto& tab) {
        tab.view().set_window_position({ x(), y() });
    });

    report_session_window_geometry();
}

void BrowserWindow::wheelEvent(QWheelEvent* event)
{
    if (!m_current_tab)
        return;

    if (wheel_event_scrolls_continuously(*event))
        return;

    if ((event->modifiers() & Qt::ControlModifier) != 0) {
        if (event->angleDelta().y() > 0)
            m_current_tab->view().zoom_in();
        else if (event->angleDelta().y() < 0)
            m_current_tab->view().zoom_out();
    }
}

void BrowserWindow::closeEvent(QCloseEvent* event)
{
    if (!m_window_close_approved) {
        if (m_window_close_coordinator.is_running()) {
            event->ignore();
            return;
        }

        if (RemoteDownloads::the().has_active_downloads()) {
            if (visible_browser_window_count() <= 1) {
                if (!Application::the().confirm_stop_active_downloads(this)) {
                    event->ignore();
                    return;
                }
            }
        }

        begin_window_close_preflight();
        event->ignore();
        return;
    }

    if (m_is_private == WebView::IsPrivate::No)
        HubConnection::the().async_extension_window_closed(extension_window_id());
    Vector<Function<void()>> close_requests;
    for_each_tab([&](auto& tab) {
        close_requests.append(tab.prepare_for_window_close());
    });
    for (auto& close_request : close_requests)
        close_request();

    clear_resize_cursor();

    auto active_tab_index = m_window_close_active_tab_index.value_or(static_cast<i64>(max(m_tabs_container->current_index(), 0)));

    if (m_is_private == WebView::IsPrivate::No) {
        if (m_is_popup_window == IsPopupWindow::No) {
            Application::settings().set_window_settings({
                .position = Gfx::IntPoint { pos().x(), pos().y() },
                .size = Gfx::IntSize { width(), height() },
                .maximized = isMaximized(),
            });
        }
    }

    QObject::deleteLater();

    QMainWindow::closeEvent(event);

    if (event->isAccepted() && m_session_window_id.has_value()) {
        SessionStore::WindowClosing closing {
            .window_id = *m_session_window_id,
            .active_tab_index = active_tab_index,
            .closed_at = UnixDateTime::now(),
        };
        if (auto result = session().window_closing(AK::move(closing)); result.is_error())
            dbgln("Unable to record the closing window in the session store: {}", result.error());
        Application::the().update_reopen_recently_closed_actions();
    }
}

void BrowserWindow::request_close_preflight(Function<void(bool approved)> on_complete)
{
    if (m_window_close_approved) {
        on_complete(true);
        return;
    }

    // A close the user already started on this window gives way to the caller's check, which asks every page again.
    if (m_window_close_coordinator.is_running())
        cancel_window_close_preflight();

    begin_window_close_preflight(AK::move(on_complete));
}

void BrowserWindow::raise_for_close_prompt()
{
    // Only an application-wide check carries a completion; a close the user started on this window is already in front.
    if (!m_window_close_coordinator.is_running() || !m_window_close_preflight_on_complete)
        return;

    // A page's beforeunload prompt shows inside this window, which may sit behind other windows or in the Dock while a
    // close check asks it, so the window comes to the front first, where the user can see the prompt.
    bring_to_front();
}

void BrowserWindow::bring_to_front()
{
    if (isMinimized())
        setWindowState(windowState() & ~Qt::WindowMinimized);
    raise();
    activateWindow();
}

Tab* BrowserWindow::tab_for_view(RemoteView const& view) const
{
    for (int index = 0; index < m_tabs_container->count(); ++index) {
        // A restored tab that hasn't loaded yet has no view, so it can't be the tab of this one.
        auto* tab = m_tabs_container->tab(index);
        if (tab && tab->is_loaded() && &tab->view() == &view)
            return tab;
    }
    return nullptr;
}

void BrowserWindow::report_activation_to_session_store()
{
    if (m_session_window_id.has_value())
        session().window_activated(*m_session_window_id);
}

void BrowserWindow::report_session_window_geometry()
{
    if (!m_session_window_id.has_value())
        return;

    // Entering full screen clears the maximized state, and the window then fills the screen — so the last report from
    // before it, with its normal rect and maximized flag, stands as the window's saved geometry.
    if (isFullScreen())
        return;

    // A maximized window keeps the geometry it had before, for when it's restored.
    auto rect = isMaximized() ? normalGeometry() : geometry();
    SessionWindowGeometry window_geometry {
        .x = rect.x(),
        .y = rect.y(),
        .width = rect.width(),
        .height = rect.height(),
        .maximized = isMaximized(),
    };
    session().window_geometry_changed(*m_session_window_id, window_geometry);
}

void BrowserWindow::begin_window_close_preflight(Function<void(bool approved)> on_complete)
{
    m_window_close_active_tab_index = static_cast<i64>(max(m_tabs_container->current_index(), 0));
    m_window_close_original_active_tab = m_current_tab;
    m_window_close_current_preflight_tab = nullptr;
    m_window_close_approved_tabs.clear();

    Vector<QPointer<Tab>> tabs;
    if (m_current_tab)
        tabs.append(m_current_tab);
    for_each_tab([&](auto& tab) {
        if (&tab != m_current_tab)
            tabs.append(&tab);
    });

    Vector<WindowCloseCoordinator::Preflight> preflights;
    preflights.ensure_capacity(tabs.size());
    for (auto tab : tabs) {
        preflights.append([this, tab](Function<void(bool)> on_complete) mutable {
            if (!tab) {
                on_complete(true);
                return;
            }

            auto index = tab_index(tab);
            if (index < 0) {
                on_complete(true);
                return;
            }

            activate_tab(index);
            m_window_close_current_preflight_tab = tab;
            auto weak_this = QPointer<BrowserWindow>(this);
            tab->request_window_close_preflight([weak_this, tab, on_complete = AK::move(on_complete)](bool approved) mutable {
                // NB: The coordinator that would take this answer went away with the window.
                if (!weak_this)
                    return;
                if (weak_this->m_window_close_current_preflight_tab == tab)
                    weak_this->m_window_close_current_preflight_tab = nullptr;
                if (approved && tab && !weak_this->m_window_close_approved_tabs.contains([&](auto const& approved_tab) { return approved_tab == tab; }))
                    weak_this->m_window_close_approved_tabs.append(tab);
                on_complete(approved);
            });
        });
    }

    // With a completion, approval only marks the window as approved (so that a later close() goes straight through),
    // and the caller decides when to close it.
    m_window_close_preflight_on_complete = AK::move(on_complete);

    auto weak_this = QPointer<BrowserWindow>(this);
    m_window_close_coordinator.start(
        AK::move(preflights),
        [weak_this] {
            if (!weak_this)
                return;
            weak_this->m_window_close_approved = true;
            if (auto on_complete = AK::move(weak_this->m_window_close_preflight_on_complete)) {
                // The window stays open until the caller closes it, so it goes back to the tab it showed before the
                // check, which the session store then keeps as its active tab.
                if (auto* original_tab = weak_this->m_window_close_original_active_tab.data()) {
                    auto index = weak_this->tab_index(original_tab);
                    if (index >= 0)
                        weak_this->activate_tab(index);
                }
                on_complete(true);
                return;
            }
            QTimer::singleShot(0, weak_this, [weak_this] {
                if (weak_this && weak_this->m_window_close_approved)
                    weak_this->close();
            });
        },
        [weak_this] {
            if (!weak_this)
                return;
            if (auto* original_tab = weak_this->m_window_close_original_active_tab.data()) {
                auto index = weak_this->tab_index(original_tab);
                if (index >= 0)
                    weak_this->activate_tab(index);
            }
            weak_this->m_window_close_active_tab_index.clear();
            weak_this->m_window_close_original_active_tab = nullptr;
            weak_this->m_window_close_current_preflight_tab = nullptr;
            weak_this->m_window_close_approved_tabs.clear();
            weak_this->for_each_tab([](auto& tab) {
                tab.cancel_window_close_preflight();
            });
            if (auto on_complete = AK::move(weak_this->m_window_close_preflight_on_complete))
                on_complete(false);
        });
}

void BrowserWindow::cancel_window_close_preflight()
{
    if (m_window_close_coordinator.is_running()) {
        m_window_close_coordinator.cancel();
        return;
    }

    if (!m_window_close_approved)
        return;

    if (auto* original_tab = m_window_close_original_active_tab.data()) {
        auto index = tab_index(original_tab);
        if (index >= 0)
            activate_tab(index);
    }
    m_window_close_approved = false;
    m_window_close_active_tab_index.clear();
    m_window_close_original_active_tab = nullptr;
    m_window_close_current_preflight_tab = nullptr;
    m_window_close_approved_tabs.clear();
    for_each_tab([](auto& tab) {
        tab.cancel_window_close_preflight();
    });
}

void BrowserWindow::on_tab_navigated_by_user(Tab& tab)
{
    // The user is moving on from the page that the background tabs were opened from.
    if (&tab == m_current_tab)
        m_background_tabs_from_current_tab.clear();
}

void BrowserWindow::on_tab_load_start(Tab& tab)
{
    if (!m_window_close_coordinator.is_running() && !m_window_close_approved)
        return;

    if (m_window_close_current_preflight_tab == &tab || m_window_close_approved_tabs.contains([&](auto const& approved_tab) { return approved_tab == &tab; }))
        cancel_window_close_preflight();
}


Tab* BrowserWindow::tab_containing(QWidget const& widget) const
{
    for (auto const* ancestor = &widget; ancestor && ancestor != this; ancestor = ancestor->parentWidget()) {
        if (auto* tab = qobject_cast<Tab*>(const_cast<QWidget*>(ancestor)); tab && m_tabs_container->index_of(tab) >= 0)
            return tab;
    }
    return nullptr;
}

bool BrowserWindow::window_shows_pages() const
{
    return isVisible() && !isMinimized() && !m_window_spontaneously_hidden;
}

// A page is visible while it is on display in a window that shows: the current tab, and the other side of a shown pair.
// Deactivating the window leaves its pages visible.
void BrowserWindow::update_page_visibility()
{
    if (!m_tabs_container)
        return;
    auto displayed = m_tabs_container->page_area().displayed_tabs();
    auto shows_pages = window_shows_pages();
    for (int i = 0; i < m_tabs_container->count(); ++i) {
        auto* tab = m_tabs_container->tab(i);
        if (!tab || !tab->is_loaded())
            continue;
        auto is_visible = shows_pages && displayed.contains_slow(tab);
        tab->view().set_system_visibility_state(is_visible ? Web::HTML::VisibilityState::Visible : Web::HTML::VisibilityState::Hidden);
        // NB: A page that comes on display has no news the person hasn't seen.
        if (is_visible)
            tab->clear_attention();
    }
}

QString BrowserWindow::split_view_unavailable_reason(Tab& tab) const
{
    if (tab.is_pinned() || (m_current_tab && m_current_tab->is_pinned()))
        return QStringLiteral("Unpin the tab to use split view");
    return {};
}

QString BrowserWindow::new_split_view_unavailable_reason() const
{
    if (!m_current_tab)
        return QStringLiteral("There is no tab to open a split view beside");
    if (auto reason = split_view_unavailable_reason(*m_current_tab); !reason.isEmpty())
        return reason;
    if (m_tabs_container->page_area().width() < SplitView::side_by_side_threshold())
        return QStringLiteral("The window is too narrow for split view");
    return {};
}

// The current tab and the other tab come together as a pair at the current tab's place, the current tab on the start
// side, and the other tab is selected.
void BrowserWindow::pair_with_current_tab(Tab& end_side)
{
    if (m_current_tab)
        pair_tabs(*m_current_tab, end_side, end_side);
}

// The two tabs come together as a pair at the start tab's place. A tab either was paired with goes on as a tab of its
// own: the start tab's former partner right after the new pair, and the end tab's former partner where its pair was.
void BrowserWindow::pair_tabs(Tab& start_side, Tab& end_side, Tab& selected_side)
{
    QPointer<Tab> start = &start_side;
    QPointer<Tab> end = &end_side;
    QPointer<Tab> selected = &selected_side;
    if (start == end || tab_index(start) < 0 || tab_index(end) < 0 || start->is_pinned() || end->is_pinned())
        return;

    // Two tabs that already share a pair keep it as it is.
    if (auto const* pair = m_tabs_container->split_pair_of(start); pair && pair->contains(end)) {
        m_tabs_container->set_current_tab(selected);
        return;
    }

    {
        auto checks = m_tabs_container->defer_split_pair_checks();
        QPointer<Tab> start_partner;
        if (auto const* pair = m_tabs_container->split_pair_of(start)) {
            start_partner = pair->partner_of(start);
            m_tabs_container->dissolve_split_pair(pair->id);
        }
        if (auto const* pair = m_tabs_container->split_pair_of(end))
            m_tabs_container->dissolve_split_pair(pair->id);

        auto* tab_bar = m_tabs_container->tab_bar();
        // The start tab takes the start of its former unit.
        if (start_partner && tab_index(start_partner) < tab_index(start))
            tab_bar->moveTab(tab_index(start), tab_index(start_partner));
        // The end tab joins it right after it.
        auto start_index = tab_index(start);
        auto end_index = tab_index(end);
        if (end_index > start_index)
            tab_bar->moveTab(end_index, start_index + 1);
        else
            tab_bar->moveTab(end_index, start_index);
        // The start tab's former partner follows the new pair.
        if (start_partner) {
            auto target = tab_index(end) + 1;
            auto partner_index = tab_index(start_partner);
            if (partner_index != target)
                tab_bar->moveTab(partner_index, partner_index > target ? target : target - 1);
        }
    }
    m_tabs_container->create_split_pair(*start, *end, 0.5f);
    if (!selected)
        return;
    m_tabs_container->set_current_tab(selected);
    if (selected->is_loaded())
        focus_widget_for_tab(*selected).setFocus();
}

void BrowserWindow::open_split_view_with(Tab& tab, Tab& other)
{
    if (&tab == &other || tab.is_pinned() || other.is_pinned() || tab_index(&tab) < 0 || tab_index(&other) < 0)
        return;
    pair_tabs(tab, other, other);
}

void BrowserWindow::populate_split_view_with_menu(QMenu& menu, Tab& tab)
{
    menu.clear();
    QPointer<Tab> anchor = &tab;
    auto const* pair = m_tabs_container->split_pair_of(&tab);
    auto metrics = QFontMetrics(menu.font());
    static constexpr int MAXIMUM_TITLE_WIDTH = 280;
    for (int i = 0; i < m_tabs_container->count(); ++i) {
        QPointer<Tab> other = m_tabs_container->tab(i);
        // NB: Pinned tabs can't be paired, and the tab's own partner is already beside it.
        if (!other || other == anchor || other->is_pinned() || (pair && pair->contains(other)))
            continue;
        auto title = other->title().trimmed();
        if (title.isEmpty())
            title = QStringLiteral("Untitled");
        auto* action = menu.addAction(other->favicon(), metrics.elidedText(title, Qt::ElideRight, MAXIMUM_TITLE_WIDTH));
        // NB: An ampersand in a title is text, not a mnemonic.
        action->setText(action->text().replace(QLatin1Char('&'), QStringLiteral("&&")));
        if (other == m_current_tab)
            action->setToolTip(QStringLiteral("The current tab"));
        QObject::connect(action, &QAction::triggered, this, [this, anchor, other] {
            if (anchor && other)
                open_split_view_with(*anchor, *other);
        });
    }
    if (menu.isEmpty()) {
        auto* action = menu.addAction(QStringLiteral("No Other Tabs"));
        action->setEnabled(false);
    }
}

void BrowserWindow::open_in_split_view(Tab& tab)
{
    if (&tab == m_current_tab) {
        open_new_split_view();
        return;
    }
    if (!split_view_unavailable_reason(tab).isEmpty())
        return;
    pair_with_current_tab(tab);
}

void BrowserWindow::open_new_split_view()
{
    if (!m_current_tab || !split_view_unavailable_reason(*m_current_tab).isEmpty())
        return;
    auto focus_ring_transition = focus_is_in_location_edit_of(*this) ? Tab::FocusRingTransition::Immediate : Tab::FocusRingTransition::FadeIn;
    auto url = Application::the().effective_new_tab_page_url();
    open_url_in_split_view(*m_current_tab, url);
    if (auto* tab = m_current_tab) {
        tab->set_url_is_hidden(true);
        tab->focus_location_editor(focus_ring_transition);
    }
}

// The page opens as the end side, beside the tab it came from, and is focused. A side the source tab was paired with
// goes on as a tab of its own, right after the new pair.
void BrowserWindow::open_url_in_split_view(Tab& source, URL::URL const& url)
{
    if (tab_index(&source) < 0 || source.is_pinned())
        return;
    QPointer<Tab> start = &source;
    auto& end = new_tab_from_url(url, Web::HTML::ActivateTab::No, TabLocation::after_tab(source));
    if (start)
        pair_new_tab_beside(*start, end);
}

void BrowserWindow::pair_new_tab_beside(Tab& start_side, Tab& new_tab)
{
    QPointer<Tab> start = &start_side;
    QPointer<Tab> end = &new_tab;
    if (tab_index(start) < 0 || tab_index(end) < 0 || start->is_pinned())
        return;
    {
        auto checks = m_tabs_container->defer_split_pair_checks();
        auto* tab_bar = m_tabs_container->tab_bar();
        if (auto const* pair = m_tabs_container->split_pair_of(start)) {
            QPointer<Tab> partner = pair->partner_of(start);
            m_tabs_container->dissolve_split_pair(pair->id);
            if (partner && tab_index(partner) < tab_index(start))
                tab_bar->moveTab(tab_index(start), tab_index(partner));
        }
        auto target = tab_index(start) + 1;
        auto new_index = tab_index(end);
        if (new_index != target)
            tab_bar->moveTab(new_index, new_index > target ? target : target - 1);
    }
    if (tab_index(end) != tab_index(start) + 1)
        return;
    m_tabs_container->create_split_pair(*start, *end, 0.5f);
    m_tabs_container->set_current_tab(end);
}

void BrowserWindow::swap_split_view_sides(Tab& tab)
{
    if (auto const* pair = m_tabs_container->split_pair_of(&tab))
        m_tabs_container->swap_split_pair(pair->id);
}

void BrowserWindow::separate_split_view(Tab& tab)
{
    if (auto const* pair = m_tabs_container->split_pair_of(&tab))
        m_tabs_container->dissolve_split_pair(pair->id);
}

void BrowserWindow::move_split_view_to_new_window(Tab& tab)
{
    auto const* pair = m_tabs_container->split_pair_of(&tab);
    if (!pair || m_tabs_container->count() <= 2)
        return;
    WindowConfiguration configuration {
        .x = Web::DevicePixels { x() + 40 },
        .y = Web::DevicePixels { y() + 40 },
        .width = Web::DevicePixels { width() },
        .height = Web::DevicePixels { height() },
        .maximized = isMaximized(),
    };
    auto& window = Application::the().new_window({}, configuration, IsPopupWindow::No, m_is_private, {}, ShowWindow::No);
    move_split_pair_to_window(pair->id, window, 0);
    if (configuration.maximized == true)
        window.showMaximized();
    else
        window.show();
    window.activateWindow();
    window.raise();
}

// The pair leaves as one: both tabs, in their order, with the pair's widths, its ID and its focused side.
void BrowserWindow::move_split_pair_to_window(u64 pair_id, BrowserWindow& target_window, int target_index)
{
    auto const* pair = m_tabs_container->split_pair_with_id(pair_id);
    if (!pair || &target_window == this || is_private() != target_window.is_private())
        return;
    QPointer<Tab> start = pair->start;
    QPointer<Tab> end = pair->end;
    auto start_fraction = pair->start_fraction;
    if (!start || !end)
        return;
    QPointer<Tab> selected = pair->contains(m_current_tab) ? m_current_tab : end.data();

    cancel_window_close_preflight();

    {
        auto checks = m_tabs_container->defer_split_pair_checks();
        m_tabs_container->dissolve_split_pair(pair_id);
        for (auto* tab : { start.data(), end.data() }) {
            if (tab->is_loaded())
                tab->view().prepare_for_window_move();
            uninitialize_tab(tab);
            m_tabs_container->take_tab(tab_index(tab));
        }
    }
    if (m_current_tab == start || m_current_tab == end)
        set_current_tab(m_tabs_container->count() > 0 ? m_tabs_container->tab(m_tabs_container->current_index()) : nullptr);

    target_window.adopt_split_pair(*start, *end, target_index, start_fraction, pair_id, selected);
    sync_session_tab_order();

    if (m_tabs_container->count() == 0)
        close();
}

void BrowserWindow::adopt_split_pair(Tab& start, Tab& end, int index, float start_fraction, u64 pair_id, Tab* selected)
{
    {
        auto checks = m_tabs_container->defer_split_pair_checks();
        index = constrain_insertion_index(index, false);
        adopt_tab(start, index);
        adopt_tab(end, tab_index(&start) + 1);
        m_tabs_container->create_split_pair(start, end, start_fraction, pair_id);
    }
    m_tabs_container->set_current_tab(selected ? selected : &end);
}

void BrowserWindow::focus_split_view_side(Tab& tab, SideFocus focus)
{
    if (tab_index(&tab) < 0)
        return;
    if (&tab != m_current_tab) {
        m_is_switching_split_view_side = focus == SideFocus::Chrome;
        m_tabs_container->set_current_tab(&tab);
        m_is_switching_split_view_side = false;
    }
    if (focus == SideFocus::Chrome) {
        tab.pane_bar().setFocus(Qt::MouseFocusReason);
        return;
    }
    if (tab.is_loaded()) {
#if defined(AK_OS_MACOS)
        make_appkit_window_first_responder(focus_widget_for_tab(tab));
#endif
        focus_widget_for_tab(tab).setFocus(Qt::OtherFocusReason);
        tab.update_split_view_side_state();
    }
}

void BrowserWindow::split_with_dropped_tab(BrowserWindow& source_window, Tab& tab, bool on_start_side, Tab* partner_tab)
{
    QPointer<Tab> current = m_current_tab;
    QPointer<Tab> partner = partner_tab ? partner_tab : m_current_tab;
    QPointer<Tab> dropped = &tab;
    if (!partner || partner == dropped || tab_index(partner) < 0 || dropped->is_pinned() || partner->is_pinned() || is_private() != source_window.is_private())
        return;
    if (&source_window != this) {
        auto source_index = source_window.tab_index(dropped);
        if (source_index < 0)
            return;
        // NB: The tab arrives next to its partner, and the current tab stays current until the pair forms.
        source_window.move_tab_to_window(source_index, *this, tab_index(partner) + 1);
        if (!dropped || !partner || tab_index(dropped) < 0 || tab_index(partner) < 0)
            return;
        if (current)
            m_tabs_container->set_current_tab(current);
    }
    pair_tabs(*partner, *dropped, *dropped);
    if (on_start_side) {
        if (auto const* pair = m_tabs_container->split_pair_of(dropped))
            m_tabs_container->swap_split_pair(pair->id);
    }
}

void BrowserWindow::publish_split_view_ids()
{
    Vector<u64> view_ids;
    Vector<i64> split_view_ids;
    for (int i = 0; i < m_tabs_container->count(); ++i) {
        auto* tab = m_tabs_container->tab(i);
        if (!tab || !tab->is_loaded())
            continue;
        auto const* pair = m_tabs_container->split_pair_of(tab);
        auto split_view_id = pair ? static_cast<i64>(pair->id) : -1;
        if (tab->published_split_view_id == split_view_id)
            continue;
        tab->published_split_view_id = split_view_id;
        view_ids.append(tab->view().view_id());
        split_view_ids.append(split_view_id);
    }
    if (!view_ids.is_empty())
        HubConnection::the().async_view_set_split_view_ids(AK::move(view_ids), AK::move(split_view_ids));
}

void BrowserWindow::save_split_pairs_to_session()
{
    if (!m_tabs_container)
        return;
    Vector<SessionStore::SplitMembershipWrite> writes;
    HashTable<SessionTabId> tabs_in_window;
    for (int i = 0; i < m_tabs_container->count(); ++i) {
        auto* tab = m_tabs_container->tab(i);
        auto session_tab_id = tab ? tab->session_tab_id() : Optional<SessionTabId> {};
        if (!session_tab_id.has_value())
            continue;
        tabs_in_window.set(*session_tab_id);
        Optional<SessionSplitMembership> membership;
        if (auto const* pair = m_tabs_container->split_pair_of(tab); pair && pair->start && pair->end) {
            // NB: The key is the start tab's own ID, which stays the same however the live pair IDs are given out.
            if (auto start_id = pair->start->session_tab_id(); start_id.has_value()) {
                membership = SessionSplitMembership {
                    .split_key = *start_id,
                    .start_fraction = pair->start == tab ? Optional<float> { pair->start_fraction } : Optional<float> {},
                };
            }
        }
        auto saved = m_saved_split_memberships.get(*session_tab_id);
        auto unchanged = saved.has_value() && saved->has_value() == membership.has_value()
            && (!membership.has_value() || ((*saved)->split_key == membership->split_key && (*saved)->start_fraction == membership->start_fraction));
        if (unchanged || (!saved.has_value() && !membership.has_value()))
            continue;
        m_saved_split_memberships.set(*session_tab_id, membership);
        writes.append({ .tab_id = *session_tab_id, .membership = membership });
    }
    // A tab that left the window took its membership along, or the close recorded it.
    m_saved_split_memberships.remove_all_matching([&](auto tab_id, auto const&) { return !tabs_in_window.contains(tab_id); });
    if (writes.is_empty())
        return;
    if (auto result = session().tab_split_changed(AK::move(writes)); result.is_error())
        dbgln("Unable to save the window's split views in the session store: {}", result.error());
}

void BrowserWindow::rebuild_split_pairs(Vector<QPointer<Tab>> const& tabs, Vector<Optional<SessionSplitMembership>> const& memberships)
{
    VERIFY(tabs.size() == memberships.size());
    for (size_t i = 0; i + 1 < tabs.size(); ++i) {
        auto const& start = tabs[i];
        auto const& end = tabs[i + 1];
        auto const& start_membership = memberships[i];
        auto const& end_membership = memberships[i + 1];
        if (!start || !end || !start_membership.has_value() || !end_membership.has_value())
            continue;
        if (start_membership->split_key != end_membership->split_key)
            continue;
        // A third tab with the same key makes the saved pair ambiguous, so none of them pairs.
        if (i + 2 < tabs.size() && memberships[i + 2].has_value() && memberships[i + 2]->split_key == start_membership->split_key)
            continue;
        if (i > 0 && memberships[i - 1].has_value() && memberships[i - 1]->split_key == start_membership->split_key)
            continue;
        if (start->is_pinned() || end->is_pinned() || m_tabs_container->split_pair_of(start) || m_tabs_container->split_pair_of(end))
            continue;
        if (tab_index(end) != tab_index(start) + 1)
            continue;
        m_tabs_container->create_split_pair(*start, *end, SplitView::sanitized_start_fraction(start_membership->start_fraction));
        for (auto const& tab : { start, end }) {
            if (auto session_tab_id = tab->session_tab_id(); session_tab_id.has_value())
                m_saved_split_memberships.set(*session_tab_id, tab == start ? start_membership : end_membership);
        }
        ++i;
    }
}

Tab* BrowserWindow::rejoin_split_side(Tab& reopened, ClosedSplitSide const& side)
{
    // The partner is found by what it is, and only where it waited: right beside the reopened tab, on the side it
    // was on, and in no other pair. A tab that only looks the same in its place, such as one with the same address,
    // is not the partner.
    auto index = tab_index(&reopened);
    if (index < 0 || reopened.is_pinned() || m_tabs_container->split_pair_of(&reopened))
        return nullptr;
    auto partner_index = side.closed_side_was_start ? index + 1 : index - 1;
    if (partner_index < 0 || partner_index >= tab_count())
        return nullptr;
    auto* partner = tab_at(partner_index);
    if (!partner || partner->session_tab_id() != side.survivor_tab_id || partner->is_pinned() || m_tabs_container->split_pair_of(partner))
        return nullptr;
    auto& start = side.closed_side_was_start ? reopened : *partner;
    auto& end = side.closed_side_was_start ? *partner : reopened;
    m_tabs_container->create_split_pair(start, end, side.start_fraction);
    return side.selected == ClosedSplitSide::Selected::Survivor ? partner : &reopened;
}

void BrowserWindow::show_other_split_view_side(Tab& tab)
{
    auto const* pair = m_tabs_container->split_pair_of(&tab);
    if (!pair)
        return;
    if (auto* partner = pair->partner_of(&tab))
        focus_split_view_side(*partner, SideFocus::Page);
}

}
