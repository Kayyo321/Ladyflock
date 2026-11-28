/*
 * Copyright (c) 2026-present, the Ladyflock developers.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * The board's Nerd Mode status pill (NerdMode.md §5.11): a quiet chip in the bottom-right corner that reads
 * "14 procs · 812 MB · 4% CPU · GPU · 120 Hz". The figures are the browser summary as this board's session may see
 * it, so a private or named-identity board shows only totals that name nothing. Clicking it opens the Task Manager
 * where the session may, and otherwise refreshes it.
 */

import { onDashboardEvent, request } from "./bridge.js";

export const NERD_POLL_MS = 2000;

function el(tag, className, text) {
    const node = document.createElement(tag);
    if (className)
        node.className = className;
    if (text !== undefined)
        node.textContent = text;
    return node;
}

// Polls a request every `interval()` ms (NERD_POLL_MS unless given) while the page is shown and `isWanted()` holds,
// with never more than one request in flight: the next one is scheduled only once the last one settled.
export function nerdPoller(run, isWanted, interval = () => NERD_POLL_MS) {
    let timer = null;
    let inFlight = false;
    let stopped = false;

    async function tick() {
        timer = null;
        if (stopped || inFlight || document.hidden || !isWanted())
            return;
        inFlight = true;
        try {
            await run();
        } catch {
            // A failed sample is retried on the next tick.
        } finally {
            inFlight = false;
            schedule();
        }
    }

    function schedule(delay = interval()) {
        clearTimeout(timer);
        timer = null;
        if (stopped || document.hidden || !isWanted())
            return;
        timer = setTimeout(tick, delay);
    }

    const onVisibility = () => {
        if (document.hidden) {
            clearTimeout(timer);
            timer = null;
        } else {
            schedule(0);
        }
    };
    document.addEventListener("visibilitychange", onVisibility);

    return {
        // Samples now, or as soon as the request in flight settles.
        now() {
            if (inFlight)
                return;
            schedule(0);
        },
        // Samples now and then every interval.
        restart() {
            schedule(0);
        },
        // Samples after one interval.
        start() {
            schedule();
        },
        stop() {
            stopped = true;
            clearTimeout(timer);
            document.removeEventListener("visibilitychange", onVisibility);
        },
    };
}

// "4m 05s" or "1h 20m" until a tab is eligible for unload.
export function formatCountdown(seconds) {
    if (typeof seconds !== "number" || !Number.isFinite(seconds))
        return null;
    const total = Math.max(0, Math.round(seconds));
    if (total < 60)
        return `${total}s`;
    if (total < 3600)
        return `${Math.floor(total / 60)}m ${String(total % 60).padStart(2, "0")}s`;
    return `${Math.floor(total / 3600)}h ${String(Math.floor((total % 3600) / 60)).padStart(2, "0")}m`;
}

// Each segment keeps the width of its widest form in the pill's monospace face ("999 procs", "≥999 MB", "9999% CPU",
// "GPU", "240 Hz"; CPU counts each core, so it can pass 100%), and the separators sit outside those boxes, so the pill
// never resizes as its figures change.
const SEGMENTS = [
    { key: "procs", width: "9ch" },
    { key: "memory", width: "7ch" },
    { key: "cpu", width: "9ch" },
    { key: "gpu", width: "3ch" },
    { key: "hz", width: "6ch" },
];

export function mountNerdStatus(container, before, getContext) {
    let enabled = false;
    let state = null;
    let pendingLabel = null;

    const pill = el("button", "dash-nerd-pill dash-nerd hidden");
    pill.type = "button";
    pill.id = "dashboard-nerd-status";
    const segmentEls = new Map();
    const separatorEls = new Map();
    for (const segment of SEGMENTS) {
        const separator = el("span", "dash-nerd-pill-separator", "·");
        separator.setAttribute("aria-hidden", "true");
        separator.hidden = true;
        separatorEls.set(segment.key, separator);
        const span = el("span", "dash-nerd-pill-segment");
        span.style.minInlineSize = segment.width;
        span.dataset.segment = segment.key;
        segmentEls.set(segment.key, span);
        pill.append(separator, span);
    }
    container.insertBefore(pill, before);

    function render() {
        pill.classList.toggle("hidden", !enabled);
        if (!enabled)
            return;

        const telemetry = state?.browserTelemetry || null;
        const parts = {};
        const spoken = [];
        if (telemetry && typeof telemetry.totalProcessCount === "number") {
            parts.procs = `${telemetry.totalProcessCount} procs`;
            parts.memory = `${telemetry.isPartial ? "≥" : ""}${telemetry.totalMemoryText}`;
            parts.cpu = `${Math.round(telemetry.totalCpuPercent)}% CPU`;
            spoken.push(
                `${telemetry.totalProcessCount} processes`,
                `${telemetry.isPartial ? "at least " : ""}${telemetry.totalMemoryText} of memory, each process counted once`,
                `${Math.round(telemetry.totalCpuPercent)}% CPU`
            );
        }
        if (telemetry?.gpuPaintingEnabled) {
            parts.gpu = "GPU";
            spoken.push("GPU painting");
        }
        if (typeof state?.refreshRateHz === "number" && state.refreshRateHz > 0) {
            parts.hz = `${Math.round(state.refreshRateHz)} Hz`;
            spoken.push(`${Math.round(state.refreshRateHz)} hertz display`);
        }

        const shown = SEGMENTS.filter(s => parts[s.key]);
        for (const segment of SEGMENTS) {
            const span = segmentEls.get(segment.key);
            span.hidden = !parts[segment.key];
            span.textContent = parts[segment.key] || "";
        }
        // A separator stands before each shown segment but the first.
        for (const segment of SEGMENTS)
            separatorEls.get(segment.key).hidden = !parts[segment.key] || segment === shown[0];
        if (shown.length === 0) {
            const span = segmentEls.get("procs");
            span.hidden = false;
            span.textContent = "Measuring…";
        }

        const opensTaskManager = Boolean(state?.taskManagerLinks);
        const summary = spoken.length ? `Browser: ${spoken.join(", ")}.` : "Browser figures are being measured.";
        // NB: The name is read when the pill is focused or hovered. It is not a live region, so the figures that change
        //     every 2 s are never announced on their own. A screen reader reads a focused control's name again whenever
        //     it changes, so the name holds while the pill has focus and catches up as focus leaves.
        pendingLabel = `${summary} ${opensTaskManager ? "Open Task Manager" : "Refresh"}`;
        if (!pill.matches(":focus"))
            applyLabel();
        pill.title = opensTaskManager ? "Open Task Manager" : "Refresh";
    }

    function applyLabel() {
        if (pendingLabel !== null && pill.getAttribute("aria-label") !== pendingLabel)
            pill.setAttribute("aria-label", pendingLabel);
        pendingLabel = null;
    }

    pill.addEventListener("blur", applyLabel);

    async function load() {
        const next = await request("nerd.status", {});
        if (!enabled)
            return;
        state = next;
        render();
    }

    const poller = nerdPoller(load, () => enabled);

    pill.addEventListener("click", async () => {
        if (state?.taskManagerLinks) {
            try {
                await request("nerd.openTaskManager", {});
                return;
            } catch {
                // The scope or the setting changed since the last sample; the refresh below shows what is true now.
            }
        }
        poller.now();
    });

    function setEnabled(next) {
        next = Boolean(next);
        if (next === enabled)
            return;
        enabled = next;
        if (!enabled)
            state = null;
        render();
        if (enabled)
            poller.restart();
    }

    onDashboardEvent("nerdModeChanged", value => setEnabled(value));
    setEnabled(Boolean(getContext()?.nerdMode));

    return { setEnabled };
}
