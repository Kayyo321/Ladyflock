/*
 * Copyright (c) 2026-present, the Ladyflock developers.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * #11 Privacy Summary (privacy-summary)
 * Scoped PrivacyPolicyCoordinator + PrivacyActivity snapshot.
 *
 * In Nerd Mode it also shows the session's live policy epoch and its network route as the browser redacts it, and
 * the compact tile gets the counters on one line.
 */

import { icon } from "../icons.js";
import { nerdPoller } from "../nerd-status.js";

const MODE_LABELS = { allow: "Allow", offline: "Offline" };

function el(tag, className, text) {
    const node = document.createElement(tag);
    if (className)
        node.className = className;
    if (text !== undefined)
        node.textContent = text;
    return node;
}

export function mount(root, api) {
    let tier = api.tier;
    let summary = null;
    root.classList.add("priv");

    function render() {
        root.replaceChildren();
        if (!summary || !summary.available) {
            api.setMeta("Unavailable");
            root.append(el("div", "dash-empty-card", "Privacy summary unavailable."));
            return;
        }

        const mode = summary.networkMode || "allow";
        api.setMeta(summary.identityName || "");

        const head = el("div", "priv-head");
        head.append(icon(mode === "offline" ? "mute" : "privacy-summary", 20));
        const text = el("div", "priv-mode");
        text.append(
            el("span", "priv-mode-name", MODE_LABELS[mode] || mode),
            el("span", "dash-muted", tier === "compact" ? "network" : "Network mode")
        );
        head.append(text);
        root.append(head);

        if (tier !== "compact" && summary.counters) {
            const c = summary.counters;
            const figures = el("dl", "priv-figures");
            const items = [
                ["Sanitized navigations", c.navigationsSanitized ?? 0],
                ["Tracking params removed", c.trackingParametersRemoved ?? 0],
                ["Scripting blocked", c.navigationsWithScriptingBlocked ?? 0],
            ];
            for (const [label, val] of items) {
                const cell = el("div", "priv-figure");
                const dd = el("dd", "priv-figure-value tabular", String(val));
                const dt = el("dt", "dash-muted", label);
                cell.append(dd, dt);
                figures.append(cell);
            }
            root.append(figures);
        }

        if (api.nerdMode) {
            const c = summary.counters || {};
            const nerd = el("dl", "priv-nerd dash-nerd");
            const add = (label, value, title) => {
                const row = el("div", "priv-nerd-row");
                row.append(el("dt", "dash-muted", label), el("dd", "", String(value)));
                if (title)
                    row.title = title;
                nerd.append(row);
            };
            if (typeof summary.epoch === "number")
                add("Policy epoch", summary.epoch, "Goes up each time this session's privacy policy is committed");
            if (tier !== "expanded")
                add("Route", summary.route || "Direct", "The network route, with credentials and addresses redacted");
            if (tier === "compact") {
                add("Sanitized", c.navigationsSanitized ?? 0, "Sanitized navigations");
                add("Params", c.trackingParametersRemoved ?? 0, "Tracking parameters stripped");
                add("Script-blocked", c.navigationsWithScriptingBlocked ?? 0, "Navigations with scripting blocked");
            }
            root.append(nerd);
        }

        if (tier === "expanded") {
            const details = el("ul", "dash-list priv-details");
            const rows = [
                ["Route", summary.route || "Direct"],
                ["Local DNS", summary.localDNS ? "Allowed" : "Blocked"],
                ["WebRTC", summary.webRTC ? "Allowed" : "Blocked"],
            ];
            for (const [label, val] of rows) {
                const li = el("li", "dash-row-between priv-detail");
                li.append(el("span", "dash-muted", label), el("span", "", val));
                details.append(li);
            }
            root.append(details);

            const openBtn = el("button", "dash-btn ghost priv-open");
            openBtn.type = "button";
            openBtn.append(document.createTextNode("Open Privacy"), icon("external", 13));
            openBtn.addEventListener("click", () => api.openUrl("about:privacy", false));
            root.append(openBtn);
        }
    }

    let reportedFirstLoad = false;
    let renderedKey = null;
    async function load() {
        let next;
        try {
            next = await api.request("privacy.summary", {});
        } catch (err) {
            if (!reportedFirstLoad)
                api.reportError(err.message);
            reportedFirstLoad = true;
            throw err;
        }
        reportedFirstLoad = true;
        summary = next;
        // NB: A sample that changed nothing leaves the card as it is, so a poll never takes the focus from its button.
        const key = `${api.nerdMode}|${JSON.stringify(summary)}`;
        if (key === renderedKey)
            return;
        renderedKey = key;
        render();
    }

    // NB: In Nerd Mode the epoch, route and counters are live: a commit, a route change or a counter that went up
    //     while browsing reaches an open board within one poll. Outside Nerd Mode the card loads once, and again on
    //     each push. Every load goes through the poller, so a push, a sample and a Nerd Mode change never overlap.
    let loadWanted = true;
    const poller = nerdPoller(
        () => {
            loadWanted = false;
            return load();
        },
        () => api.nerdMode || loadWanted
    );
    const refresh = () => {
        loadWanted = true;
        poller.now();
    };
    const offPrivacy = api.onEvent("privacyChanged", refresh);
    const offNerd = api.onNerdModeChange(() => {
        loadWanted = true;
        poller.restart();
    });

    poller.restart();

    return {
        onUpdate(next) {
            tier = next.tier;
            render();
        },
        unmount() {
            poller.stop();
            offPrivacy();
            offNerd();
        },
    };
}
