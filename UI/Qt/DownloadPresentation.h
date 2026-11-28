/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/Time.h>
#include <AK/Types.h>
#include <AK/Vector.h>
#include <LibWebView/FileDownloader.h>

namespace Ladybird {

struct DownloadsButtonState {
    bool has_downloads { false };
    size_t active_download_count { 0 };
    size_t paused_download_count { 0 };
    size_t completed_download_count { 0 };
    size_t failed_download_count { 0 };
    Optional<double> active_download_progress;
    String tooltip;
};

struct NerdScope;

// How much a download's status says. Nerd Mode (NerdMode.md §5.8) adds the exact figures the transfer is made of.
enum class DownloadStatusDetail : u8 {
    Standard,
    Nerd,
};

// "12.4 of 19.3 MB · 8 seconds left", or with Nerd Mode "48.2 / 120.0 MB (40.2%) · 14.2 MB/s · 4 conns · Range OK ·
// 5s left". A completed download says only its size, which Nerd Mode gives exactly: "120.0 MB (125,829,120 B) ·
// Completed". The connection count is what the transfer uses now, so it is never shown for a finished download.
String download_status_text(WebView::FileDownloader::Download const&, DownloadStatusDetail = DownloadStatusDetail::Standard);
String download_time_remaining_text(AK::Duration time_remaining);
// "5s left", "2m 05s left" or "1h 04m left", for the compact Nerd Mode status.
String download_compact_time_remaining_text(AK::Duration time_remaining);
// The Nerd Mode tooltip of a download: its full source URL without credentials, its exact destination, its ID, its
// identity and when it was created. Nothing for a surface whose scope the download is not in, as the tooltip names the
// identity and the source (NerdMode.md rule 5). A named identity is named as the user knows it, by the name given, or by
// its ID while that is not known.
Optional<String> download_nerd_tooltip_text(WebView::FileDownloader::Download const&, NerdScope const& consumer, StringView identity_name = {});
Vector<WebView::FileDownloader::Download const*> recent_downloads_for_popover(ReadonlySpan<WebView::FileDownloader::Download>);
DownloadsButtonState downloads_button_state(ReadonlySpan<WebView::FileDownloader::Download>);

}
