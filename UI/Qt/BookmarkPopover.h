/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/String.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/Popover.h>

class QComboBox;
class QLabel;
class QLineEdit;

namespace Ladybird {

// Nerd Mode (NerdMode.md §5.9). The tooltip of a button on the Bookmarks Bar: the title, the full URL (or how many items
// a folder holds), and when the item was added and last modified, as ISO 8601 times in UTC.
String bookmark_nerd_tooltip_text(BookmarkItem const&);
// The muted footer of the bookmark popover: "ID 3f2a9c1b · 12 items in its folder", then "Added 2026-11-28 ·
// Modified 2026-11-28".
String bookmark_nerd_footer_text(BookmarkItem const&, size_t parent_folder_item_count);

// The bookmark of the current page, opened from the star in the address field: its name, its folder, and a way to
// remove it. Changes are kept when the popover closes, unless the bookmark was removed.
class BookmarkPopover final : public Popover {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BookmarkPopover(QWidget* parent);

    enum class JustAdded : u8 {
        No,
        Yes,
    };
    void set_bookmark(String id, JustAdded);
    void update_chrome_style(QPalette const&);

    // Removes the bookmark, by calling the given function.
    Function<void(Function<void()> const& remove)> on_remove;

private:
    virtual void showEvent(QShowEvent*) override;
    virtual void hideEvent(QHideEvent*) override;

    void save();
    void update_nerd_footer();

    String m_bookmark_id;
    QLabel* m_title_label { nullptr };
    QLineEdit* m_name_field { nullptr };
    QComboBox* m_folder_picker { nullptr };
    QWidget* m_folder_row { nullptr };
    QLabel* m_nerd_footer { nullptr };
    bool m_is_removed { false };
};

}
