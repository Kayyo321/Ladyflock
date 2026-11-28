/*
 * Copyright (c) 2025, Tim Flynn <trflynn89@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/JsonValue.h>
#include <AK/NonnullRefPtr.h>
#include <AK/Optional.h>
#include <AK/OwnPtr.h>
#include <AK/RefPtr.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Types.h>
#include <AK/WeakPtr.h>
#include <LibIPC/ConnectionToServer.h>
#include <LibIPC/Transport.h>
#include <LibWebCommon/Page/PageId.h>
#include <LibWebView/Forward.h>
#include <WebContent/WebUIClientEndpoint.h>
#include <WebContent/WebUIServerEndpoint.h>

namespace WebView {

class WebUINerdModeObserver;

class WEBVIEW_API WebUI
    : public IPC::ConnectionToServer<WebUIClientEndpoint, WebUIServerEndpoint>
    , public WebUIClientEndpoint {
    friend class WebUINerdModeObserver;

public:
    enum class PageType {
        Static,
        Dynamic,
        Application,
    };

    struct Page {
        StringView host;
        StringView title;
        PageType type;
    };

    static Vector<Page> pages();
    static Optional<Page> page_for_host(StringView);

    // Pages that the application adds are answered by the application, through an ApplicationWebUI.
    static void add_application_page(String host, String title);

    static ErrorOr<RefPtr<WebUI>> create(WebContentClient&, Web::PageId page_id, String host);
    virtual ~WebUI();

    String const& host() const { return m_host; }
    Web::PageId page_id() const { return m_page_id; }

protected:
    WebUI(WebContentClient&, Web::PageId, NonnullOwnPtr<IPC::Transport>, String host);

    // NB: The client of a WebUI is destroyed when its process exits, which can happen before the WebUI's own
    //     connection closes. Code that can run after that checks has_client() first.
    WebContentClient& client() const { return *m_client; }
    bool has_client() const { return !m_client.is_null(); }

    using Interface = Function<void(JsonValue)>;

    virtual void register_interfaces() { }
    void register_interface(StringView name, Interface);

    // Whether Nerd Mode is on, for a page to send along with what it shows first.
    static bool nerd_mode_enabled();

    // A page that shows Nerd Mode stats opts in here, from register_interfaces(), and then hears of Nerd Mode turning on
    // or off through nerd_mode_changed(). A page that is a SettingsObserver of its own overrides nerd_mode_changed()
    // instead, and does not opt in.
    void observe_nerd_mode();

    // Sends the page a "nerdModeChanged" message, with whether Nerd Mode is now on.
    virtual void nerd_mode_changed();

private:
    virtual void die() override;
    virtual void received_message(String name, JsonValue data) override;

    WeakPtr<WebContentClient> m_client;
    Web::PageId m_page_id;
    String m_host;

    HashMap<StringView, Interface> m_interfaces;

    OwnPtr<WebUINerdModeObserver> m_nerd_mode_observer;
};

#define WEB_UI(WebUIType)                                                                                                                       \
public:                                                                                                                                         \
    static NonnullRefPtr<WebUIType> create(WebContentClient& client, Web::PageId page_id, NonnullOwnPtr<IPC::Transport> transport, String host) \
    {                                                                                                                                           \
        return adopt_ref(*new WebUIType(client, page_id, move(transport), move(host)));                                                         \
    }                                                                                                                                           \
                                                                                                                                                \
private:                                                                                                                                        \
    WebUIType(WebContentClient& client, Web::PageId page_id, NonnullOwnPtr<IPC::Transport> transport, String host)                              \
        : WebView::WebUI(client, page_id, move(transport), move(host))                                                                          \
    {                                                                                                                                           \
    }

}
