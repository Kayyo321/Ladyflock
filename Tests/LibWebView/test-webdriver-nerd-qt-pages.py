#!/usr/bin/env python3
#
# Copyright (c) 2026-present, the Ladybird developers.
#
# SPDX-License-Identifier: BSD-2-Clause

# The pages the Qt UI hosts (about:downloads, about:history, about:bookmarks and about:version) show their Nerd Mode
# details as soon as Nerd Mode turns on and drop them when it turns off, without reloading (NerdMode.md §6, §9 Phase
# 5.3-5.6, §10). Each live page hears of each change exactly once. These pages exist only in the real Qt browser, so
# this runs a graphical session: on macOS it opens real windows, elsewhere it runs on Qt's offscreen platform.

import argparse
import http.server
import os
import runpy
import subprocess
import tempfile
import threading
import time

from pathlib import Path

helpers = runpy.run_path(str(Path(__file__).with_name("test-webdriver-delete-session.py")))

WAIT_UNTIL = """
    const done = arguments[0];
    const condition = () => { CONDITION };
    const deadline = Date.now() + 15000;
    (function poll() {
        let result = false;
        try { result = condition(); } catch {}
        if (result) return done(true);
        if (Date.now() > deadline) return done(false);
        setTimeout(poll, 25);
    })();
"""

# Counts the Nerd Mode changes a page hears, and leaves a marker that only survives if the page is not reloaded.
INSTALL_LISTENER = """
    window.nerdModeTestMarker = 'still here';
    window.nerdModeChanges = [];
    document.addEventListener('WebUIMessage', event => {
        if (event.detail.name === 'nerdModeChanged') window.nerdModeChanges.push(event.detail.data);
    });
"""

# Sends a message to the page's host and returns the reply of the given name.
ASK = """
    const [message, reply, body] = arguments;
    const done = arguments[arguments.length - 1];
    document.addEventListener('WebUIMessage', function listener(event) {
        if (event.detail.name !== reply) return;
        document.removeEventListener('WebUIMessage', listener);
        done(event.detail.data);
    });
    ladybird.sendMessage(message, body);
"""

NERD_CLASS = {
    "downloads": "document.body.classList.contains('nerd-mode')",
    "history": "document.body.classList.contains('nerd-mode')",
    "bookmarks": "document.body.classList.contains('nerd-mode')",
    "version": "document.documentElement.classList.contains('nerd-mode')",
}

PAGES = {
    "downloads": {
        "loaded": "return document.readyState === 'complete';",
        # With no downloads, the page's own Nerd Mode state is all there is to see; the payload is checked below.
        "shown": "return true;",
        "hidden": "return true;",
    },
    "history": {
        "loaded": "return document.querySelectorAll('.history-entry').length > 0;",
        "shown": """
            const summary = document.querySelector('#history-nerd-summary');
            const line = document.querySelector('.history-entry .entry-nerd');
            return getComputedStyle(summary).display !== 'none' && /Storage: /.test(summary.textContent)
                && /\\d+ (entry|entries) loaded/.test(summary.textContent)
                && line && getComputedStyle(line).display !== 'none' && line.textContent.length > 0;
        """,
        "hidden": """
            const summary = document.querySelector('#history-nerd-summary');
            const line = document.querySelector('.history-entry .entry-nerd');
            return getComputedStyle(summary).display === 'none' && (!line || getComputedStyle(line).display === 'none');
        """,
    },
    "bookmarks": {
        "loaded": "return document.readyState === 'complete';",
        "shown": """
            const summary = document.querySelector('#bookmarks-nerd-summary');
            return getComputedStyle(summary).display !== 'none' && /^[\\d,]+ bookmarks? · [\\d,]+ folders?/.test(summary.textContent);
        """,
        "hidden": "return getComputedStyle(document.querySelector('#bookmarks-nerd-summary')).display === 'none';",
    },
    "version": {
        "loaded": "return document.readyState === 'complete';",
        "shown": """
            const card = document.querySelector('#nerd-diagnostics');
            return getComputedStyle(card).display !== 'none'
                && document.querySelector('#nerd-facts').children.length > 0
                && /Commit/.test(document.querySelector('#nerd-facts').textContent);
        """,
        "hidden": "return getComputedStyle(document.querySelector('#nerd-diagnostics')).display === 'none';",
    },
}


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def do_GET(self):
        body = b"<!doctype html><title>Nerd history fixture</title><p>fixture</p>"
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class Browser:
    def __init__(self, webdriver_binary, profile):
        environment = os.environ.copy()
        if os.uname().sysname != "Darwin":
            environment.setdefault("QT_QPA_PLATFORM", "offscreen")
        self.process, self.port = helpers["launch_webdriver"](
            webdriver_binary, "--profile-path", profile, env=environment
        )
        self.session = None
        try:
            status, payload, raw = helpers["request"](
                self.port, "POST", "/session", {"capabilities": {"alwaysMatch": {"ladybird:headless": False}}}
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


def run_test(webdriver_binary):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), QuietHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with tempfile.TemporaryDirectory() as profile:
        browser = Browser(webdriver_binary, profile)
        try:
            # A visit for about:history to list.
            browser.command("url", {"url": f"http://127.0.0.1:{server.server_address[1]}/visited.html"})
            browser.wait_until("return document.title === 'Nerd history fixture';")

            status, payload, raw = helpers["request"](browser.port, "GET", f"/session/{browser.session}/window")
            assert status == 200, raw
            settings_window = payload["value"]
            browser.command("url", {"url": "about:settings#appearance"})
            assert browser.wait_until("return document.querySelector('#enable-nerd-mode') !== null;")
            assert not browser.script("return document.querySelector('#enable-nerd-mode').checked;")

            windows = {}
            for host, page in PAGES.items():
                handle = browser.command("window/new", {"type": "tab"})["handle"]
                browser.switch_to(handle)
                browser.command("url", {"url": f"about:{host}"})
                assert browser.wait_until(page["loaded"]), f"about:{host} did not load"
                assert browser.wait_until(f"return !{NERD_CLASS[host]};"), f"about:{host} started in Nerd Mode"
                assert browser.wait_until(page["hidden"]), f"about:{host} showed Nerd Mode details while it was off"
                browser.script(INSTALL_LISTENER)
                windows[host] = handle

            # What each page is sent carries the Nerd Mode state with its own payload.
            browser.switch_to(windows["downloads"])
            reply = browser.wait(ASK, "loadDownloads", "loadDownloads", None)
            assert reply["nerdMode"] is False and isinstance(reply["downloads"], list), reply
            browser.switch_to(windows["history"])
            reply = browser.wait(
                ASK,
                "loadHistoryEntries",
                "loadHistoryEntries",
                {"requestId": -1, "query": "", "offset": 0, "limit": 10},
            )
            assert reply["nerdMode"] is False and reply["storageBackend"], reply
            assert isinstance(reply.get("queryTimeMs"), (int, float)) and reply["queryTimeMs"] >= 0, reply
            assert any("visited.html" in entry["url"] for entry in reply["entries"]), reply

            for changes, enabled in enumerate([True, False], start=1):
                browser.switch_to(settings_window)
                browser.script("document.querySelector('#enable-nerd-mode').click();")
                assert browser.script("return document.querySelector('#enable-nerd-mode').checked;") == enabled

                for host, page in PAGES.items():
                    browser.switch_to(windows[host])
                    prefix = "" if enabled else "!"
                    assert browser.wait_until(f"return {prefix}{NERD_CLASS[host]};"), (
                        f"about:{host} did not follow Nerd Mode turning {enabled}"
                    )
                    condition = page["shown"] if enabled else page["hidden"]
                    assert browser.wait_until(condition), f"about:{host} did not show what Nerd Mode {enabled} shows"
                    assert browser.script("return window.nerdModeTestMarker;") == "still here", (
                        f"about:{host} reloaded to follow Nerd Mode"
                    )

                # Give a duplicate notice time to arrive, then check each page heard each change once.
                time.sleep(0.5)
                for host in PAGES:
                    browser.switch_to(windows[host])
                    heard = browser.script("return window.nerdModeChanges;")
                    expected = [True, False][:changes]
                    assert heard == expected, f"about:{host} heard {heard}, expected {expected}"

                if enabled:
                    browser.switch_to(windows["downloads"])
                    reply = browser.wait(ASK, "loadDownloads", "loadDownloads", None)
                    assert reply["nerdMode"] is True, reply
                    browser.switch_to(windows["bookmarks"])
                    # The favicon figures follow the bookmarks themselves, in a message of their own.
                    assert browser.wait_until(
                        "return /cached favicons? \\(/.test(document.querySelector('#bookmarks-nerd-summary').textContent);"
                    ), "about:bookmarks did not receive its favicon figures"
        finally:
            browser.close()
            server.shutdown()

    print("PASS: The Qt-hosted pages follow Nerd Mode live, once per change, without reloading")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("webdriver_binary")
    run_test(parser.parse_args().webdriver_binary)
