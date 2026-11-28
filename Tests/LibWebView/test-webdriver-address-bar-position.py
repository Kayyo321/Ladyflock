#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

# The address and search bar position in about:settings: Top in a fresh profile, offered only by a frontend that can
# move the field, saved across a restart, followed live by about:settings in a second window, kept when about:welcome
# or Nerd mode writes its own settings, and leaving Nerd mode alone in turn.
#
# NB: Only the Qt frontend can move its field, so the control is checked in a graphical Qt session, as in
#     test-webdriver-dashboard.py. The headless frontend is only checked for leaving the control out. Where the field
#     ends up in the window, and how it keeps its editing session, is checked by Tests/UI/Qt rather than here.

import argparse
import json
import os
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

# about:settings has no ready marker, so ask for the features and the settings and wait for both to arrive.
WAIT_FOR_SETTINGS = """
    const done = arguments[0];
    let features = false, settings = false;
    document.addEventListener('WebUIMessage', function listener(event) {
        if (event.detail.name === 'loadFeatures') features = true;
        if (event.detail.name === 'loadSettings') settings = true;
        if (!features || !settings) return;
        document.removeEventListener('WebUIMessage', listener);
        done();
    });
    ladybird.sendMessage('loadFeatures');
    ladybird.sendMessage('loadCurrentSettings');
"""

POSITION_CONTROL = """
    const group = document.querySelector('#address-bar-position-group');
    const checked = document.querySelector('input[name="address-bar-position"]:checked');
    return {
        shown: !group.classList.contains('hidden'),
        checked: checked ? checked.value : null,
        labels: [...document.querySelectorAll('#address-bar-position label')].map(label => label.textContent.trim()),
        labelledBy: document.querySelector('#address-bar-position').getAttribute('aria-labelledby'),
        role: document.querySelector('#address-bar-position').getAttribute('role'),
    };
"""

# Records the address bar position changes that reach this page, to see that a change arrives once and on its own.
RECORD_POSITION_CHANGES = """
    window.positionChanges = [];
    document.addEventListener('WebUIMessage', event => {
        if (event.detail.name === 'loadSettings' && Object.hasOwn(event.detail.data, 'addressBarPosition'))
            positionChanges.push(event.detail.data);
    });
"""

WAIT_FOR_POSITION_CHANGES = """
    const done = arguments[0];
    const deadline = Date.now() + 10000;
    (function poll() {
        // NB: Wait a little after the first change, so that a duplicate broadcast would be seen too.
        if (positionChanges.length !== 0) return setTimeout(() => done(positionChanges), 500);
        if (Date.now() > deadline) return done(positionChanges);
        setTimeout(poll, 25);
    })();
"""


class Browser:
    def __init__(self, webdriver_binary, profile, graphical=True):
        env = os.environ.copy()
        arguments = ["--profile-path", profile]
        if graphical:
            if os.uname().sysname != "Darwin":
                env.setdefault("QT_QPA_PLATFORM", "offscreen")
        else:
            arguments.insert(0, "--headless")
        self.process, self.port = helpers["launch_webdriver"](webdriver_binary, *arguments, env=env)
        self.session = None
        try:
            if graphical:
                status, payload, raw = helpers["request"](
                    self.port, "POST", "/session", {"capabilities": {"alwaysMatch": {"ladybird:headless": False}}}
                )
                assert status == 200, raw
                self.session = payload["value"]["sessionId"]
            else:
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

    def switch_to(self, handle):
        self.command("window", {"handle": handle})

    def open_settings(self):
        self.command("url", {"url": "about:settings#appearance"})
        self.wait(WAIT_FOR_SETTINGS)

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


def saved_settings(settings_file):
    try:
        return json.loads(settings_file.read_text())
    except (FileNotFoundError, json.JSONDecodeError):
        return {}


def wait_for_saved(settings_file, predicate, description):
    deadline = time.monotonic() + 10
    while True:
        saved = saved_settings(settings_file)
        if predicate(saved):
            return saved
        assert time.monotonic() < deadline, f"Settings.json did not save {description}: {saved}"
        time.sleep(0.05)


def choose_position(browser, position):
    browser.script(
        "document.querySelector(`input[name=\"address-bar-position\"][value=\"${arguments[0]}\"]`).click();", position
    )


def test_headless_frontend_leaves_the_control_out(webdriver_binary):
    with tempfile.TemporaryDirectory() as profile:
        browser = Browser(webdriver_binary, profile, graphical=False)
        try:
            browser.open_settings()
            control = browser.script(POSITION_CONTROL)
            assert not control["shown"], f"A frontend that can't move its field offered the choice: {control}"
            assert control["checked"] == "top", control
        finally:
            browser.close()


def test_qt_frontend(webdriver_binary):
    with tempfile.TemporaryDirectory() as profile:
        settings_file = Path(profile) / "config" / "Settings.json"

        browser = Browser(webdriver_binary, profile)
        try:
            browser.open_settings()
            control = browser.script(POSITION_CONTROL)
            assert control["shown"], f"The Qt frontend did not offer the address bar position: {control}"
            assert control["checked"] == "top", f"A fresh profile did not have the field at the top: {control}"
            assert control["labels"] == ["Top", "Bottom"], control
            assert control["role"] == "radiogroup" and control["labelledBy"] == "address-bar-position-title", control

            # The settings search finds it by its own words.
            for query in ["address", "search bar", "position", "bottom"]:
                found = browser.script(
                    """
                    const search = document.querySelector('#settings-search');
                    search.value = arguments[0];
                    search.dispatchEvent(new Event('input', {bubbles: true}));
                    const row = document.querySelector('#address-bar-position-group');
                    const found = !row.classList.contains('search-miss')
                        && !row.closest('.card').classList.contains('search-miss');
                    search.value = '';
                    search.dispatchEvent(new Event('input', {bubbles: true}));
                    return found;
                    """,
                    query,
                )
                assert found, f"Searching for {query!r} did not find the address bar position"

            # A second window's about:settings follows a change made in the first one, live and once.
            first_window = browser.current_window()
            second_window = browser.command("window/new", {"type": "window"})["handle"]
            browser.switch_to(second_window)
            browser.open_settings()
            assert browser.script(POSITION_CONTROL)["checked"] == "top"
            browser.script(RECORD_POSITION_CHANGES)

            browser.switch_to(first_window)
            choose_position(browser, "bottom")
            saved = wait_for_saved(settings_file, lambda saved: saved.get("addressBarPosition") == "bottom", "bottom")
            assert saved.get("nerdMode") is False, f"Moving the field turned on Nerd mode: {saved}"

            browser.switch_to(second_window)
            changes = browser.wait(WAIT_FOR_POSITION_CHANGES)
            assert len(changes) == 1, changes
            assert changes[0] == {"addressBarPosition": "bottom"}, f"The move carried other settings: {changes}"
            assert browser.script(POSITION_CONTROL)["checked"] == "bottom", "The second window did not follow"

            # An invalid value from a page is ignored.
            browser.script("ladybird.sendMessage('setAddressBarPosition', 'sideways');")
            browser.script("ladybird.sendMessage('setAddressBarPosition', {position: 'top'});")
            time.sleep(0.5)
            assert saved_settings(settings_file).get("addressBarPosition") == "bottom"
            assert browser.script(POSITION_CONTROL)["checked"] == "bottom"

            # Turning Nerd mode on and off keeps the field where it is, and nothing about the position reaches the page.
            browser.script(RECORD_POSITION_CHANGES)
            browser.script("document.querySelector('#enable-nerd-mode').click();")
            wait_for_saved(settings_file, lambda saved: saved.get("nerdMode") is True, "nerdMode=true")
            browser.script("document.querySelector('#enable-nerd-mode').click();")
            saved = wait_for_saved(settings_file, lambda saved: saved.get("nerdMode") is False, "nerdMode=false")
            assert saved.get("addressBarPosition") == "bottom", f"Nerd mode moved the field: {saved}"
            time.sleep(0.5)
            assert browser.script("return positionChanges;") == []
            assert browser.script(POSITION_CONTROL)["checked"] == "bottom"

            # And moving the field leaves Nerd mode on.
            browser.script("document.querySelector('#enable-nerd-mode').click();")
            wait_for_saved(settings_file, lambda saved: saved.get("nerdMode") is True, "nerdMode=true")
            choose_position(browser, "top")
            saved = wait_for_saved(settings_file, lambda saved: saved.get("addressBarPosition") == "top", "top")
            assert saved.get("nerdMode") is True, f"Moving the field turned Nerd mode off: {saved}"
            choose_position(browser, "bottom")
            saved = wait_for_saved(settings_file, lambda saved: saved.get("addressBarPosition") == "bottom", "bottom")
            assert saved.get("nerdMode") is True, saved

            # about:welcome writes the tab layout, the accent color and Nerd mode, each on its own, and none of them
            # moves the field.
            welcome_window = browser.command("window/new", {"type": "tab"})["handle"]
            browser.switch_to(welcome_window)
            browser.command("url", {"url": "about:welcome"})
            browser.wait(WAIT_FOR_WELCOME)
            browser.script("document.querySelector('input[name=\"tab-layout\"][value=\"sidebar\"]').click();")
            wait_for_saved(
                settings_file,
                lambda saved: saved.get("tabs", {}).get("everythingInSidebar") is True,
                "everythingInSidebar=true",
            )
            browser.script("document.querySelector('input[name=\"color-theme\"][value=\"moss\"]').click();")
            wait_for_saved(
                settings_file,
                lambda saved: saved.get("appearance", {}).get("colorTheme") == "moss",
                "colorTheme=moss",
            )
            browser.script("document.querySelector('#enable-nerd-mode').click();")
            saved = wait_for_saved(settings_file, lambda saved: saved.get("nerdMode") is False, "nerdMode=false")
            assert saved.get("addressBarPosition") == "bottom", f"about:welcome moved the field: {saved}"
            browser.script("document.querySelector('input[name=\"tab-layout\"][value=\"horizontal\"]').click();")
            saved = wait_for_saved(
                settings_file,
                lambda saved: saved.get("tabs", {}).get("verticalTabsEnabled") is False,
                "verticalTabsEnabled=false",
            )
            assert saved.get("addressBarPosition") == "bottom", f"about:welcome moved the field: {saved}"

            browser.switch_to(second_window)
            assert browser.script(POSITION_CONTROL)["checked"] == "bottom"
        finally:
            browser.close()

        # The field is still at the bottom after a restart, and going back to the top is saved too.
        browser = Browser(webdriver_binary, profile)
        try:
            browser.open_settings()
            control = browser.script(POSITION_CONTROL)
            assert control["shown"] and control["checked"] == "bottom", f"The position was lost on restart: {control}"
            choose_position(browser, "top")
            wait_for_saved(settings_file, lambda saved: saved.get("addressBarPosition") == "top", "top")
        finally:
            browser.close()

        browser = Browser(webdriver_binary, profile)
        try:
            browser.open_settings()
            assert browser.script(POSITION_CONTROL)["checked"] == "top", "Top did not survive a restart"
        finally:
            browser.close()

        # A profile with a value this version doesn't know opens with the field at the top.
        saved = saved_settings(settings_file)
        saved["addressBarPosition"] = "middle"
        settings_file.write_text(json.dumps(saved))
        browser = Browser(webdriver_binary, profile)
        try:
            browser.open_settings()
            assert browser.script(POSITION_CONTROL)["checked"] == "top", "An unknown saved position was not the top"
        finally:
            browser.close()


def run_test(webdriver_binary):
    test_headless_frontend_leaves_the_control_out(webdriver_binary)
    test_qt_frontend(webdriver_binary)
    print("PASS: The address bar position is offered on Qt, persists, syncs live, and survives unrelated writes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("webdriver_binary")
    run_test(parser.parse_args().webdriver_binary)
