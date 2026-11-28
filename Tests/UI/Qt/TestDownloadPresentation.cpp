/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibURL/URL.h>
#include <UI/Qt/DownloadPresentation.h>
#include <UI/Qt/NerdPresentation.h>

TEST_CASE(time_remaining_text)
{
    auto text = [](i64 seconds) {
        return Ladybird::download_time_remaining_text(AK::Duration::from_seconds(seconds));
    };

    EXPECT_EQ(text(0), "1 second left"_string);
    EXPECT_EQ(text(45), "45 seconds left"_string);
    EXPECT_EQ(text(59), "59 seconds left"_string);

    EXPECT_EQ(text(60), "1 minute left"_string);
    EXPECT_EQ(text(61), "2 minutes left"_string);
    EXPECT_EQ(text(59 * 60), "59 minutes left"_string);

    EXPECT_EQ(text(60 * 60), "1 hour left"_string);
    EXPECT_EQ(text(61 * 60), "1 hour 1 minute left"_string);
    EXPECT_EQ(text(90 * 60), "1 hour 30 minutes left"_string);
    EXPECT_EQ(text(7199), "2 hours left"_string);
    EXPECT_EQ(text(25 * 60 * 60), "25 hours left"_string);
}

TEST_CASE(status_text)
{
    WebView::FileDownloader::Download download {
        .id = 1,
        .is_private = WebView::IsPrivate::No,
        .identity_id = {},
        .url = URL::about_blank(),
        .destination = LexicalPath { "/tmp/file"sv },
        .status = WebView::FileDownloader::DownloadStatus::InProgress,
        .downloaded_size = 12'400'000,
        .total_size = 19'300'000,
        .error = {},
        .can_resume = true,
        .connection_count = 1,
        .bytes_per_second = 862'500,
        .is_waiting_to_retry = false,
        .created_time = {},
    };
    EXPECT_EQ(Ladybird::download_status_text(download), "12.4 of 19.3 MB · 8 seconds left"_string);

    download.total_size = {};
    EXPECT_EQ(Ladybird::download_status_text(download), "12.4 MB downloaded"_string);

    download.status = WebView::FileDownloader::DownloadStatus::Completed;
    download.downloaded_size = 4'200'000;
    EXPECT_EQ(Ladybird::download_status_text(download), "4.2 MB"_string);
    download.downloaded_size = 512;
    EXPECT_EQ(Ladybird::download_status_text(download), "512 bytes"_string);

    download.status = WebView::FileDownloader::DownloadStatus::Failed;
    download.error = "The connection was interrupted"_string;
    EXPECT_EQ(Ladybird::download_status_text(download), "Failed · The connection was interrupted"_string);
}

static WebView::FileDownloader::Download nerd_test_download()
{
    return {
        .id = 42,
        .is_private = WebView::IsPrivate::No,
        .identity_id = {},
        .url = URL::Parser::basic_parse("https://user:secret@downloads.example.com/files/archive.zip?token=1"sv).release_value(),
        .destination = LexicalPath { "/Users/test/Downloads/archive.zip"sv },
        .status = WebView::FileDownloader::DownloadStatus::InProgress,
        .downloaded_size = 48'291'840,
        .total_size = 120'000'000,
        .error = {},
        .can_resume = true,
        .connection_count = 4,
        .bytes_per_second = 14'200'000,
        .is_waiting_to_retry = false,
        .created_time = UnixDateTime::from_seconds_since_epoch(1'795'000'000),
    };
}

TEST_CASE(nerd_status_text_is_only_used_when_asked_for)
{
    using enum Ladybird::DownloadStatusDetail;
    auto download = nerd_test_download();

    // Off: exactly what the popover said before Nerd Mode existed.
    EXPECT_EQ(Ladybird::download_status_text(download), "48.3 of 120.0 MB · 5 seconds left"_string);
    EXPECT_EQ(Ladybird::download_status_text(download, Standard), "48.3 of 120.0 MB · 5 seconds left"_string);

    // On: the exact figures of the transfer.
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "48.3 / 120.0 MB (40.2%) · 14.2 MB/s · 4 conns · Range OK · 5s left"_string);

    download.connection_count = 1;
    download.can_resume = false;
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "48.3 / 120.0 MB (40.2%) · 14.2 MB/s · 1 conn · No range · 5s left"_string);

    // What is not known is left out rather than shown as zero.
    download.connection_count = 0;
    download.bytes_per_second = {};
    download.total_size = {};
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "48.3 MB (48,291,840 B) · No range"_string);

    download.can_resume = true;
    download.total_size = 120'000'000;
    download.is_waiting_to_retry = true;
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "Waiting to retry · 48.3 / 120.0 MB (40.2%) · Range OK"_string);

    download.is_waiting_to_retry = false;
    download.status = WebView::FileDownloader::DownloadStatus::Paused;
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "Paused · 48.3 / 120.0 MB (40.2%) · Range OK"_string);

    // A percentage is rounded down, so a download is at 100.0% only once it has every byte.
    download.status = WebView::FileDownloader::DownloadStatus::InProgress;
    download.downloaded_size = 119'999'999;
    download.bytes_per_second = {};
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "120.0 / 120.0 MB (99.9%) · Range OK"_string);
}

TEST_CASE(nerd_status_text_of_finished_downloads)
{
    using enum Ladybird::DownloadStatusDetail;
    auto download = nerd_test_download();
    download.status = WebView::FileDownloader::DownloadStatus::Completed;
    download.downloaded_size = 125'829'120;
    download.total_size = 125'829'120;

    EXPECT_EQ(Ladybird::download_status_text(download), "125.8 MB"_string);
    // The connections a finished download used are not known, so none are claimed.
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "125.8 MB (125,829,120 B) · Completed"_string);

    download.downloaded_size = 512;
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "512 bytes · Completed"_string);

    download.status = WebView::FileDownloader::DownloadStatus::Failed;
    download.error = "The connection was interrupted"_string;
    download.downloaded_size = 1'048'576;
    EXPECT_EQ(Ladybird::download_status_text(download), "Failed · The connection was interrupted"_string);
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "Failed · The connection was interrupted · 1,048,576 B received"_string);

    download.status = WebView::FileDownloader::DownloadStatus::Canceled;
    download.downloaded_size = 0;
    EXPECT_EQ(Ladybird::download_status_text(download, Nerd), "Canceled"_string);
}

TEST_CASE(compact_time_remaining_text)
{
    auto text = [](i64 seconds) {
        return Ladybird::download_compact_time_remaining_text(AK::Duration::from_seconds(seconds));
    };
    EXPECT_EQ(text(0), "1s left"_string);
    EXPECT_EQ(text(5), "5s left"_string);
    EXPECT_EQ(text(125), "2m 05s left"_string);
    EXPECT_EQ(text(3840), "1h 04m left"_string);
}

TEST_CASE(nerd_tooltip_names_the_download_only_within_its_scope)
{
    auto download = nerd_test_download();
    auto default_scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, {});
    auto private_scope = Ladybird::NerdScope::from(WebView::IsPrivate::Yes, {});
    auto work_scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, "work"sv);

    auto tooltip = Ladybird::download_nerd_tooltip_text(download, default_scope);
    EXPECT(tooltip.has_value());
    EXPECT_EQ(*tooltip,
        "https://downloads.example.com/files/archive.zip?token=1\n"
        "Saved to /Users/test/Downloads/archive.zip\n"
        "Download #42 · Identity: default\n"
        "Created 2026-11-18T11:06:40Z"_string);
    EXPECT(!tooltip->contains("secret"sv));

    EXPECT(!Ladybird::download_nerd_tooltip_text(download, private_scope).has_value());
    EXPECT(!Ladybird::download_nerd_tooltip_text(download, work_scope).has_value());

    download.identity_id = "work"_string;
    EXPECT(!Ladybird::download_nerd_tooltip_text(download, default_scope).has_value());
    tooltip = Ladybird::download_nerd_tooltip_text(download, work_scope);
    EXPECT(tooltip.has_value());
    EXPECT(tooltip->contains("Identity: work"sv));
    // A named identity is named as the user knows it once its name is known.
    tooltip = Ladybird::download_nerd_tooltip_text(download, work_scope, "Work Projects"sv);
    EXPECT(tooltip.has_value());
    EXPECT(tooltip->contains("· Identity: Work Projects\n"sv));
    // The default and private scopes have no name of their own to show.
    EXPECT_EQ(Ladybird::nerd_scope_display_label(default_scope, "Ignored"sv), "default"_string);
    EXPECT_EQ(Ladybird::nerd_scope_display_label(private_scope, "Ignored"sv), "private"_string);

    download.is_private = WebView::IsPrivate::Yes;
    download.identity_id = {};
    download.created_time = {};
    tooltip = Ladybird::download_nerd_tooltip_text(download, private_scope);
    EXPECT(tooltip.has_value());
    EXPECT(tooltip->contains("Identity: private"sv));
    // A download with no recorded creation time says nothing of one.
    EXPECT(!tooltip->contains("Created"sv));
}
