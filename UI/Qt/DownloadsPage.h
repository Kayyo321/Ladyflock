/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashTable.h>
#include <AK/JsonObject.h>
#include <UI/Qt/RemoteDownloads.h>
#include <UI/Qt/WebUIPage.h>

namespace Ladybird {

// The browsing session and identity whose downloads a page lists and acts on. It takes the form that
// FileDownloader::owner_for gives a download's owner: the default and private identities have no ID of their own, and a
// named identity keeps its ID even when it is private (such as a Tor-routed one).
struct DownloadScope {
    WebView::IsPrivate is_private { WebView::IsPrivate::No };
    String identity_id;

    static DownloadScope from(Hub::WebUIPageContext const&);
    static DownloadScope from(WebView::IsPrivate, StringView identity_id);

    // The scopes must match completely: a download of one named identity is never another's, nor the default one's.
    bool includes(WebView::FileDownloader::Download const&) const;

    bool operator==(DownloadScope const&) const = default;
};

// What about:downloads receives of one download.
JsonObject serialize_download_for_page(WebView::FileDownloader::Download const&, ReadonlySpan<WebView::FileDownloader::SegmentProgress>);

class DownloadsPage final
    : public WebUIPage
    , public RemoteDownloadsObserver {
public:
    explicit DownloadsPage(Hub::WebUIPageContext const&);

    virtual void received_message(String const& name, JsonValue const& data) override;

private:
    virtual void download_added(RemoteDownloads::Download const&) override;
    virtual void download_updated(RemoteDownloads::Download const&) override;
    virtual void download_removed(u64, WebView::IsPrivate) override;

    void send_download(StringView message_name, RemoteDownloads::Download const&);
    void load_downloads();
    void cancel_download(JsonValue const&);
    void pause_download(JsonValue const&);
    void resume_download(JsonValue const&);
    void open_download(JsonValue const&);
    void show_download_in_folder(JsonValue const&);

    Optional<RemoteDownloads::Download const&> download_from_message(JsonValue const&) const;

    DownloadScope m_scope;
    // The downloads the page was told of. A removal says only the download's ID and session, so this keeps the
    // removals of other identities' downloads out of the page.
    HashTable<u64> m_delivered_download_ids;
};

}
