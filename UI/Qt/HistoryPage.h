/*
 * Copyright (c) 2026, Tim Flynn <trflynn89@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/JsonObject.h>
#include <LibWebView/Forward.h>
#include <UI/Qt/WebUIPage.h>

namespace Ladybird {

// What about:history receives of one entry. The ranking fields are cheap scalars, so they are always sent, and the
// page shows them only in Nerd Mode.
JsonObject serialize_history_entry_for_page(WebView::HistoryEntry const&);

class HistoryPage final : public WebUIPage {
public:
    explicit HistoryPage(Hub::WebUIPageContext const&);

    virtual void received_message(String const& name, JsonValue const& data) override;

    // Whether a page of this browsing session may show or change any history. A private window keeps none, so its page
    // shows none of the other windows' history.
    static bool may_show_history(Hub::WebUIPageContext const&);

private:
    // The history of the page's own identity. Every read and every change goes to it, and to no other identity's.
    WebView::HistoryStore& history_store() const;

    void load_history_entries(JsonValue const&);
    void remove_history_entry(JsonValue const&);
    void forget_history_site(JsonValue const&);

    Hub::WebUIPageContext m_context;
};

}
