/*
 * Copyright (c) 2026, Tim Flynn <trflynn89@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/WebUIPage.h>

namespace Ladybird {

// The favicons of bookmarks that the bookmark store keeps in memory, as the Nerd Mode summary of about:bookmarks shows
// them. A favicon that bookmarks share counts once.
struct BookmarkFaviconStats {
    u64 count { 0 };
    u64 bytes { 0 };
};
BookmarkFaviconStats bookmark_favicon_stats(HashTable<String> const& favicon_hashes, BookmarkStore::FaviconReader const& read_favicon);

class BookmarksPage final
    : public WebUIPage
    , public BookmarkStoreObserver {
public:
    explicit BookmarksPage(u64 web_ui_id);

    virtual void received_message(String const& name, JsonValue const& data) override;
    virtual void nerd_mode_changed() override;

private:
    virtual void bookmarks_changed() override;

    void send_bookmark_stats();

    void load_bookmarks();
    void move_item(JsonValue const&);
    void new_folder(JsonValue const&);
    void import_bookmarks(JsonValue const&);
    void export_bookmarks(JsonValue const&);
    void show_context_menu(JsonValue const&);
};

}
