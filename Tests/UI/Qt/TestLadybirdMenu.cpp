/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StdLibExtras.h>
#include <LibTest/TestCase.h>
#include <UI/Qt/Menu.h>

#include <QAction>
#include <QBuffer>
#include <QImage>
#include <QKeySequence>
#include <QMenu>
#include <QPushButton>

TEST_CASE(zoom_percentage_updates_while_menu_is_open)
{
    QMenu menu;
    QAction zoom_out(&menu);
    QAction reset_zoom(&menu);
    QAction zoom_in(&menu);
    auto confirmed_zoom = Ladybird::Action::create("100%"sv, Ladybird::ActionID::ResetZoomViaToolbar, [] { });
    confirmed_zoom->set_visible(false);
    Ladybird::ActionBinding zoom_level(menu, Ladybird::IncludeActionIcon::No);
    zoom_level.bind(*confirmed_zoom);
    auto* row = new Ladybird::MenuZoomRow(menu, zoom_out, reset_zoom, zoom_in, zoom_level.action());
    menu.addAction(row);
    auto* percentage = row->defaultWidget()->findChild<QPushButton*>("LadybirdMenuZoomLevel");
    VERIFY(percentage);

    QPushButton* zoom_in_button = nullptr;
    for (auto* button : row->defaultWidget()->findChildren<QPushButton*>("LadybirdMenuZoomButton")) {
        if (button->accessibleName() == QStringLiteral("Zoom In"))
            zoom_in_button = button;
    }
    int zoom_in_triggers = 0;
    QObject::connect(&zoom_in, &QAction::triggered, &menu, [&zoom_in_triggers] { ++zoom_in_triggers; });

    menu.popup({ 0, 0 });
    EXPECT(percentage->text() == QStringLiteral("100%"));

    VERIFY(zoom_in_button && zoom_in_button->isVisible());
    zoom_in_button->click();
    EXPECT_EQ(zoom_in_triggers, 1);
    EXPECT(percentage->text() == QStringLiteral("100%"));
    confirmed_zoom->set_text("110%"sv);
    confirmed_zoom->set_visible(true);
    EXPECT(percentage->text() == QStringLiteral("110%"));

    confirmed_zoom->set_text("120%"sv);
    EXPECT(percentage->text() == QStringLiteral("120%"));

    confirmed_zoom->set_visible(false);
    EXPECT(percentage->text() == QStringLiteral("100%"));
}

TEST_CASE(extension_page_menu_shows_artwork_or_fallback_and_preserves_literal_labels)
{
    QMenu menu;
    bool clicked = false;
    auto action = Ladybird::Action::create("Example — Tools & settings"sv, Ladybird::ActionID::ExtensionPageMenuItem, [&] { clicked = true; });
    auto* fallback = Ladybird::create_application_action(menu, *action);
    EXPECT(!fallback->icon().isNull());
    EXPECT(fallback->text() == QStringLiteral("Example — Tools && settings"));
    fallback->trigger();
    EXPECT(clicked);

    QImage image(16, 16, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QByteArray png;
    QBuffer buffer(&png);
    VERIFY(buffer.open(QIODevice::WriteOnly));
    VERIFY(image.save(&buffer, "PNG"));
    action->set_png_icon(MUST(ByteBuffer::copy(png.constData(), png.size())));
    auto* with_artwork = Ladybird::create_application_action(menu, *action);
    auto icon = with_artwork->icon().pixmap(16, 16).toImage();
    EXPECT(!icon.isNull());
    EXPECT(icon.pixelColor(icon.width() / 2, icon.height() / 2) == QColor(Qt::red));
}

// NerdMode.md §3.4C: Cmd+Option+N on macOS and Ctrl+Alt+N elsewhere, where Qt::CTRL is Cmd and Qt::ALT is Option.
TEST_CASE(nerd_mode_action_is_checkable_with_its_own_shortcut)
{
    QMenu menu;
    auto action = Ladybird::Action::create_checkable("Nerd Mode"sv, Ladybird::ActionID::ToggleNerdMode, [] { });
    auto* qaction = Ladybird::create_application_action(menu, *action, Ladybird::IncludeActionIcon::No);

    EXPECT(qaction->isCheckable());
    EXPECT(qaction->text() == QStringLiteral("Nerd Mode"));
    EXPECT_EQ(qaction->shortcuts().size(), 1);
    EXPECT(qaction->shortcut() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_N));
}

TEST_CASE(nerd_mode_shortcut_is_not_taken_by_any_other_shortcut)
{
    QKeySequence const nerd_mode_shortcut(Qt::CTRL | Qt::ALT | Qt::Key_N);

    // The window and tab shortcuts are set in Application.cpp rather than by action ID.
    QList<QKeySequence> application_shortcuts = QKeySequence::keyBindings(QKeySequence::StandardKey::New);
    application_shortcuts.append(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    application_shortcuts.append(QKeySequence(Qt::CTRL | Qt::Key_T));
    application_shortcuts.append(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
    application_shortcuts.append(QKeySequence::keyBindings(QKeySequence::StandardKey::Close));
    EXPECT(!application_shortcuts.contains(nerd_mode_shortcut));

    QMenu menu;
    for (auto id = 0; id <= to_underlying(Ladybird::ActionID::BlockPopUps); ++id) {
        auto action_id = static_cast<Ladybird::ActionID>(id);
        if (action_id == Ladybird::ActionID::ToggleNerdMode)
            continue;
        auto action = Ladybird::Action::create("Other"sv, action_id, [] { });
        auto* qaction = Ladybird::create_application_action(menu, *action, Ladybird::IncludeActionIcon::No);
        if (qaction->shortcuts().contains(nerd_mode_shortcut))
            FAIL(ByteString::formatted("Action ID {} also takes the Nerd Mode shortcut", id));
    }
}

// ApplicationActions::nerd_mode_changed() sets the action's checked state when the setting changes anywhere, such as
// in about:settings or about:welcome, and triggering the menu item flips the setting.
TEST_CASE(nerd_mode_menu_item_follows_the_setting_and_flips_it)
{
    QMenu menu;
    bool nerd_mode = false;
    RefPtr<Ladybird::Action> action;
    auto settings_changed = [&] { action->set_checked(nerd_mode); };
    action = Ladybird::Action::create_checkable("Nerd Mode"sv, Ladybird::ActionID::ToggleNerdMode, [&] {
        nerd_mode = !nerd_mode;
        settings_changed();
    });
    auto* qaction = Ladybird::create_application_action(menu, *action, Ladybird::IncludeActionIcon::No);
    EXPECT(!qaction->isChecked());

    // A change made elsewhere reaches the menu item.
    nerd_mode = true;
    settings_changed();
    EXPECT(qaction->isChecked());
    nerd_mode = false;
    settings_changed();
    EXPECT(!qaction->isChecked());

    // Choosing the menu item flips the setting, and the item shows the new state.
    qaction->trigger();
    EXPECT(nerd_mode);
    EXPECT(qaction->isChecked());
    EXPECT(action->checked());
    qaction->trigger();
    EXPECT(!nerd_mode);
    EXPECT(!qaction->isChecked());
}
