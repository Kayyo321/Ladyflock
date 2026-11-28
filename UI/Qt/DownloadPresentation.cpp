/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Error.h>
#include <AK/StdLibExtras.h>
#include <AK/StringBuilder.h>
#include <AK/StringView.h>
#include <LibWebView/TabNerdStats.h>
#include <UI/Qt/DownloadPresentation.h>
#include <UI/Qt/NerdPresentation.h>

namespace Ladybird {

static constexpr auto max_visible_downloads_in_popover = 5uz;

static String download_count_text(u64 count, StringView singular, StringView plural)
{
    return MUST(String::formatted("{} {}", count, count == 1 ? singular : plural));
}

static String download_percent_text(double progress)
{
    if (progress < 0.0)
        progress = 0.0;
    if (progress > 1.0)
        progress = 1.0;

    return MUST(String::formatted("{}%", static_cast<int>(progress * 100.0)));
}

struct SizeUnit {
    u64 divisor;
    StringView suffix;
};

// Sizes are given in the decimal units the system's file browser shows them in.
static SizeUnit unit_for_download_size(u64 size)
{
    static constexpr u64 kilobyte = 1000;
    static constexpr u64 megabyte = kilobyte * 1000;
    static constexpr u64 gigabyte = megabyte * 1000;
    static constexpr u64 terabyte = gigabyte * 1000;

    if (size < kilobyte)
        return { 1, "bytes"sv };
    if (size < megabyte)
        return { kilobyte, "KB"sv };
    if (size < gigabyte)
        return { megabyte, "MB"sv };
    if (size < terabyte)
        return { gigabyte, "GB"sv };
    return { terabyte, "TB"sv };
}

static String unitless_download_size_text(u64 size, SizeUnit unit)
{
    if (unit.divisor == 1)
        return MUST(String::formatted("{}", size));

    return MUST(String::formatted("{:.1f}", static_cast<double>(size) / static_cast<double>(unit.divisor)));
}

static String download_size_text(u64 size)
{
    auto unit = unit_for_download_size(size);
    return MUST(String::formatted("{} {}", unitless_download_size_text(size, unit), unit.suffix));
}

// The size with every byte: "120.0 MB (125,829,120 B)", or "512 bytes" where the two would be the same.
static String download_exact_size_text(u64 size)
{
    auto unit = unit_for_download_size(size);
    if (unit.divisor == 1)
        return download_size_text(size);
    return MUST(String::formatted("{} ({} B)", download_size_text(size), WebView::format_grouped_count(size)));
}

String download_time_remaining_text(AK::Duration time_remaining)
{
    auto seconds = time_remaining.to_seconds();

    if (seconds < 60)
        return MUST(String::formatted("{} left", download_count_text(max(seconds, static_cast<i64>(1)), "second"sv, "seconds"sv)));

    auto total_minutes = (seconds + 59) / 60;
    if (total_minutes < 60)
        return MUST(String::formatted("{} left", download_count_text(total_minutes, "minute"sv, "minutes"sv)));

    auto hours = total_minutes / 60;
    auto minutes = total_minutes % 60;
    if (minutes == 0)
        return MUST(String::formatted("{} left", download_count_text(hours, "hour"sv, "hours"sv)));
    return MUST(String::formatted("{} {} left", download_count_text(hours, "hour"sv, "hours"sv), download_count_text(minutes, "minute"sv, "minutes"sv)));
}

String download_compact_time_remaining_text(AK::Duration time_remaining)
{
    auto seconds = max(time_remaining.to_seconds(), static_cast<i64>(1));
    if (seconds < 60)
        return MUST(String::formatted("{}s left", seconds));
    auto minutes = seconds / 60;
    if (minutes < 60)
        return MUST(String::formatted("{}m {:02}s left", minutes, seconds % 60));
    return MUST(String::formatted("{}h {:02}m left", minutes / 60, minutes % 60));
}

static String download_rate_text(u64 bytes_per_second)
{
    auto unit = unit_for_download_size(bytes_per_second);
    if (unit.divisor == 1)
        return MUST(String::formatted("{} B/s", bytes_per_second));
    return MUST(String::formatted("{} {}/s", unitless_download_size_text(bytes_per_second, unit), unit.suffix));
}

// "48.2 / 120.0 MB (40.2%)", or for a download of unknown size "48.2 MB (48,291,840 B)".
static String nerd_download_progress_text(WebView::FileDownloader::Download const& download)
{
    if (download.total_size.has_value() && *download.total_size > 0) {
        auto total = *download.total_size;
        auto downloaded = min(download.downloaded_size, total);
        auto unit = unit_for_download_size(total);
        // NB: The percentage is rounded down, so it says 100.0% only once every byte arrived.
        auto tenths_of_a_percent = static_cast<u64>((static_cast<double>(downloaded) / static_cast<double>(total)) * 1000.0);
        return MUST(String::formatted("{} / {} {} ({}.{}%)",
            unitless_download_size_text(downloaded, unit),
            unitless_download_size_text(total, unit),
            unit.suffix,
            tenths_of_a_percent / 10,
            tenths_of_a_percent % 10));
    }
    return download_exact_size_text(download.downloaded_size);
}

static String nerd_download_status_text(WebView::FileDownloader::Download const& download)
{
    using DownloadStatus = WebView::FileDownloader::DownloadStatus;

    auto range_text = download.can_resume ? "Range OK"sv : "No range"sv;
    auto received_text = [&]() -> Optional<String> {
        if (download.downloaded_size == 0)
            return {};
        return MUST(String::formatted("{} B received", WebView::format_grouped_count(download.downloaded_size)));
    };

    StringBuilder builder;
    switch (download.status) {
    case DownloadStatus::InProgress:
        if (download.is_waiting_to_retry) {
            builder.appendff("Waiting to retry · {} · {}", nerd_download_progress_text(download), range_text);
            return MUST(builder.to_string());
        }
        builder.append(nerd_download_progress_text(download));
        if (download.bytes_per_second.has_value() && *download.bytes_per_second > 0)
            builder.appendff(" · {}", download_rate_text(*download.bytes_per_second));
        if (download.connection_count > 0)
            builder.appendff(" · {} {}", download.connection_count, download.connection_count == 1 ? "conn"sv : "conns"sv);
        builder.appendff(" · {}", range_text);
        if (auto time_remaining = download.estimated_time_remaining(); time_remaining.has_value())
            builder.appendff(" · {}", download_compact_time_remaining_text(*time_remaining));
        return MUST(builder.to_string());
    case DownloadStatus::Paused:
        builder.appendff("Paused · {} · {}", nerd_download_progress_text(download), range_text);
        if (download.error.has_value() && !download.error->is_empty())
            builder.appendff(" · {}", *download.error);
        return MUST(builder.to_string());
    case DownloadStatus::Completed:
        return MUST(String::formatted("{} · Completed", download_exact_size_text(download.downloaded_size)));
    case DownloadStatus::Canceled:
        builder.append("Canceled"sv);
        if (auto received = received_text(); received.has_value())
            builder.appendff(" · {}", *received);
        return MUST(builder.to_string());
    case DownloadStatus::Failed:
        builder.append("Failed"sv);
        if (download.error.has_value() && !download.error->is_empty())
            builder.appendff(" · {}", *download.error);
        if (auto received = received_text(); received.has_value())
            builder.appendff(" · {}", *received);
        return MUST(builder.to_string());
    }
    VERIFY_NOT_REACHED();
}

Optional<String> download_nerd_tooltip_text(WebView::FileDownloader::Download const& download, NerdScope const& consumer, StringView identity_name)
{
    auto scope = NerdScope::from(download.is_private, download.identity_id);
    if (!nerd_scope_includes(consumer, scope))
        return {};

    auto url = download.url;
    if (url.includes_credentials()) {
        url.set_username(""sv);
        url.set_password(""sv);
    }

    StringBuilder builder;
    builder.append(url.serialize());
    builder.appendff("\nSaved to {}", download.destination.string());
    builder.appendff("\nDownload #{} · Identity: {}", download.id, nerd_scope_display_label(scope, identity_name));
    // NB: Downloads recorded before their creation time was kept have none, which is not the start of 1970.
    if (download.created_time.offset_to_epoch() != AK::Duration::zero()) {
        if (auto created = download.created_time.to_string("%Y-%m-%dT%H:%M:%SZ"sv, UnixDateTime::LocalTime::No); !created.is_error())
            builder.appendff("\nCreated {}", created.value());
    }
    return MUST(builder.to_string());
}

String download_status_text(WebView::FileDownloader::Download const& download, DownloadStatusDetail detail)
{
    using DownloadStatus = WebView::FileDownloader::DownloadStatus;

    if (detail == DownloadStatusDetail::Nerd)
        return nerd_download_status_text(download);

    // The progress bar beside the status shows how far along a download is, so the status says only how much of
    // it has arrived, such as "12.4 of 19.3 MB".
    auto downloaded_size_text = [&]() {
        if (download.total_size.has_value() && *download.total_size > 0) {
            auto unit = unit_for_download_size(*download.total_size);
            return MUST(String::formatted("{} of {} {}",
                unitless_download_size_text(min(download.downloaded_size, *download.total_size), unit),
                unitless_download_size_text(*download.total_size, unit),
                unit.suffix));
        }
        return MUST(String::formatted("{} downloaded", download_size_text(download.downloaded_size)));
    };

    switch (download.status) {
    case DownloadStatus::InProgress: {
        if (download.is_waiting_to_retry)
            return MUST(String::formatted("Waiting to retry · {}", downloaded_size_text()));

        StringBuilder builder;
        builder.append(downloaded_size_text());
        if (auto time_remaining = download.estimated_time_remaining(); time_remaining.has_value())
            builder.appendff(" · {}", download_time_remaining_text(*time_remaining));

        return MUST(builder.to_string());
    }
    case DownloadStatus::Paused:
        if (download.error.has_value() && !download.error->is_empty())
            return MUST(String::formatted("Paused · {}", *download.error));
        return MUST(String::formatted("Paused · {}", downloaded_size_text()));
    case DownloadStatus::Completed:
        // NB: A finished download is the one with nothing else to say, so its status is just its size.
        return download_size_text(download.downloaded_size);
    case DownloadStatus::Canceled:
        return "Canceled"_string;
    case DownloadStatus::Failed:
        if (download.error.has_value() && !download.error->is_empty())
            return MUST(String::formatted("Failed · {}", *download.error));
        return "Failed"_string;
    }
    VERIFY_NOT_REACHED();
}

Vector<WebView::FileDownloader::Download const*> recent_downloads_for_popover(ReadonlySpan<WebView::FileDownloader::Download> downloads)
{
    Vector<WebView::FileDownloader::Download const*> visible_downloads;
    visible_downloads.ensure_capacity(AK::min(downloads.size(), max_visible_downloads_in_popover));

    for (size_t i = downloads.size(); i > 0 && visible_downloads.size() < max_visible_downloads_in_popover; --i)
        visible_downloads.append(&downloads[i - 1]);

    return visible_downloads;
}

DownloadsButtonState downloads_button_state(ReadonlySpan<WebView::FileDownloader::Download> downloads)
{
    DownloadsButtonState state;
    state.has_downloads = !downloads.is_empty();

    size_t unknown_active_download_count = 0;
    double known_downloaded_size = 0.0;
    double known_total_size = 0.0;

    for (auto const& download : downloads) {
        switch (download.status) {
        case WebView::FileDownloader::DownloadStatus::InProgress:
            ++state.active_download_count;
            if (download.total_size.has_value() && *download.total_size > 0) {
                known_downloaded_size += AK::min(download.downloaded_size, *download.total_size);
                known_total_size += *download.total_size;
            } else {
                ++unknown_active_download_count;
            }
            break;
        case WebView::FileDownloader::DownloadStatus::Paused:
            ++state.paused_download_count;
            break;
        case WebView::FileDownloader::DownloadStatus::Completed:
            ++state.completed_download_count;
            break;
        case WebView::FileDownloader::DownloadStatus::Canceled:
            break;
        case WebView::FileDownloader::DownloadStatus::Failed:
            ++state.failed_download_count;
            break;
        }
    }

    if (known_total_size > 0.0)
        state.active_download_progress = known_downloaded_size / known_total_size;

    if (state.active_download_count > 0) {
        if (state.active_download_progress.has_value() && unknown_active_download_count == 0) {
            if (state.active_download_count == 1)
                state.tooltip = MUST(String::formatted("Downloading · {}", download_percent_text(*state.active_download_progress)));
            else
                state.tooltip = MUST(String::formatted("{} downloads · {}", state.active_download_count, download_percent_text(*state.active_download_progress)));
        } else {
            state.tooltip = download_count_text(state.active_download_count, "download in progress"sv, "downloads in progress"sv);
        }
    } else if (state.failed_download_count > 0) {
        state.tooltip = download_count_text(state.failed_download_count, "download failed"sv, "downloads failed"sv);
    } else if (state.paused_download_count > 0) {
        state.tooltip = download_count_text(state.paused_download_count, "download paused"sv, "downloads paused"sv);
    } else {
        state.tooltip = "Downloads"_string;
    }

    return state;
}

}
