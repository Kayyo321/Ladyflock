/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <LibPrivacy/Identity/Types.h>
#include <UI/Qt/DownloadsPage.h>

namespace Ladybird {

using WebView::FileDownloader;

static StringView status_to_string(FileDownloader::DownloadStatus status)
{
    switch (status) {
    case FileDownloader::DownloadStatus::InProgress:
        return "in-progress"sv;
    case FileDownloader::DownloadStatus::Paused:
        return "paused"sv;
    case FileDownloader::DownloadStatus::Completed:
        return "completed"sv;
    case FileDownloader::DownloadStatus::Canceled:
        return "canceled"sv;
    case FileDownloader::DownloadStatus::Failed:
        return "failed"sv;
    }
    VERIFY_NOT_REACHED();
}

static String path_string_for_display(StringView path)
{
    return String::from_utf8_with_replacement_character(path, String::WithBOMHandling::No);
}

DownloadScope DownloadScope::from(Hub::WebUIPageContext const& context)
{
    return from(context.is_private, context.identity_id);
}

DownloadScope DownloadScope::from(WebView::IsPrivate is_private, StringView identity_id)
{
    // NB: This matches FileDownloader::owner_for, which gives the downloads of these two identities no ID.
    if (identity_id.is_empty() || identity_id == Privacy::DEFAULT_IDENTITY_ID || identity_id == Privacy::PRIVATE_IDENTITY_ID)
        return { .is_private = is_private, .identity_id = {} };
    return { .is_private = is_private, .identity_id = MUST(String::from_utf8(identity_id)) };
}

bool DownloadScope::includes(FileDownloader::Download const& download) const
{
    return download.is_private == is_private && download.identity_id == identity_id;
}

JsonObject serialize_download_for_page(FileDownloader::Download const& download, ReadonlySpan<FileDownloader::SegmentProgress> segments)
{
    JsonObject serialized;
    serialized.set("id"sv, download.id);
    serialized.set("url"sv, download.url.serialize());
    serialized.set("fileName"sv, path_string_for_display(download.destination.basename()));
    serialized.set("destination"sv, path_string_for_display(download.destination.string().view()));
    serialized.set("status"sv, status_to_string(download.status));
    serialized.set("downloadedSize"sv, download.downloaded_size);
    serialized.set("totalSize"sv, download.total_size.has_value() ? JsonValue { *download.total_size } : JsonValue {});
    serialized.set("error"sv, download.error.value_or(String {}));
    serialized.set("canResume"sv, download.can_resume);
    serialized.set("connectionCount"sv, download.connection_count);
    serialized.set("isWaitingToRetry"sv, download.is_waiting_to_retry);
    serialized.set("bytesPerSecond"sv, download.bytes_per_second.has_value() ? JsonValue { *download.bytes_per_second } : JsonValue {});

    // NB: A download always has a creation time, but one restored from a record that predates it may not; the page
    //     leaves out a time it was not told.
    if (auto created_time = download.created_time.milliseconds_since_epoch(); created_time > 0)
        serialized.set("createdTime"sv, created_time);

    auto time_remaining = download.estimated_time_remaining();
    serialized.set("secondsRemaining"sv, time_remaining.has_value() ? JsonValue { time_remaining->to_seconds() } : JsonValue {});

    JsonArray serialized_segments;
    serialized_segments.ensure_capacity(segments.size());
    for (auto const& segment : segments) {
        JsonObject serialized_segment;
        serialized_segment.set("start"sv, segment.start_offset);
        serialized_segment.set("end"sv, segment.end_offset);
        serialized_segment.set("next"sv, segment.next_offset);

        serialized_segments.must_append(move(serialized_segment));
    }
    serialized.set("segments"sv, move(serialized_segments));

    return serialized;
}

DownloadsPage::DownloadsPage(Hub::WebUIPageContext const& context)
    : WebUIPage(context.web_ui_id)
    , m_scope(DownloadScope::from(context))
{
}

void DownloadsPage::received_message(String const& name, JsonValue const& data)
{
    if (name == "loadDownloads"sv)
        load_downloads();
    else if (name == "pruneInactiveDownloads"sv)
        RemoteDownloads::the().prune_inactive_downloads_of_identity(m_scope.is_private, m_scope.identity_id);
    else if (name == "cancelDownload"sv)
        cancel_download(data);
    else if (name == "pauseDownload"sv)
        pause_download(data);
    else if (name == "resumeDownload"sv)
        resume_download(data);
    else if (name == "openDownload"sv)
        open_download(data);
    else if (name == "showDownloadInFolder"sv)
        show_download_in_folder(data);
}

void DownloadsPage::send_download(StringView message_name, FileDownloader::Download const& download)
{
    m_delivered_download_ids.set(download.id);
    send_message(MUST(String::from_utf8(message_name)), serialize_download_for_page(download, RemoteDownloads::the().segment_progress(download.id)));
}

void DownloadsPage::download_added(FileDownloader::Download const& download)
{
    if (m_scope.includes(download))
        send_download("downloadAdded"sv, download);
}

void DownloadsPage::download_updated(FileDownloader::Download const& download)
{
    if (m_scope.includes(download))
        send_download("downloadUpdated"sv, download);
}

void DownloadsPage::download_removed(u64 id, WebView::IsPrivate)
{
    if (m_delivered_download_ids.remove(id))
        send_message("downloadRemoved"_string, JsonValue { id });
}

void DownloadsPage::load_downloads()
{
    auto downloads = RemoteDownloads::the().downloads_of_identity(m_scope.is_private, m_scope.identity_id);

    m_delivered_download_ids.clear();
    JsonArray serialized_downloads;
    serialized_downloads.ensure_capacity(downloads.size());
    for (auto const& download : downloads) {
        if (!m_scope.includes(download))
            continue;
        m_delivered_download_ids.set(download.id);
        serialized_downloads.must_append(serialize_download_for_page(download, RemoteDownloads::the().segment_progress(download.id)));
    }

    JsonObject payload;
    payload.set("downloads"sv, move(serialized_downloads));
    include_nerd_mode(payload);
    send_message("loadDownloads"_string, move(payload));
}

Optional<FileDownloader::Download const&> DownloadsPage::download_from_message(JsonValue const& data) const
{
    if (!data.is_object())
        return {};

    auto id = data.as_object().get_integer<u64>("id"sv);
    if (!id.has_value())
        return {};

    auto download = RemoteDownloads::the().download(*id);
    if (!download.has_value() || !m_scope.includes(*download))
        return {};
    return download;
}

void DownloadsPage::cancel_download(JsonValue const& data)
{
    auto download = download_from_message(data);
    if (!download.has_value())
        return;

    if (!FileDownloader::status_is_active(download->status))
        return;

    RemoteDownloads::the().cancel_download(download->id);
}

void DownloadsPage::pause_download(JsonValue const& data)
{
    auto download = download_from_message(data);
    if (!download.has_value())
        return;

    if (download->status != FileDownloader::DownloadStatus::InProgress || !download->can_resume)
        return;

    RemoteDownloads::the().pause_download(download->id);
}

void DownloadsPage::resume_download(JsonValue const& data)
{
    auto download = download_from_message(data);
    if (!download.has_value())
        return;

    if (download->status != FileDownloader::DownloadStatus::Paused)
        return;

    RemoteDownloads::the().resume_download(download->id);
}

// Opening a download can run it, so only the user's own click in the page opens one or shows it in its folder.
void DownloadsPage::open_download(JsonValue const& data)
{
    auto download = download_from_message(data);
    if (!download.has_value())
        return;

    if (download->status != FileDownloader::DownloadStatus::Completed)
        return;

    if (!consume_user_activation())
        return;
    RemoteDownloads::the().open(download->id);
}

void DownloadsPage::show_download_in_folder(JsonValue const& data)
{
    auto download = download_from_message(data);
    if (!download.has_value())
        return;

    if (download->status != FileDownloader::DownloadStatus::Completed)
        return;

    if (!consume_user_activation())
        return;
    RemoteDownloads::the().show_in_folder(download->id);
}

}
