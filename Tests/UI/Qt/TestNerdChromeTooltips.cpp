/*
 * Copyright (c) 2026-present, the Ladyflock developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <UI/Qt/BookmarkPopover.h>
#include <UI/Qt/ExtensionButtons.h>
#include <UI/Qt/StringUtils.h>

// Nerd Mode tooltips of the Bookmarks Bar, the bookmark popover and the toolbar's extension buttons (NerdMode.md §5.9,
// §5.12).

static Ladybird::BookmarkItem test_bookmark()
{
    return {
        .id = "3f2a9c1b-77aa-4d1e-9a51-0c2f6e8d4b10"_string,
        .date_added = UnixDateTime::from_seconds_since_epoch(1'795'000'000),
        .last_modified = UnixDateTime::from_seconds_since_epoch(1'795'086'400),
        .data = Ladybird::BookmarkItem::Bookmark {
            .url = URL::Parser::basic_parse("https://user:secret@example.com/docs/page?x=1#top"sv).release_value(),
            .title = "Example docs"_string,
            .favicon_hash = {},
        },
    };
}

TEST_CASE(bookmark_tooltip_has_the_full_url_and_iso_times)
{
    auto bookmark = test_bookmark();
    EXPECT_EQ(Ladybird::bookmark_nerd_tooltip_text(bookmark),
        "Example docs\n"
        "https://example.com/docs/page?x=1#top\n"
        "Added: 2026-11-18T11:06:40Z\n"
        "Modified: 2026-11-19T11:06:40Z"_string);

    Ladybird::BookmarkItem folder {
        .id = "f1"_string,
        .date_added = UnixDateTime::from_seconds_since_epoch(1'795'000'000),
        .last_modified = {},
        .data = Ladybird::BookmarkItem::Folder { .title = "Reading"_string, .children = { bookmark, bookmark } },
    };
    // A time that was never recorded is left out.
    EXPECT_EQ(Ladybird::bookmark_nerd_tooltip_text(folder), "Reading\n2 items\nAdded: 2026-11-18T11:06:40Z"_string);
}

TEST_CASE(bookmark_popover_footer_is_compact)
{
    auto bookmark = test_bookmark();
    EXPECT_EQ(Ladybird::bookmark_nerd_footer_text(bookmark, 12), "ID 3f2a9c1b · 12 items in its folder\nAdded 2026-11-18 · Modified 2026-11-19"_string);

    bookmark.id = "abc"_string;
    bookmark.last_modified = {};
    EXPECT_EQ(Ladybird::bookmark_nerd_footer_text(bookmark, 1), "ID abc · 1 item in its folder\nAdded 2026-11-18"_string);
}

TEST_CASE(extension_tooltip_names_what_the_extension_attaches)
{
    Hub::ExtensionItem item;
    item.id = "uBlock0@raymondhill.net"_string;
    item.name = "uBlock Origin"_string;
    item.has_action = true;
    item.enabled = true;
    item.pinned = true;
    item.has_options = true;
    item.has_sidebar = false;
    EXPECT_EQ(Ladybird::ExtensionButtons::nerd_tooltip_text(item),
        QString("uBlock Origin\nID: uBlock0@raymondhill.net\nEnabled · Pinned\nToolbar action · Options page"));

    item.title = "Block"_string;
    item.enabled = false;
    item.pinned = false;
    item.has_action = false;
    item.has_options = false;
    item.has_sidebar = true;
    item.sidebar_url = URL::Parser::basic_parse("moz-extension://abc/sidebar.html"sv);
    item.update_version = "1.2.3"_string;
    EXPECT_EQ(Ladybird::ExtensionButtons::nerd_tooltip_text(item),
        QString("Block\nUpdate available: version 1.2.3\nID: uBlock0@raymondhill.net\nDisabled · Not pinned\nSidebar (open)"));

    item.has_sidebar = false;
    EXPECT(Ladybird::ExtensionButtons::nerd_tooltip_text(item).endsWith(QString("No toolbar action, sidebar or options page")));
}
