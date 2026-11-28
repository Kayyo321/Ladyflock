/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/LexicalPath.h>
#include <AK/ScopeGuard.h>
#include <LibCore/EventLoop.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibFileSystem/FileSystem.h>
#include <LibTest/TestCase.h>
#include <LibURL/Parser.h>
#include <LibWebCommon/WebView/Utilities.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/AddressBarNerdStats.h>
#include <UI/Qt/SiteSettingsPopover.h>

#include <QCheckBox>
#include <QFont>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QTimer>

static ByteString settings_path()
{
    return LexicalPath::join(Core::StandardPaths::tempfile_directory(), ByteString::formatted("test-site-popover-{}.json", Core::System::getpid())).string();
}

static void remove_settings()
{
    if (FileSystem::exists(settings_path()))
        MUST(FileSystem::remove(settings_path(), FileSystem::RecursionMode::Disallowed));
}

static Ladybird::SiteSettingsPopover::Site site_for(String host = "example.com"_string, bool is_private = false)
{
    return {
        .origin = URL::Origin { "https"_string, URL::Host { host }, {} },
        .host_for_settings = move(host),
        .is_private = is_private,
        .favicon = {},
        .content_blocking = {},
        .permissions = {},
        .technical = {},
    };
}

static QCheckBox& force_dark_switch(Ladybird::SiteSettingsPopover& popover)
{
    for (auto* widget : popover.findChildren<QCheckBox*>()) {
        if (widget->accessibleName() == "Force dark mode on this site")
            return *widget;
    }
    VERIFY_NOT_REACHED();
}

static QPushButton& reset_button(Ladybird::SiteSettingsPopover& popover)
{
    for (auto* widget : popover.findChildren<QPushButton*>()) {
        if (widget->text() == "Reset permissions")
            return *widget;
    }
    VERIFY_NOT_REACHED();
}

TEST_CASE(force_dark_switch_saves_explicit_choices_and_observes_changes)
{
    remove_settings();
    ScopeGuard cleanup { remove_settings };
    auto settings = WebView::Settings::create(settings_path());
    Ladybird::SiteSettingsPopover popover(nullptr, settings);
    popover.set_site(site_for());
    auto& toggle = force_dark_switch(popover);
    EXPECT(toggle.isEnabled());
    EXPECT(!toggle.isChecked());
    EXPECT(!reset_button(popover).isEnabled());
    toggle.click();
    EXPECT(settings.force_dark_for_host("example.com"sv));
    toggle.click();
    EXPECT_EQ(settings.content_settings().force_dark_per_host.get("example.com"sv), false);
    EXPECT(reset_button(popover).isEnabled());
    settings.set_force_dark_for_host("example.com"_string, true);
    EXPECT(toggle.isChecked());
    reset_button(popover).click();
    EXPECT(!toggle.isChecked());
    EXPECT(!settings.content_settings().force_dark_per_host.contains("example.com"sv));
    EXPECT(!reset_button(popover).isEnabled());
}

TEST_CASE(private_site_controls_apply_saved_choices_without_changing_them)
{
    remove_settings();
    ScopeGuard cleanup { remove_settings };
    auto settings = WebView::Settings::create(settings_path());
    settings.set_force_dark_for_host("example.com"_string, true);
    settings.add_autoplay_site_filter("https://example.com"_string, Web::HTML::AutoplayPolicy::AllowAudioAndVideo);
    Ladybird::SiteSettingsPopover popover(nullptr, settings);
    popover.set_site(site_for("example.com"_string, true));
    auto& toggle = force_dark_switch(popover);
    EXPECT(!toggle.isEnabled());
    EXPECT(toggle.isChecked());
    toggle.click();
    reset_button(popover).click();
    EXPECT_EQ(settings.content_settings().force_dark_per_host.get("example.com"sv), true);
}

TEST_CASE(blob_site_uses_the_default_without_changing_its_origin_host_override)
{
    remove_settings();
    ScopeGuard cleanup { remove_settings };
    auto settings = WebView::Settings::create(settings_path());
    settings.set_force_dark_for_host("example.com"_string, true);
    Ladybird::SiteSettingsPopover popover(nullptr, settings);
    popover.set_site(site_for());
    EXPECT(force_dark_switch(popover).isChecked());
    auto url = URL::Parser::basic_parse("blob:https://example.com/1234"sv).release_value();
    auto site = site_for();
    site.origin = url.origin();
    site.host_for_settings = WebView::host_for_settings(url);
    popover.set_site(move(site));
    auto& toggle = force_dark_switch(popover);
    EXPECT(!toggle.isEnabled());
    EXPECT(!toggle.isChecked());
    EXPECT(!reset_button(popover).isEnabled());
    toggle.click();
    EXPECT_EQ(settings.content_settings().force_dark_per_host.get("example.com"sv), true);

    settings.add_autoplay_site_filter("https://example.com"_string, Web::HTML::AutoplayPolicy::AllowAudioAndVideo);
    EXPECT(reset_button(popover).isEnabled());
    reset_button(popover).click();
    EXPECT(settings.autoplay_settings().site_filters.is_empty());
    EXPECT_EQ(settings.content_settings().force_dark_per_host.get("example.com"sv), true);

    auto content = settings.content_settings();
    content.enable_force_dark = true;
    settings.set_content_settings(move(content));
    EXPECT(toggle.isChecked());
    EXPECT(!toggle.isEnabled());
    EXPECT_EQ(settings.content_settings().force_dark_per_host.size(), 1u);
}

TEST_CASE(canceling_autoplay_does_not_reset_force_dark)
{
    remove_settings();
    ScopeGuard cleanup { remove_settings };
    auto settings = WebView::Settings::create(settings_path());
    settings.set_force_dark_for_host("example.com"_string, true);
    Core::EventLoop event_loop;
    Ladybird::SiteSettingsPopover popover(nullptr, settings);
    popover.set_site(site_for());
    popover.show();
    QPushButton* autoplay = nullptr;
    for (auto* button : popover.findChildren<QPushButton*>()) {
        if (button->objectName() == "LadybirdPopoverValueButton")
            autoplay = button;
    }
    VERIFY(autoplay);
    bool closed_menu = false;
    QTimer::singleShot(0, &popover, [&] {
        auto* menu = popover.findChild<QMenu*>();
        EXPECT(menu);
        if (!menu)
            return;
        closed_menu = true;
        menu->close();
    });
    autoplay->click();
    EXPECT(closed_menu);
    EXPECT_EQ(settings.content_settings().force_dark_per_host.get("example.com"sv), true);
    EXPECT(force_dark_switch(popover).isChecked());
}

// Nerd Mode's Technical details section (NerdMode.md §5.5).

static Ladybird::SiteTechnicalDetails technical_details()
{
    Ladybird::SiteTechnicalDetails details;
    auto& tab = details.tab;
    tab.title = "Example"_string;
    tab.url = "https://example.com/"_string;
    tab.scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, ""sv);
    tab.lifecycle = Ladybird::NerdTabLifecycle::Loaded;
    tab.is_visible = true;
    tab.pid = 41202;
    tab.child_id = 7;
    tab.device_pixel_ratio = 2;
    tab.zoom_level = 1;

    WebView::TabPerformanceStats performance;
    performance.memory_bytes = 64'200'000;
    performance.peak_memory_bytes = 81'000'000;
    performance.cpu_percent = 3.4;
    performance.frames_per_second = 60;
    tab.performance = performance;

    WebView::TabNavigationStats navigation;
    navigation.http_status_code = 200;
    navigation.http_protocol = "h2"_string;
    navigation.cache_state = Requests::CacheState::NotCached;
    navigation.tls_version = "TLSv1.3"_string;
    navigation.tls_cipher_suite = "TLS_AES_256_GCM_SHA384"_string;
    navigation.dns_mode = "System"_string;
    Requests::RequestTimingInfo timing;
    timing.domain_lookup_start_microseconds = 1'000;
    timing.domain_lookup_end_microseconds = 13'000;
    timing.connect_start_microseconds = 13'000;
    timing.secure_connect_start_microseconds = 37'000;
    timing.connect_end_microseconds = 68'000;
    timing.request_start_microseconds = 68'000;
    timing.response_start_microseconds = 253'000;
    timing.response_end_microseconds = 413'000;
    timing.encoded_body_size = 1'200'000;
    navigation.document_timing = timing;
    navigation.encoded_body_bytes = 3'400'000;
    tab.navigation = navigation;

    WebView::RendererNerdStats renderer;
    renderer.dom_node_count = 1842;
    renderer.gc_live_cell_bytes = 18'000'000;
    renderer.gc_external_bytes = 400'000;
    renderer.quirks_mode = "Standards"_string;
    renderer.character_encoding = "UTF-8"_string;
    renderer.viewport_css_size = { 1440, 900 };
    tab.renderer = renderer;

    Compositing::CompositorFrameStats compositor;
    compositor.layer_count = 7;
    compositor.uses_gpu_rasterization = true;
    tab.compositor = compositor;
    tab.blocked_request_count = 6;

    details.origin = "https://example.com:443"_string;
    details.process_policy = WebView::TabProcesses::PerOrigin;
    details.blocked_resources = {
        { "ads.example"_string, "script"_string },
        { "track.example"_string, "script"_string },
        { "cdn.example"_string, "image"_string },
    };
    return details;
}

static Optional<String> row_value(Vector<Ladybird::NerdTooltipRow> const& rows, StringView label)
{
    for (auto const& row : rows) {
        if (row.label == label)
            return row.value;
    }
    return {};
}

TEST_CASE(technical_detail_rows_list_every_measured_figure_in_order)
{
    auto rows = Ladybird::site_technical_detail_rows(technical_details());
    Vector<StringView> labels;
    for (auto const& row : rows)
        labels.append(row.label);
    EXPECT_EQ(labels, (Vector<StringView> { "Protocol"sv, "TLS"sv, "Origin / ID"sv, "Process"sv, "Resources"sv, "Engine"sv, "Viewport"sv, "Blocking"sv }));

    EXPECT_EQ(row_value(rows, "Protocol"sv), "HTTP/2 (ALPN h2) · 200 OK · Cache: Miss"sv);
    EXPECT_EQ(row_value(rows, "TLS"sv), "TLS 1.3 · TLS_AES_256_GCM_SHA384"sv);
    EXPECT_EQ(row_value(rows, "Origin / ID"sv), "https://example.com:443 · Identity: default · DNS: System"sv);
    EXPECT_EQ(row_value(rows, "Process"sv), "PID 41202 · PerOrigin policy"sv);
    EXPECT_EQ(row_value(rows, "Resources"sv), "64.2 MB RAM (Peak 81.0 MB) · 3.4% CPU · 60 FPS"sv);
    EXPECT_EQ(row_value(rows, "Engine"sv), "1,842 DOM · 18.4 MB GC (shared heap) · 7 Layers (GPU) · Standards · UTF-8"sv);
    EXPECT_EQ(row_value(rows, "Viewport"sv), "1440×900 CSS px (2880×1800 dev · 2.0x DPR · 100% zoom)"sv);
    // NB: The blocked list keeps each host and kind once, so its kinds count distinct sources, not requests.
    EXPECT_EQ(row_value(rows, "Blocking"sv), "6 requests blocked (distinct sources: 2 script, 1 image)"sv);
}

TEST_CASE(blocked_counts_mean_the_same_on_every_surface)
{
    // One tracker blocked 37 times is one entry of the blocked list, and 37 requests.
    WebView::ContentBlockingSnapshot blocking;
    blocking.state = WebView::ContentBlockingState::Enabled;
    blocking.blocked_resources = { { "track.example"_string, "script"_string } };
    blocking.blocked_request_count = 37;
    EXPECT_EQ(Ladybird::site_blocked_row_count_text(blocking, false), "1"_string);
    EXPECT_EQ(Ladybird::site_blocked_list_count_text(blocking, false), "1"_string);
    EXPECT_EQ(Ladybird::site_blocked_row_count_text(blocking, true), "37 requests"_string);
    EXPECT_EQ(Ladybird::site_blocked_list_count_text(blocking, true), "1 distinct"_string);

    // The Blocking row and the address bar's tooltip give the same number of requests, in the same words.
    auto details = technical_details();
    details.tab.blocked_request_count = 37;
    details.blocked_resources = blocking.blocked_resources;
    auto blocking_row = row_value(Ladybird::site_technical_detail_rows(details), "Blocking"sv);
    VERIFY(blocking_row.has_value());
    EXPECT(blocking_row->starts_with_bytes(Ladybird::nerd_blocked_requests_text(37)));
    EXPECT_EQ(*blocking_row, "37 requests blocked (distinct sources: 1 script)"_string);

    details.tab.blocked_request_count = 1;
    EXPECT_EQ(row_value(Ladybird::site_technical_detail_rows(details), "Blocking"sv), "1 request blocked (distinct sources: 1 script)"sv);

    // A full list may leave out distinct entries, which the figure says.
    blocking.blocked_resources.clear();
    for (size_t i = 0; i < 100; ++i)
        blocking.blocked_resources.append({ MUST(String::formatted("host{}.example", i)), "image"_string });
    blocking.blocked_request_count = 1'200;
    EXPECT_EQ(Ladybird::site_blocked_row_count_text(blocking, true), "1,200 requests"_string);
    EXPECT_EQ(Ladybird::site_blocked_list_count_text(blocking, true), "≥100 distinct"_string);
}

TEST_CASE(technical_detail_rows_omit_what_was_not_measured)
{
    auto details = technical_details();
    details.tab.navigation->tls_version.clear();
    details.tab.navigation->tls_cipher_suite.clear();
    details.tab.renderer.clear();
    details.tab.compositor.clear();
    details.tab.blocked_request_count.clear();
    auto rows = Ladybird::site_technical_detail_rows(details);
    EXPECT(!row_value(rows, "TLS"sv).has_value());
    EXPECT(!row_value(rows, "Engine"sv).has_value());
    EXPECT(!row_value(rows, "Viewport"sv).has_value());
    EXPECT(!row_value(rows, "Blocking"sv).has_value());

    // A page that is not from a website, such as about:version, only has what was measured of its document.
    Ladybird::SiteTechnicalDetails page;
    page.tab.scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, ""sv);
    page.tab.lifecycle = Ladybird::NerdTabLifecycle::Loaded;
    page.tab.pid = 512;
    rows = Ladybird::site_technical_detail_rows(page);
    EXPECT_EQ(rows.size(), 2u);
    EXPECT_EQ(row_value(rows, "Origin / ID"sv), "Identity: default"sv);
    EXPECT_EQ(row_value(rows, "Process"sv), "PID 512 · PerOrigin policy"sv);
}

TEST_CASE(technical_detail_rows_mark_shared_partial_and_unusual_figures)
{
    auto details = technical_details();
    details.tab.performance->other_tabs_sharing_processes = 2;
    details.tab.performance->is_partial = true;
    details.tab.navigation->http_status_code = 999;
    details.tab.navigation->http_protocol = "spdy/3"_string;
    details.tab.navigation->cache_state = Requests::CacheState::Validated;
    details.tab.scope = Ladybird::NerdScope::from(WebView::IsPrivate::Yes, "work"sv);
    details.tab.blocked_request_count = 0;
    auto rows = Ladybird::site_technical_detail_rows(details);
    EXPECT_EQ(row_value(rows, "Resources"sv), "≥64.2 MB* RAM (Peak 81.0 MB) · ≥3.4%* CPU · 60 FPS"sv);
    EXPECT_EQ(row_value(rows, "Protocol"sv), "spdy/3 · 999 · Cache: Revalidated"sv);
    EXPECT_EQ(row_value(rows, "Origin / ID"sv), "https://example.com:443 · Identity: private · DNS: System"sv);
    EXPECT_EQ(row_value(rows, "Blocking"sv), "Nothing blocked"sv);

    details.tab.lifecycle = Ladybird::NerdTabLifecycle::Discarded;
    EXPECT_EQ(row_value(Ladybird::site_technical_detail_rows(details), "Process"sv), "No live renderer"sv);
    EXPECT_EQ(Ladybird::site_technical_process_policy_label(WebView::TabProcesses::PerTabWithoutSiteIsolation), "PerTab policy without site isolation"sv);
}

TEST_CASE(technical_transfer_summary_and_diagnostics)
{
    auto details = technical_details();
    EXPECT_EQ(Ladybird::site_technical_transfer_summary(*details.tab.navigation), "412 ms total · 1.2 MB document · 3.4 MB all responses"sv);
    details.tab.navigation->decoded_bytes = 5'100'000;
    details.tab.navigation->is_partial = true;
    EXPECT_EQ(Ladybird::site_technical_transfer_summary(*details.tab.navigation), "412 ms total · 1.2 MB document · ≥3.4 MB all responses · 5.1 MB decoded"sv);
    EXPECT(!Ladybird::site_technical_transfer_summary(WebView::TabNavigationStats {}).has_value());

    auto text = Ladybird::site_technical_diagnostics_text(details);
    EXPECT(text.starts_with_bytes("Technical details\nProtocol: HTTP/2 (ALPN h2) · 200 OK · Cache: Miss\n"sv));
    EXPECT(text.contains("Timing: DNS 12 ms, TCP 24 ms, TLS 31 ms, time to first byte 185 ms, body 160 ms; 412 ms in all"sv));
    EXPECT(text.contains("URL: https://example.com/"sv));
}

static QWidget* technical_section(Ladybird::SiteSettingsPopover& popover)
{
    for (auto* widget : popover.findChildren<QWidget*>()) {
        if (widget->accessibleName() == "Technical details" && !widget->parentWidget()->isHidden())
            return widget;
    }
    return nullptr;
}

static QLabel* technical_value(Ladybird::SiteSettingsPopover& popover, QString const& label)
{
    for (auto* widget : popover.findChildren<QLabel*>()) {
        if (!widget->isHidden() && widget->accessibleName().startsWith(label + ": "))
            return widget;
    }
    return nullptr;
}

static QPushButton* copy_diagnostics_link(Ladybird::SiteSettingsPopover& popover)
{
    for (auto* widget : popover.findChildren<QPushButton*>()) {
        if (widget->text() == "Copy diagnostics" && !widget->parentWidget()->isHidden())
            return widget;
    }
    return nullptr;
}

TEST_CASE(technical_details_show_only_in_nerd_mode)
{
    remove_settings();
    ScopeGuard cleanup { remove_settings };
    auto settings = WebView::Settings::create(settings_path());
    Ladybird::SiteSettingsPopover popover(nullptr, settings);

    auto site = site_for();
    site.technical = technical_details();
    popover.set_site(move(site));
    auto* section = technical_section(popover);
    VERIFY(section);
    EXPECT(section->isHidden());
    EXPECT(copy_diagnostics_link(popover)->isHidden());

    settings.set_nerd_mode(true);
    site = site_for();
    site.technical = technical_details();
    popover.set_site(move(site));
    EXPECT(!section->isHidden());
    EXPECT(!copy_diagnostics_link(popover)->isHidden());
    auto* process = technical_value(popover, "Process");
    VERIFY(process);
    // A default-scope tab with a live process links to it in the Task Manager, by its child ID.
    EXPECT(process->text().contains("<a href"));
    Optional<u64> opened;
    popover.on_open_task_manager = [&](u64 child_id) { opened = child_id; };
    emit process->linkActivated("task-manager");
    EXPECT_EQ(opened, 7u);

    // Turning Nerd Mode off removes the section at once.
    settings.set_nerd_mode(false);
    EXPECT(section->isHidden());
    EXPECT(copy_diagnostics_link(popover)->isHidden());
}

TEST_CASE(technical_details_never_link_a_private_tab_to_the_task_manager)
{
    remove_settings();
    ScopeGuard cleanup { remove_settings };
    auto settings = WebView::Settings::create(settings_path());
    settings.set_nerd_mode(true);
    Ladybird::SiteSettingsPopover popover(nullptr, settings);
    auto site = site_for("example.com"_string, true);
    site.technical = technical_details();
    site.technical->tab.scope = Ladybird::NerdScope::from(WebView::IsPrivate::Yes, ""sv);
    popover.set_site(move(site));
    auto* process = technical_value(popover, "Process");
    VERIFY(process);
    EXPECT(!process->text().contains("<a"));
    EXPECT(process->text().startsWith("PID 41202"));

    // Nor a named identity's, whose Task Manager would show the other sessions' processes.
    auto details = technical_details();
    details.tab.scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, "work"sv);
    popover.set_technical_details(details);
    EXPECT(!technical_value(popover, "Process")->text().contains("<a"));
}

TEST_CASE(technical_details_keep_their_size_between_samples)
{
    remove_settings();
    ScopeGuard cleanup { remove_settings };
    auto settings = WebView::Settings::create(settings_path());
    settings.set_nerd_mode(true);
    Ladybird::SiteSettingsPopover popover(nullptr, settings);
    popover.update_chrome_style(popover.palette());
    auto site = site_for();
    site.technical = technical_details();
    popover.set_site(move(site));
    auto size = popover.size();

    // Every live readout uses tabular numerals, which the popover's style sheet leaves alone.
    auto* resources = technical_value(popover, "Resources");
    VERIFY(resources);
    EXPECT_EQ(resources->font().featureValue(QFont::Tag("tnum")), 1u);
    auto width = resources->width();

    auto details = technical_details();
    details.tab.performance->memory_bytes = 1'264'200'000;
    details.tab.performance->cpu_percent = 103.7;
    details.tab.renderer->dom_node_count = 118'420;
    popover.set_technical_details(details);
    EXPECT_EQ(popover.size(), size);
    EXPECT_EQ(resources->width(), width);
    EXPECT(resources->toolTip().contains("1.3 GB RAM"));

    // A figure that goes away takes its row with it, and the section shrinks.
    details.tab.renderer.clear();
    popover.set_technical_details(details);
    EXPECT(!technical_value(popover, "Viewport"));
    EXPECT(popover.size().height() < size.height());

    // Navigating away clears what was shown of the old document.
    popover.tab_did_commit_navigation();
    EXPECT(technical_section(popover)->isHidden());
}

TEST_CASE(page_without_site_shows_its_own_measurements)
{
    remove_settings();
    ScopeGuard cleanup { remove_settings };
    auto settings = WebView::Settings::create(settings_path());
    settings.set_nerd_mode(true);
    Ladybird::SiteSettingsPopover popover(nullptr, settings);
    popover.set_page_without_site("Version", "Ladyflock pages have no site settings.", {});
    Ladybird::SiteTechnicalDetails page;
    page.tab.scope = Ladybird::NerdScope::from(WebView::IsPrivate::No, ""sv);
    page.tab.lifecycle = Ladybird::NerdTabLifecycle::Loaded;
    page.tab.pid = 512;
    popover.set_technical_details(page);
    auto* section = technical_section(popover);
    VERIFY(section);
    EXPECT(!section->isHidden());
    EXPECT(technical_value(popover, "Process"));
    EXPECT(!technical_value(popover, "Protocol"));
    EXPECT(popover.is_showing_technical_details());
}
