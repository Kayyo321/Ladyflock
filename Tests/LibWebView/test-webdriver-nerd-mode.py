#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

# Nerd mode can be turned on from about:welcome, an open about:settings follows it live, the choice survives a restart,
# and the settings search finds it by its own words and by its aliases.

import argparse
import json
import runpy
import subprocess
import tempfile
import time

from pathlib import Path

helpers = runpy.run_path(str(Path(__file__).with_name("test-webdriver-delete-session.py")))

WAIT_FOR_WELCOME = """
    const done = arguments[0];
    const options = document.querySelector('#setup-options');
    if (!options.disabled) return done();
    const observer = new MutationObserver(() => {
        if (options.disabled) return;
        observer.disconnect();
        done();
    });
    observer.observe(options, {attributes: true, attributeFilter: ['disabled']});
"""

# about:settings has no ready marker, so ask for the settings and wait for them to arrive.
WAIT_FOR_SETTINGS = """
    const done = arguments[0];
    document.addEventListener('WebUIMessage', function listener(event) {
        if (event.detail.name !== 'loadSettings') return;
        document.removeEventListener('WebUIMessage', listener);
        done();
    });
    ladybird.sendMessage('loadCurrentSettings');
"""


class Browser:
    def __init__(self, webdriver_binary, profile):
        self.process, self.port = helpers["launch_webdriver"](webdriver_binary, "--headless", "--profile-path", profile)
        self.session = None
        try:
            self.session = helpers["create_session"](self.port)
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

    def current_window(self):
        status, payload, raw = helpers["request"](self.port, "GET", f"/session/{self.session}/window")
        assert status == 200, raw
        return payload["value"]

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


def search_matches(browser, query):
    # Returns which Nerd mode rows the settings search leaves visible for the query.
    return browser.script(
        """
        const search = document.querySelector('#settings-search');
        search.value = arguments[0];
        search.dispatchEvent(new Event('input', {bubbles: true}));
        const visible = id => {
            const row = document.getElementById(id).closest('.card-group');
            return !row.classList.contains('search-miss') && !row.closest('.card').classList.contains('search-miss')
                && !row.closest('.tab-panel').classList.contains('search-miss');
        };
        const result = {appearance: visible('enable-nerd-mode'), memory: visible('memory-nerd-mode')};
        search.value = '';
        search.dispatchEvent(new Event('input', {bubbles: true}));
        return result;
    """,
        query,
    )


def wait_for_saved_nerd_mode(settings_file, expected):
    deadline = time.monotonic() + 10
    while True:
        try:
            saved = json.loads(settings_file.read_text())
        except (FileNotFoundError, json.JSONDecodeError):
            saved = {}
        if saved.get("nerdMode") is expected:
            return
        assert time.monotonic() < deadline, f"Settings.json did not save nerdMode={expected}: {saved}"
        time.sleep(0.05)


def run_test(webdriver_binary):
    with tempfile.TemporaryDirectory() as profile:
        settings_file = Path(profile) / "config" / "Settings.json"

        browser = Browser(webdriver_binary, profile)
        try:
            browser.command("url", {"url": "about:settings#appearance"})
            browser.wait(WAIT_FOR_SETTINGS)
            assert browser.script("""
                return !document.querySelector('#enable-nerd-mode').checked
                    && !document.querySelector('#memory-nerd-mode').checked
                    && document.querySelector('#nerd-mode-customize').hidden;
            """), "Nerd mode was not off in a fresh profile"

            for query in ["nerd", "Nerd Mode", "memory", "telemetry", "CPU", "RAM", "PID"]:
                matches = search_matches(browser, query)
                assert matches["appearance"], f"Searching for {query!r} did not find the Nerd mode setting"
            assert search_matches(browser, "nerd")["memory"], "Searching for 'nerd' did not find the Memory switch"
            assert not any(search_matches(browser, "zzzz-no-such-setting").values())

            settings_window = browser.current_window()
            welcome_window = browser.command("window/new", {"type": "tab"})["handle"]
            browser.command("window", {"handle": welcome_window})
            browser.command("url", {"url": "about:welcome"})
            browser.wait(WAIT_FOR_WELCOME)
            assert not browser.script("return document.querySelector('#enable-nerd-mode').checked;")

            # The open about:settings tab must follow a change made on about:welcome without reloading.
            browser.command("window", {"handle": settings_window})
            browser.script("""
                window.nerdModeChanges = [];
                document.addEventListener('WebUIMessage', event => {
                    if (event.detail.name === 'loadSettings' && Object.hasOwn(event.detail.data, 'nerdMode'))
                        nerdModeChanges.push(event.detail.data);
                });
            """)
            browser.command("window", {"handle": welcome_window})
            browser.script("document.querySelector('#enable-nerd-mode').click();")
            browser.command("window", {"handle": settings_window})
            changes = browser.wait("""
                const done = arguments[0];
                const deadline = Date.now() + 10000;
                (function poll() {
                    // NB: Wait a little after the first change, so that a duplicate broadcast would be seen too.
                    if (nerdModeChanges.length !== 0) return setTimeout(() => done(nerdModeChanges), 500);
                    if (Date.now() > deadline) return done(nerdModeChanges);
                    setTimeout(poll, 25);
                })();
            """)
            assert len(changes) == 1, changes
            assert changes[0] == {"nerdMode": True}, f"A Nerd mode change carried other settings: {changes[0]}"
            assert browser.script("""
                return document.querySelector('#enable-nerd-mode').checked
                    && document.querySelector('#memory-nerd-mode').checked
                    && !document.querySelector('#nerd-mode-customize').hidden;
            """), "about:settings did not follow the change made on about:welcome"

            wait_for_saved_nerd_mode(settings_file, True)

            # Customize… shows only the nerd_mode.* configuration variables on the Advanced tab.
            browser.script("document.querySelector('#nerd-mode-customize').click();")
            shown = browser.wait("""
                const done = arguments[0];
                const deadline = Date.now() + 10000;
                (function poll() {
                    const rows = [...document.querySelectorAll('.config-row')];
                    if (rows.length === 0 && Date.now() < deadline) return setTimeout(poll, 25);
                    done({
                        advancedActive: document.querySelector('#tab-advanced').classList.contains('active'),
                        filter: document.querySelector('#config-filter').value,
                        visible: rows.filter(row => !row.classList.contains('hidden')).map(row => row.querySelector('label').htmlFor),
                    });
                })();
            """)
            assert shown["advancedActive"], shown
            assert shown["filter"] == "nerd_mode", shown
            assert sorted(shown["visible"]) == sorted(
                [
                    "nerd_mode.collect_renderer_stats",
                    "nerd_mode.sample_interval_ms",
                    "nerd_mode.show_address_bar_stats",
                    "nerd_mode.show_tab_badges",
                    "nerd_mode.show_toolbar_strip",
                ]
            ), shown
        finally:
            browser.close()

        browser = Browser(webdriver_binary, profile)
        try:
            browser.command("url", {"url": "about:welcome"})
            browser.wait(WAIT_FOR_WELCOME)
            assert browser.script("return document.querySelector('#enable-nerd-mode').checked;"), (
                "Nerd mode did not survive a restart"
            )

            # Turning it off from the Memory switch on about:settings is saved too.
            browser.command("url", {"url": "about:settings#memory"})
            browser.wait(WAIT_FOR_SETTINGS)
            assert browser.script("return document.querySelector('#memory-nerd-mode').checked;")
            browser.script("document.querySelector('#memory-nerd-mode').click();")
            assert not browser.script("return document.querySelector('#enable-nerd-mode').checked;")
            wait_for_saved_nerd_mode(settings_file, False)
        finally:
            browser.close()

    print("PASS: Nerd mode persists, syncs live between about:welcome and about:settings, and is found by search")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("webdriver_binary")
    run_test(parser.parse_args().webdriver_binary)
