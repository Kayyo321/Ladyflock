/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <LibTest/TestCase.h>
#include <LibURL/URL.h>
#include <LibWebView/HistoryStore.h>
#include <UI/Qt/BookmarksPage.h>
#include <UI/Qt/DownloadsPage.h>
#include <UI/Qt/HistoryPage.h>

using WebView::FileDownloader;
using WebView::IsPrivate;

static Hub::WebUIPageContext page_context(IsPrivate is_private, StringView identity_id, bool persists_history)
{
    return {
        .web_ui_id = 1,
        .document_generation = 1,
        .view_id = 1,
        .browsing_session_id = 1,
        .host = "downloads"_string,
        .is_private = is_private,
        .identity_id = MUST(String::from_utf8(identity_id)),
        .identity_name = {},
        .is_ephemeral = is_private == IsPrivate::Yes,
        .persists_history = persists_history,
    };
}

static FileDownloader::Download download_of(IsPrivate is_private, StringView identity_id)
{
    return {
        .id = 42,
        .is_private = is_private,
        .identity_id = MUST(String::from_utf8(identity_id)),
        .url = URL::about_blank(),
        .destination = LexicalPath { "/tmp/file.bin"sv },
        .status = FileDownloader::DownloadStatus::Completed,
        .downloaded_size = 1024,
        .total_size = 1024,
        .error = {},
        .can_resume = true,
        .connection_count = 0,
        .bytes_per_second = {},
        .is_waiting_to_retry = false,
        .created_time = {},
    };
}

TEST_CASE(download_scope_canonicalizes_the_default_and_private_identities)
{
    // The page context names the session's identity, which a download of the default or private identity leaves empty.
    EXPECT_EQ(Ladybird::DownloadScope::from(page_context(IsPrivate::No, "default"sv, true)), (Ladybird::DownloadScope { IsPrivate::No, {} }));
    EXPECT_EQ(Ladybird::DownloadScope::from(page_context(IsPrivate::No, ""sv, true)), (Ladybird::DownloadScope { IsPrivate::No, {} }));
    EXPECT_EQ(Ladybird::DownloadScope::from(page_context(IsPrivate::Yes, "private"sv, false)), (Ladybird::DownloadScope { IsPrivate::Yes, {} }));
    EXPECT_EQ(Ladybird::DownloadScope::from(page_context(IsPrivate::No, "work"sv, true)), (Ladybird::DownloadScope { IsPrivate::No, "work"_string }));
    // A named identity that keeps nothing, such as a Tor-routed one, is private but keeps its own ID.
    EXPECT_EQ(Ladybird::DownloadScope::from(page_context(IsPrivate::Yes, "tor"sv, false)), (Ladybird::DownloadScope { IsPrivate::Yes, "tor"_string }));
}

TEST_CASE(download_scope_matches_the_complete_owner)
{
    struct Owner {
        IsPrivate is_private;
        StringView identity_id;
    };
    Owner const owners[] = {
        { IsPrivate::No, ""sv },
        { IsPrivate::No, "work"sv },
        { IsPrivate::No, "home"sv },
        { IsPrivate::Yes, ""sv },
        { IsPrivate::Yes, "tor"sv },
    };

    for (auto const& page_owner : owners) {
        auto scope = Ladybird::DownloadScope::from(page_owner.is_private, page_owner.identity_id);
        for (auto const& download_owner : owners) {
            auto download = download_of(download_owner.is_private, download_owner.identity_id);
            auto same = page_owner.is_private == download_owner.is_private && page_owner.identity_id == download_owner.identity_id;
            EXPECT_EQ(scope.includes(download), same);
        }
    }

    // The default identity's page, named by its ID, sees the default identity's downloads and no named identity's.
    auto default_scope = Ladybird::DownloadScope::from(page_context(IsPrivate::No, "default"sv, true));
    EXPECT(default_scope.includes(download_of(IsPrivate::No, ""sv)));
    EXPECT(!default_scope.includes(download_of(IsPrivate::No, "work"sv)));
    EXPECT(!default_scope.includes(download_of(IsPrivate::Yes, ""sv)));
}

TEST_CASE(download_serialization_carries_the_creation_time_and_ranges)
{
    auto download = download_of(IsPrivate::No, ""sv);
    FileDownloader::SegmentProgress const segments[] = {
        { .start_offset = 0, .end_offset = 511, .next_offset = 512 },
        { .start_offset = 512, .end_offset = 1023, .next_offset = 700 },
    };

    auto serialized = Ladybird::serialize_download_for_page(download, segments);
    EXPECT(!serialized.has("createdTime"sv));
    EXPECT_EQ(serialized.get_integer<u64>("id"sv), 42u);

    auto const& serialized_segments = serialized.get_array("segments"sv).value();
    EXPECT_EQ(serialized_segments.size(), 2u);
    EXPECT_EQ(serialized_segments.at(1).as_object().get_integer<u64>("start"sv), 512u);
    EXPECT_EQ(serialized_segments.at(1).as_object().get_integer<u64>("end"sv), 1023u);
    EXPECT_EQ(serialized_segments.at(1).as_object().get_integer<u64>("next"sv), 700u);

    download.created_time = UnixDateTime::from_milliseconds_since_epoch(1'764'285'304'000);
    serialized = Ladybird::serialize_download_for_page(download, {});
    EXPECT_EQ(serialized.get_integer<i64>("createdTime"sv), 1'764'285'304'000);
    EXPECT_EQ(serialized.get_array("segments"sv)->size(), 0u);
}

TEST_CASE(history_serialization_includes_every_ranking_field)
{
    WebView::HistoryEntry entry {
        .url = "https://www.example.com/page"_string,
        .title = "Example"_string,
        .favicon_png = {},
        .visit_count = 14,
        .direct_visit_count = 5,
        .last_visited_time = UnixDateTime::from_milliseconds_since_epoch(1'764'285'304'000),
        .last_qualifying_visit_time = UnixDateTime::from_milliseconds_since_epoch(1'764'285'000'000),
        .last_direct_visit_time = {},
        .decayed_visit_score = 8.42,
        .decayed_direct_score = 3.1,
        .score_updated_at = UnixDateTime::from_milliseconds_since_epoch(1'764'285'300'000),
    };

    auto serialized = Ladybird::serialize_history_entry_for_page(entry);
    EXPECT_EQ(serialized.get_integer<i64>("visitCount"sv), 14);
    EXPECT_EQ(serialized.get_integer<i64>("directVisitCount"sv), 5);
    EXPECT_EQ(serialized.get_double_with_precision_loss("decayedVisitScore"sv), 8.42);
    EXPECT_EQ(serialized.get_double_with_precision_loss("decayedDirectScore"sv), 3.1);
    EXPECT_EQ(serialized.get_integer<i64>("lastQualifyingVisitTime"sv), 1'764'285'000'000);
    EXPECT_EQ(serialized.get_integer<i64>("scoreUpdatedAt"sv), 1'764'285'300'000);
    EXPECT_EQ(serialized.get_string("siteKey"sv), "example.com"_string);

    // A page never reached directly has no last direct visit, which the page leaves out.
    EXPECT(serialized.get("lastDirectVisitTime"sv).has_value());
    EXPECT(serialized.get("lastDirectVisitTime"sv)->is_null());
}

TEST_CASE(private_history_stays_empty)
{
    EXPECT(Ladybird::HistoryPage::may_show_history(page_context(IsPrivate::No, "default"sv, true)));
    EXPECT(Ladybird::HistoryPage::may_show_history(page_context(IsPrivate::No, "work"sv, true)));
    EXPECT(!Ladybird::HistoryPage::may_show_history(page_context(IsPrivate::Yes, "private"sv, false)));
    // Even a private context that claims to keep history shows none.
    EXPECT(!Ladybird::HistoryPage::may_show_history(page_context(IsPrivate::Yes, "private"sv, true)));
    // A named identity that keeps no history has none to show.
    EXPECT(!Ladybird::HistoryPage::may_show_history(page_context(IsPrivate::No, "ephemeral"sv, false)));
}

TEST_CASE(history_store_names_its_storage_backend)
{
    EXPECT_EQ(WebView::HistoryStore::create()->storage_backend_name(), "transient"sv);
    EXPECT_EQ(WebView::HistoryStore::create_disabled()->storage_backend_name(), "disabled"sv);
}

TEST_CASE(bookmark_favicon_stats_count_only_cached_favicons)
{
    HashTable<String> hashes;
    hashes.set("aaaa"_string);
    hashes.set("bbbb"_string);
    hashes.set("missing"_string);

    auto stats = Ladybird::bookmark_favicon_stats(hashes, [](String const& hash) -> Optional<ByteBuffer> {
        if (hash == "aaaa"sv)
            return MUST(ByteBuffer::create_zeroed(100));
        if (hash == "bbbb"sv)
            return MUST(ByteBuffer::create_zeroed(250));
        return {};
    });
    EXPECT_EQ(stats.count, 2u);
    EXPECT_EQ(stats.bytes, 350u);

    auto empty = Ladybird::bookmark_favicon_stats({}, [](String const&) -> Optional<ByteBuffer> { return {}; });
    EXPECT_EQ(empty.count, 0u);
    EXPECT_EQ(empty.bytes, 0u);
}
