/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/String.h>
#include <Hub/HubClientEndpoint.h>
#include <LibWebView/Forward.h>
#include <LibWebView/Settings.h>

namespace Ladybird {

// One open page of the browser's own, such as about:history. The page reaches this through the Hub, which does not
// know what the page is about.
class WebUIPage {
public:
    AK_ALLOC_WITH_KMALLOC;

    virtual ~WebUIPage() = default;

    virtual void received_message(String const& name, JsonValue const& data) = 0;

    // Called for every open page when Nerd Mode turns on or off. By default, this sends the page a "nerdModeChanged"
    // message with whether Nerd Mode is now on. A page that shows nothing different in Nerd Mode can ignore it.
    virtual void nerd_mode_changed();

    // Whether Nerd Mode is on, and the same as the "nerdMode" member of a page's first payload.
    static bool nerd_mode_enabled();
    static void include_nerd_mode(JsonObject& payload);

protected:
    explicit WebUIPage(u64 web_ui_id)
        : m_web_ui_id(web_ui_id)
    {
    }

    u64 web_ui_id() const { return m_web_ui_id; }
    void send_message(String name, JsonValue data) const;

    // Whether the user clicked in the page just now. This uses up the click, so only one action follows from it.
    bool consume_user_activation() const;

private:
    u64 m_web_ui_id { 0 };
};

// The pages of the browser's own that the UI answers, and the ones of them that are open.
class WebUIPages final : public WebView::SettingsObserver {
public:
    AK_ALLOC_WITH_KMALLOC;

    WebUIPages();
    virtual ~WebUIPages() override;

    using Factory = Function<NonnullOwnPtr<WebUIPage>(u64 web_ui_id, WebView::IsPrivate)>;
    using ContextFactory = Function<NonnullOwnPtr<WebUIPage>(Hub::WebUIPageContext const&)>;

    // Makes about:<host> a page of the UI, which opens with a page made by the factory.
    void register_page(String host, String title, Factory);
    void register_page(String host, String title, ContextFactory);

    void page_opened(Hub::WebUIPageContext const&);
    void page_received_message(u64 web_ui_id, String const& name, JsonValue const& data);
    void page_closed(u64 web_ui_id);

private:
    virtual void nerd_mode_changed() override;

    HashMap<String, ContextFactory> m_factories;
    HashMap<u64, NonnullOwnPtr<WebUIPage>> m_pages;
};

}
