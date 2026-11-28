#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

# about:crashes in Nerd Mode shows, on each saved report, the process type, the signal or exit status, the exact time in
# UTC and the size of the report (NerdMode.md §5.13). This crashes a real WebContent process so that the browser saves a
# real report, then checks the page's payload and the line it renders from it, before and after Nerd Mode turns on.

import argparse
import os
import re
import runpy
import subprocess
import tempfile
import time

from datetime import datetime
from datetime import timezone
from pathlib import Path

helpers = runpy.run_path(str(Path(__file__).with_name("test-webdriver-delete-session.py")))

WAIT_FOR_SETTINGS = """
    const done = arguments[0];
    document.addEventListener('WebUIMessage', function listener(event) {
        if (event.detail.name !== 'loadSettings') return;
        document.removeEventListener('WebUIMessage', listener);
        done();
    });
    ladybird.sendMessage('loadCurrentSettings');
"""

# Asks about:crashes for its reports again and returns the groups the browser sends.
LOAD_REPORTS = """
    const done = arguments[0];
    document.addEventListener('WebUIMessage', function listener(event) {
        if (event.detail.name !== 'loadReports') return;
        document.removeEventListener('WebUIMessage', listener);
        done(event.detail.data);
    });
    ladybird.sendMessage('loadReports');
"""

WAIT_UNTIL = """
    const done = arguments[0];
    const condition = () => { CONDITION };
    const deadline = Date.now() + 10000;
    (function poll() {
        let result = false;
        try { result = condition(); } catch {}
        if (result) return done(true);
        if (Date.now() > deadline) return done(false);
        setTimeout(poll, 25);
    })();
"""

NERD_LINE = """
    const line = document.querySelector('.report .report-nerd');
    if (!line) return null;
    return { text: line.textContent, shown: !line.hidden && getComputedStyle(line).display !== 'none' };
"""


class Browser:
    def __init__(self, webdriver_binary, profile, environment):
        self.process, self.port = helpers["launch_webdriver"](
            webdriver_binary, "--headless", f"--profile-path={profile}", env=environment
        )
        self.session = None
        try:
            status, payload, raw = helpers["request"](
                self.port,
                "POST",
                "/session",
                {"capabilities": {"alwaysMatch": {"ladybird:headless": True, "ladybird:enableTestHooks": True}}},
            )
            assert status == 200, raw
            self.session = payload["value"]["sessionId"]
            self.command("timeouts", {"script": 30000})
        except BaseException:
            self.close()
            raise

    def command(self, path, body):
        status, payload, raw = helpers["request"](self.port, "POST", f"/session/{self.session}/{path}", body)
        assert status == 200, raw
        return payload["value"]

    def script(self, source, *args):
        return self.command("execute/sync", {"script": source, "args": list(args)})

    def wait(self, source, *args):
        return self.command("execute/async", {"script": source, "args": list(args)})

    def wait_until(self, condition):
        return self.wait(WAIT_UNTIL.replace("CONDITION", condition))

    def switch_to(self, handle):
        self.command("window", {"handle": handle})

    def close(self):
        if self.session is not None:
            helpers["request"](self.port, "DELETE", f"/session/{self.session}")
            self.session = None
        self.process.terminate()
        try:
            self.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()


def wait_for_saved_report(directory):
    deadline = time.monotonic() + helpers["EVENT_TIMEOUT_SECONDS"]
    while True:
        reports = list(directory.glob("*-WebContent-*.txt"))
        if reports and "Stacks may be partial." in reports[0].read_text():
            return reports[0]
        if time.monotonic() >= deadline:
            raise AssertionError("No complete crash report was saved")
        time.sleep(0.05)


def run_test(webdriver_binary):
    with tempfile.TemporaryDirectory(prefix="ladybird-nerd-crashes-") as temporary:
        environment = os.environ.copy()
        for variable, directory in (
            ("XDG_DATA_HOME", "data"),
            ("XDG_CONFIG_HOME", "config"),
            ("XDG_CACHE_HOME", "cache"),
        ):
            environment[variable] = str(Path(temporary) / directory)
        profile = Path(temporary) / "profile"
        browser = Browser(webdriver_binary, profile, environment)
        try:
            browser.command("url", {"url": "data:text/html,<title>crash</title>crash"})
            browser.command("ladybird/crash-current-page", {})
            report = wait_for_saved_report(profile / "data/CrashReports")
            text = report.read_text()
            crashed_at = re.search(r"^Crashed at: (\S+)$", text, re.MULTILINE)
            assert crashed_at is not None, text
            captured_signal = re.search(r"^Captured signal: (.+)$", text, re.MULTILINE)
            assert captured_signal is not None, text

            settings_window = browser.command("window/new", {"type": "tab"})["handle"]
            browser.switch_to(settings_window)
            browser.command("url", {"url": "about:settings#appearance"})
            browser.wait(WAIT_FOR_SETTINGS)
            assert not browser.script("return document.querySelector('#enable-nerd-mode').checked;")

            crashes_window = browser.command("window/new", {"type": "tab"})["handle"]
            browser.switch_to(crashes_window)
            browser.command("url", {"url": "about:crashes"})
            assert browser.wait_until("return document.querySelectorAll('.report').length > 0;"), (
                "about:crashes did not list the saved report"
            )

            # The payload carries each report's details whether or not Nerd Mode is on; only what the report says.
            groups = browser.wait(LOAD_REPORTS)
            assert len(groups) == 1, groups
            reports = groups[0]["reports"]
            assert len(reports) == 1, groups
            details = reports[0]
            assert details["name"] == report.name, details
            assert details["processType"] == "WebContent", details
            assert details["signal"], details
            assert details["signal"] in captured_signal.group(1), (details, captured_signal.group(1))
            assert isinstance(details.get("signalNumber"), int) and details["signalNumber"] > 0, details
            assert "exitCode" not in details, details
            assert details["sizeBytes"] == len(text.encode()), (details, len(text.encode()))
            expected_time = datetime.strptime(crashed_at.group(1), "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc)
            assert details["crashedAt"] == int(expected_time.timestamp() * 1000), (details, crashed_at.group(1))

            line = browser.script(NERD_LINE)
            assert line is not None, "about:crashes has no Nerd Mode line on the report"
            assert not line["shown"], line
            browser.script("window.nerdModeTestMarker = 'still here';")

            for enabled in [True, False]:
                browser.switch_to(settings_window)
                browser.script("document.querySelector('#enable-nerd-mode').click();")
                assert browser.script("return document.querySelector('#enable-nerd-mode').checked;") == enabled

                browser.switch_to(crashes_window)
                condition = "document.documentElement.classList.contains('nerd-mode')"
                assert browser.wait_until(f"return {'' if enabled else '!'}{condition};"), (
                    f"about:crashes did not follow Nerd Mode turning {enabled}"
                )
                assert browser.script("return window.nerdModeTestMarker;") == "still here", (
                    "about:crashes reloaded to follow Nerd Mode"
                )
                line = browser.script(NERD_LINE)
                assert line["shown"] == enabled, line
                if enabled:
                    iso_time = expected_time.strftime("%Y-%m-%dT%H:%M:%S.000Z")
                    signal = f"{details['signal']} ({details['signalNumber']})"
                    size = len(text.encode())
                    size_text = f"{size} B" if size < 1000 else f"{size / 1000:.1f} KB"
                    assert line["text"] == f"WebContent · {signal} · {iso_time} · {size_text}", line
        finally:
            browser.close()

    print("PASS: about:crashes shows each report's process, signal, time and size in Nerd Mode")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("webdriver_binary")
    run_test(parser.parse_args().webdriver_binary)
