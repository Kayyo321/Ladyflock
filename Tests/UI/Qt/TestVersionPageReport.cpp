/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/VersionPage.h>

using namespace Ladybird;

static VersionNerdDiagnostics diagnostics()
{
    VersionNerdDiagnostics diagnostics;
    diagnostics.product = "Ladyflock"_string;
    diagnostics.version = "1.2.3"_string;
    diagnostics.commit = "5153c80df16aa6e42c1f2c8aa0d1d0d6c0f5e2a1"_string;
    diagnostics.build_configuration = "Release"_string;
    diagnostics.release_channel = "nightly"_string;
    diagnostics.platform = "macOS"_string;
    diagnostics.arch = "arm64"_string;
    diagnostics.qt_runtime_version = "6.8.1"_string;
    diagnostics.qt_build_version = "6.8.0"_string;
    diagnostics.gpu_painting = true;
    diagnostics.presentation_gpu_device = "a1b2c3d4e5f60718"_string;
    diagnostics.sandbox_enabled = false;
    diagnostics.uses_sql_database = true;
    diagnostics.scope = "Named identity"_string;
    diagnostics.identity = "work-identity"_string;
    diagnostics.profile_identifier = "work-profile"_string;
    diagnostics.data_directory = "/Users/someone/Library/Application Support/Ladyflock"_string;
    diagnostics.config_directory = "/Users/someone/Library/Preferences/Ladyflock"_string;
    diagnostics.executable_path = "/Users/someone/Build/Ladyflock.app/Contents/MacOS/Ladyflock"_string;
    diagnostics.command_line = "Ladyflock --profile-path /Users/someone/p https://user:secret@example.com/a?token=abc"_string;
    diagnostics.live_summary = "1.12 GB RAM · 14.2% CPU · 14 processes"_string;
    diagnostics.process_breakdown = "6 WebContent, 2 RequestServer, 1 Compositor"_string;
    diagnostics.tabs = "9 (7 loaded, 1 not loaded, 1 discarded)"_string;
    return diagnostics;
}

TEST_CASE(the_default_system_report_is_safe_to_share)
{
    auto report = version_system_report(diagnostics(), IncludeLocalDetails::No);

    EXPECT(report.starts_with_bytes("Ladyflock 1.2.3 (5153c80df16aa6e42c1f2c8aa0d1d0d6c0f5e2a1)\n"sv));
    EXPECT(report.contains("Build: Release"sv));
    EXPECT(report.contains("Qt: 6.8.1 (built with 6.8.0)"sv));
    EXPECT(report.contains("Painting: GPU"sv));
    EXPECT(report.contains("Sandbox: Disabled"sv));
    EXPECT(report.contains("Scope: Named identity"sv));
    EXPECT(report.contains("Browser: 1.12 GB RAM · 14.2% CPU · 14 processes"sv));
    EXPECT(report.contains("Processes: 6 WebContent, 2 RequestServer, 1 Compositor"sv));

    // Nothing that identifies the computer, its user, or a URL they passed.
    for (auto local : { "/Users/"sv, "someone"sv, "--profile-path"sv, "secret"sv, "token"sv, "example.com"sv, "work-profile"sv, "a1b2c3d4e5f60718"sv, "work-identity"sv, "Command line"sv })
        EXPECT(!report.contains(local));
}

TEST_CASE(local_details_are_included_only_when_chosen)
{
    auto report = version_system_report(diagnostics(), IncludeLocalDetails::Yes);

    EXPECT(report.contains("Profile: work-profile"sv));
    EXPECT(report.contains("Identity: work-identity"sv));
    EXPECT(report.contains("Data directory: /Users/someone/Library/Application Support/Ladyflock"sv));
    EXPECT(report.contains("Executable path: /Users/someone/Build/Ladyflock.app/Contents/MacOS/Ladyflock"sv));
    EXPECT(report.contains("Presentation GPU: a1b2c3d4e5f60718"sv));
    EXPECT(report.contains("Command line: Ladyflock --profile-path"sv));
}

TEST_CASE(figures_that_are_absent_are_left_out)
{
    auto partial = diagnostics();
    partial.live_summary = {};
    partial.process_breakdown = {};
    partial.presentation_gpu_device = {};
    partial.release_channel = {};
    partial.qt_build_version = partial.qt_runtime_version;

    auto report = version_system_report(partial, IncludeLocalDetails::Yes);
    EXPECT(!report.contains("Browser:"sv));
    EXPECT(!report.contains("Processes:"sv));
    EXPECT(!report.contains("Presentation GPU"sv));
    EXPECT(!report.contains("Channel:"sv));
    EXPECT(report.contains("Qt: 6.8.1\n"sv));
    EXPECT(!report.ends_with_bytes("\n"sv));
}
