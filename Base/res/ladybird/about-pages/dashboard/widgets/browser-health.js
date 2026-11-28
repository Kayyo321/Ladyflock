/*
 * Copyright (c) 2026-present, the Ladyflock developers.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * #15 Browser Health (browser-health)
 * Shows eligible tab count, available per-tab CPU/memory samples (marking shared-process tabs;
 * never summing per-tab shares as browser RAM), and native discard for eligible background tabs.
 *
 * In Nerd Mode it also shows the browser's RAM with every process counted once and its process count, and each row's
 * PID, peak memory, frame rate, DOM and GC figures and discard countdown. It then refreshes every 2 s while shown, with
 * one request in flight, and updates rows in place so focus and order stay put between samples.
 */

import { icon, siteIcon } from "../icons.js";
import { formatCountdown, nerdPoller } from "../nerd-status.js";

function fmtMiB(bytes) {
    if (typeof bytes !== "number" || !Number.isFinite(bytes))
        return null;
    return `${(bytes / (1024 * 1024)).toFixed(1)} MiB`;
}

function el(tag, className, text) {
    const node = document.createElement(tag);
    if (className)
        node.className = className;
    if (text !== undefined)
        node.textContent = text;
    return node;
}

const groupedCount = new Intl.NumberFormat(undefined, { maximumFractionDigits: 0 });

export function mount(root, api) {
    let tier = api.tier;
    let snapshot = { eligibleTabCount: 0, loadedTabCount: 0, tabs: [] };
    // The order rows are shown in, by key, most memory first. It is sorted again with each sample, but not while the
    // pointer or the focus is in the list, so a row never moves from under them.
    let order = [];
    let pointerInList = false;
    let sortOnNextRender = false;
    const rows = new Map();
    root.classList.add("health");

    const headRow = el("div", "health-head");
    const figuresEl = el("dl", "health-figures");
    const refreshBtn = el("button", "dash-btn ghost icon small health-refresh");
    refreshBtn.type = "button";
    refreshBtn.setAttribute("aria-label", "Refresh samples");
    refreshBtn.title = "Refresh";
    refreshBtn.append(icon("refresh", 14));
    refreshBtn.addEventListener("click", () => {
        sortOnNextRender = true;
        poller.now();
    });
    headRow.append(figuresEl, refreshBtn);

    const noteEl = el("p", "health-note hidden");
    const listEl = el("ul", "dash-list health-list");
    listEl.addEventListener("pointerenter", () => {
        pointerInList = true;
    });
    listEl.addEventListener("pointerleave", () => {
        pointerInList = false;
    });
    root.append(headRow, noteEl, listEl);

    function figure(value, label, title) {
        const cell = el("div", "health-figure");
        const dd = el("dd", "health-figure-value tabular", String(value));
        cell.append(dd, el("dt", "dash-muted", label));
        if (title)
            cell.title = title;
        return cell;
    }

    function keyOf(t, index) {
        return t.handle || `unloaded:${index}:${t.url || ""}`;
    }

    function createRow() {
        const row = { data: null, iconKey: null };
        row.li = el("li", "dash-list-item health-row");
        row.iconSlot = el("span", "health-icon-slot");
        row.main = el("span", "health-main");
        row.title = el("span", "health-title dash-truncate");
        row.nerd = el("span", "health-nerd dash-nerd");
        row.main.append(row.title, row.nerd);
        row.pressure = el("span", "health-pressure hidden");
        row.meta = el("span", "health-meta dash-muted tabular dash-truncate");

        row.pidBtn = el("button", "dash-nerd-link health-pid");
        row.pidBtn.type = "button";
        row.pidBtn.addEventListener("click", async () => {
            if (!row.data?.handle)
                return;
            try {
                await api.request("health.openProcess", { handle: row.data.handle });
            } catch {
                // The tab closed or its renderer exited: show what is true now.
                poller.now();
            }
        });
        row.pidText = el("span", "health-pid");
        row.facts = el("span", "health-facts");
        row.nerd.append(row.pidBtn, row.pidText, row.facts);

        row.actions = el("span", "dash-row-actions");
        row.discardBtn = el("button", "dash-btn ghost small", "Discard");
        row.discardBtn.type = "button";
        row.discardBtn.addEventListener("click", async () => {
            if (!row.data?.handle)
                return;
            try {
                await api.request("health.discardTab", { handle: row.data.handle });
            } finally {
                setTimeout(() => poller.now(), 150);
            }
        });
        row.actions.append(row.discardBtn);
        row.li.append(row.iconSlot, row.main, row.pressure, row.meta, row.actions);
        return row;
    }

    function nerdFacts(t, n) {
        const facts = [];
        // Each kind of fact reserves the width of its widest form (see dashboard.css).
        if (n.peakMemoryText)
            facts.push({ kind: "peak", text: `Peak ${n.peakMemoryText}`, label: `peak memory ${n.peakMemoryText}` });
        if (typeof n.framesPerSecond === "number")
            facts.push({ kind: "fps", text: `${Math.round(n.framesPerSecond)} fps`, label: `${Math.round(n.framesPerSecond)} frames a second` });
        if (typeof n.domNodeCount === "number") {
            const count = `${n.domIsPartial ? "≥" : ""}${groupedCount.format(n.domNodeCount)}`;
            facts.push({ kind: "dom", text: `DOM ${count}`, label: `${n.domIsPartial ? "at least " : ""}${groupedCount.format(n.domNodeCount)} DOM nodes` });
        }
        if (n.gcLiveText)
            facts.push({ kind: "gc", text: `GC ${n.gcLiveText}${n.gcIsShared ? "*" : ""}`, label: `${n.gcLiveText} marked at the last collection in the renderer's garbage-collected heap${n.gcIsShared ? ", shared with the renderer's other pages" : ""}` });
        if (typeof n.layerCount === "number")
            facts.push({ kind: "layers", text: `${n.layerCount} layers`, label: `${n.layerCount} compositor layers` });
        if (typeof n.processCount === "number" && n.processCount > 1)
            facts.push({ kind: "procs", text: `${n.processCount} procs`, label: `${n.processCount} processes` });
        const countdown = formatCountdown(n.discardInSeconds);
        if (countdown && t.isLoaded)
            facts.push({ kind: "discard", text: `Eligible in ${countdown}`, label: `eligible for unload in ${countdown}` });
        return facts;
    }

    function updateRow(row, t) {
        row.data = t;
        const iconKey = `${t.url}|${t.faviconBase64Png ? t.faviconBase64Png.length : 0}`;
        if (iconKey !== row.iconKey) {
            row.iconKey = iconKey;
            row.iconSlot.replaceChildren(siteIcon({ className: "dash-site-icon", url: t.url, label: t.title, favicon: t.faviconBase64Png }));
        }
        row.title.textContent = t.title || t.url || "Tab";

        const n = api.nerdMode ? t.nerd : null;
        const parts = [];
        if (typeof t.cpuPercent === "number")
            parts.push(`${t.cpuPercent.toFixed(1)}% CPU`);
        // NB: "Zz" says what "Discarded" already does.
        const mem = (n?.memoryText !== "Zz" && n?.memoryText) || fmtMiB(t.memoryBytes);
        if (mem)
            parts.push(n ? mem : t.sharedWithOtherTabs > 0 ? `${mem} (shared with ${t.sharedWithOtherTabs})` : mem);
        if (!t.isLoaded)
            parts.push("Discarded");
        row.meta.textContent = parts.length ? parts.join(" · ") : "No sample";
        row.meta.title = n && t.sharedWithOtherTabs > 0 ? `* Shares its processes with ${t.sharedWithOtherTabs} other ${t.sharedWithOtherTabs === 1 ? "tab" : "tabs"}` : "";

        row.nerd.classList.toggle("hidden", !n || tier === "compact");
        const pressure = n?.pressure && n.pressure !== "normal" ? n.pressure : null;
        // NB: The dot keeps its place when there is no pressure, so the figures beside it never shift.
        row.pressure.classList.toggle("hidden", !n);
        row.pressure.dataset.level = pressure || "normal";
        if (pressure) {
            row.pressure.setAttribute("role", "img");
            row.pressure.setAttribute("aria-label", n.pressureDescription);
            row.pressure.removeAttribute("aria-hidden");
            row.pressure.title = n.pressureDescription;
        } else {
            row.pressure.removeAttribute("role");
            row.pressure.removeAttribute("aria-label");
            row.pressure.setAttribute("aria-hidden", "true");
            row.pressure.title = "";
        }
        if (n) {
            const pid = typeof n.pid === "number" ? `PID ${n.pid}` : null;
            row.pidBtn.hidden = !pid || !n.canOpenProcess;
            row.pidText.hidden = !pid || n.canOpenProcess;
            if (pid) {
                row.pidBtn.textContent = pid;
                row.pidText.textContent = pid;
                row.pidBtn.setAttribute("aria-label", `Show process ${n.pid} of ${t.title || "this tab"} in the Task Manager`);
            }
            const facts = nerdFacts(t, n);
            row.facts.replaceChildren(...facts.map(f => {
                const span = el("span", "health-fact", f.text);
                span.dataset.kind = f.kind;
                span.title = f.label;
                return span;
            }));
            row.facts.classList.toggle("follows", Boolean(pid));
        }

        const canDiscard = Boolean(t.canDiscard && t.handle);
        row.actions.classList.toggle("hidden", !canDiscard);
        row.discardBtn.setAttribute("aria-label", `Discard ${t.title || t.url || "tab"}`);
    }

    function renderFigures() {
        figuresEl.replaceChildren();
        figuresEl.append(figure(snapshot.eligibleTabCount, snapshot.eligibleTabCount === 1 ? "tab" : "tabs"), figure(snapshot.loadedTabCount, "loaded"));
        const telemetry = api.nerdMode ? snapshot.browserTelemetry : null;
        if (telemetry && typeof telemetry.totalProcessCount === "number") {
            figuresEl.append(
                figure(`${telemetry.isPartial ? "≥" : ""}${telemetry.totalMemoryText}`, "Browser RAM (dedup)", "Every process the browser runs, each counted once however many tabs share it"),
                figure(telemetry.totalProcessCount, "Procs")
            );
        }
        api.setMeta(`${snapshot.loadedTabCount} active`);
    }

    function render() {
        renderFigures();
        if (tier === "compact") {
            listEl.replaceChildren();
            rows.clear();
            order = [];
            noteEl.classList.add("hidden");
            return;
        }

        const tabs = snapshot.tabs || [];
        const byKey = new Map(tabs.map((t, i) => [keyOf(t, i), t]));
        const sameSet = order.length === byKey.size && order.every(k => byKey.has(k));
        const interacting = pointerInList || listEl.contains(document.activeElement);
        if (!sameSet || !interacting || sortOnNextRender) {
            order = [...byKey.keys()].sort((a, b) => (byKey.get(b).memoryBytes ?? -1) - (byKey.get(a).memoryBytes ?? -1));
            sortOnNextRender = false;
        }

        const sampled = tabs.filter(t => typeof t.cpuPercent === "number" || fmtMiB(t.memoryBytes));
        noteEl.classList.toggle("hidden", tabs.length > 0 && sampled.length > 0);
        noteEl.textContent = tabs.length === 0 ? "No tabs to sample." : "Samples are unavailable right now.";

        const cap = tier === "expanded" ? 12 : 3;
        const shownKeys = order.slice(0, cap);
        for (const key of [...rows.keys()]) {
            if (!shownKeys.includes(key)) {
                rows.get(key).li.remove();
                rows.delete(key);
            }
        }
        shownKeys.forEach((key, index) => {
            let row = rows.get(key);
            if (!row) {
                row = createRow();
                rows.set(key, row);
            }
            updateRow(row, byKey.get(key));
            // NB: A row already in its place is left there, as moving it would take the focus from its buttons.
            if (listEl.children[index] !== row.li)
                listEl.insertBefore(row.li, listEl.children[index] || null);
        });
    }

    let reportedFirstLoad = false;
    async function load() {
        try {
            snapshot = await api.request("health.snapshot", {});
        } catch (err) {
            if (!reportedFirstLoad)
                api.reportError(err.message);
            reportedFirstLoad = true;
            throw err;
        }
        reportedFirstLoad = true;
        render();
    }

    const poller = nerdPoller(load, () => true, () => (api.nerdMode ? 2000 : 5000));
    const offNerd = api.onNerdModeChange(() => {
        render();
        poller.restart();
    });

    // NB: Every load goes through the poller, so a refresh, a sample and a Nerd Mode change never overlap.
    poller.restart();

    return {
        onUpdate(next) {
            tier = next.tier;
            render();
        },
        unmount() {
            poller.stop();
            offNerd();
        },
    };
}
