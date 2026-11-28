#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

# The built-in system pages that the Hub answers (about:privacy, about:support, about:crashes, about:certificate and
# about:addons) show their Nerd Mode details as soon as Nerd Mode turns on, and hide them when it turns off, without
# reloading (NerdMode.md §5.12, §5.13, §6). about:support keeps the sections the user collapsed.

import argparse
import runpy
import subprocess
import tempfile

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

# Waits until the condition, given as the body of a function, holds, and returns whether it did. The condition is put
# into the script's source, as the pages' content security policy may not allow building a function from a string.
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

# Each page, what shows it has loaded, and what shows its Nerd Mode details are on screen.
PAGES = {
    "privacy": {
        "loaded": "return document.querySelector('#identity').children.length > 0"
        " && document.querySelector('#raw-policy').children.length > 0;",
        "nerd_shown": """
            const section = document.querySelector('#raw-policy-section');
            const first = document.querySelector('body > section');
            return getComputedStyle(section).display !== 'none' && first.id === 'capture-section';
        """,
        "nerd_hidden": """
            const section = document.querySelector('#raw-policy-section');
            const sections = [...document.querySelectorAll('body > section')].map(node => node.id);
            return getComputedStyle(section).display === 'none'
                && sections.join(',') === 'identity-section,network-section,raw-policy-section,controls-section,capture-section';
        """,
    },
    "support": {
        "loaded": "return document.querySelector('#report').textContent.length > 0;",
        "nerd_shown": """
            return getComputedStyle(document.querySelector('#diagnostics').closest('.card')).display !== 'none'
                && document.querySelector('#diagnostics dl').children.length > 0
                && document.querySelector('#full-report').open;
        """,
        "nerd_hidden": """
            return getComputedStyle(document.querySelector('#diagnostics').closest('.card')).display === 'none'
                && !document.querySelector('#full-report').open;
        """,
    },
    "crashes": {
        "loaded": "return !document.querySelector('#empty').classList.contains('hidden')"
        " || document.querySelectorAll('.report').length > 0;",
        "nerd_shown": "return document.documentElement.classList.contains('nerd-mode');",
        "nerd_hidden": "return !document.documentElement.classList.contains('nerd-mode');",
    },
    "certificate": {
        "loaded": "return document.querySelector('#status').hidden;",
        "nerd_shown": "return document.documentElement.classList.contains('nerd-mode');",
        "nerd_hidden": "return !document.documentElement.classList.contains('nerd-mode')"
        " && getComputedStyle(document.querySelector('#fingerprint-details')).display === 'none';",
    },
    "addons": {
        "loaded": "return !document.querySelector('#installed').textContent.includes('Loading extensions');",
        "nerd_shown": "return document.documentElement.classList.contains('nerd-mode');",
        "nerd_hidden": "return !document.documentElement.classList.contains('nerd-mode');",
    },
}

# An extension as about:addons hears of it, to check what Nerd Mode adds to its card against the support matrix.
ADDON_FIXTURE = {
    "extensions_enabled": True,
    "enable_public_amo_catalog": False,
    "support_matrix": {
        "manifest_keys": ["manifest_version", "name", "version", "permissions"],
        "permissions": ["storage", "tabs"],
        "api_methods": [],
        "tested_versions": [{"addon_id": "fixture@example.test", "version": "1.0", "sha256": ""}],
    },
    "extensions": [
        {
            "extension_id": "fixture@example.test",
            "uuid": "00000000-0000-0000-0000-000000000000",
            "name": "Fixture",
            "version": "1.0",
            "enabled": True,
            "allow_all_sites": True,
            "verified_signature": False,
            "has_options": False,
            "can_check_update": False,
            "host_permissions": ["https://example.test/*"],
            "granted_hosts": [],
            "revoked_hosts": [],
            "compatibility_status": "Tested in Ladyflock",
            "source": "unpacked",
            "manifest_version": 2,
            "api_permissions": ["storage", "tabs", "cookies", "https://example.test/*"],
            "optional_api_permissions": [],
            "optional_host_permission_count": 0,
            "manifest_keys": ["manifest_version", "name", "version", "permissions", "omnibox"],
            "has_background": True,
            "has_action": False,
            "has_sidebar": False,
        }
    ],
}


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


def check_addon_card(browser, nerd_mode):
    # The card always carries the details, and Nerd Mode only shows them.
    browser.script(
        "document.dispatchEvent(new CustomEvent('WebUIMessage', {detail: {name: 'installedExtensions', data: arguments[0]}}));",
        ADDON_FIXTURE,
    )
    card = browser.script("""
        const details = document.querySelector('[data-extension="fixture@example.test"] .nerd-extension');
        if (!details) return null;
        return {
            shown: getComputedStyle(details).display !== 'none',
            text: details.textContent,
            badges: [...details.querySelectorAll('.nerd-badge')].map(node => node.textContent),
        };
    """)
    assert card is not None, "about:addons has no Nerd Mode details on the extension's card"
    assert card["shown"] == nerd_mode, card
    assert "fixture@example.test" in card["text"], card
    assert "Version 2" in card["text"], card
    # The host pattern among the Manifest V2 permissions is not counted as an API permission.
    assert "3/3" not in " ".join(card["badges"]), card
    assert card["badges"] == [
        "Tested version",
        "2/3 permissions supported",
        "Unsupported: cookies",
        "Unsupported keys: omnibox",
    ], card
    assert "Not updated: unpacked" in card["text"], card


def run_test(webdriver_binary):
    with tempfile.TemporaryDirectory() as profile:
        browser = Browser(webdriver_binary, profile)
        try:
            browser.command("url", {"url": "about:settings#appearance"})
            browser.wait(WAIT_FOR_SETTINGS)
            status, payload, raw = helpers["request"](browser.port, "GET", f"/session/{browser.session}/window")
            assert status == 200, raw
            settings_window = payload["value"]
            assert not browser.script("return document.querySelector('#enable-nerd-mode').checked;")

            windows = {}
            for host, page in PAGES.items():
                handle = browser.command("window/new", {"type": "tab"})["handle"]
                browser.switch_to(handle)
                browser.command("url", {"url": f"about:{host}"})
                assert browser.wait_until(page["loaded"]), f"about:{host} did not load"
                assert browser.wait_until(page["nerd_hidden"]), (
                    f"about:{host} showed Nerd Mode details while it was off"
                )
                # Survives only if the page is not reloaded.
                browser.script("window.nerdModeTestMarker = 'still here';")
                windows[host] = handle

            browser.switch_to(windows["addons"])
            check_addon_card(browser, nerd_mode=False)

            browser.switch_to(windows["support"])
            # NB: The page itself copes without storage, so the check only applies where storage works.
            storage_works = browser.script("""
                try {
                    localStorage.setItem('support.collapsedFeatures', JSON.stringify(['nerd-test-feature']));
                    return true;
                } catch {
                    return false;
                }
            """)

            for enabled in [True, False]:
                browser.switch_to(settings_window)
                browser.script("document.querySelector('#enable-nerd-mode').click();")
                assert browser.script("return document.querySelector('#enable-nerd-mode').checked;") == enabled

                for host, page in PAGES.items():
                    browser.switch_to(windows[host])
                    condition = page["nerd_shown"] if enabled else page["nerd_hidden"]
                    assert browser.wait_until(condition), f"about:{host} did not follow Nerd Mode turning {enabled}"
                    assert browser.script("return window.nerdModeTestMarker;") == "still here", (
                        f"about:{host} reloaded to follow Nerd Mode"
                    )

                browser.switch_to(windows["addons"])
                check_addon_card(browser, nerd_mode=enabled)

                if storage_works:
                    browser.switch_to(windows["support"])
                    assert browser.script("return localStorage.getItem('support.collapsedFeatures');") == (
                        '["nerd-test-feature"]'
                    ), "about:support changed the sections the user collapsed"
        finally:
            browser.close()

    print("PASS: The Hub's system pages follow Nerd Mode live, without reloading")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("webdriver_binary")
    run_test(parser.parse_args().webdriver_binary)
