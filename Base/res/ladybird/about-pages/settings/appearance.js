const showMenuBar = document.querySelector("#show-menu-bar");
const showMenuBarGroup = document.querySelector("#show-menu-bar-group");
const showBookmarksBar = document.querySelector("#show-bookmarks-bar");
const interfaceTheme = document.querySelector("#interface-theme");
const websiteColorScheme = document.querySelector("#website-color-scheme");
const colorTheme = document.querySelector("#color-theme");
const enableNerdMode = document.querySelector("#enable-nerd-mode");
const nerdModeCustomize = document.querySelector("#nerd-mode-customize");
const memoryNerdMode = document.querySelector("#memory-nerd-mode");
const configFilter = document.querySelector("#config-filter");
const addressBarPositionGroup = document.querySelector("#address-bar-position-group");
const addressBarPosition = document.querySelector("#address-bar-position");

function segmentedValue(control) {
    return control.querySelector("input:checked")?.value;
}

function setSegmentedValue(control, value) {
    for (const input of control.querySelectorAll("input")) input.checked = input.value === value;
}

let APPEARANCE = {};

const loadFeatures = features => {
    showMenuBarGroup.classList.toggle("hidden", !features?.menuBar);
    // Only a frontend that can move its address field offers the choice.
    addressBarPositionGroup.classList.toggle("hidden", !features?.addressBarPosition);
};

// The Appearance switch and the Memory one are the same setting.
function updateNerdMode(enabled) {
    enableNerdMode.checked = enabled;
    memoryNerdMode.checked = enabled;
    nerdModeCustomize.hidden = !enabled;
}

const loadSettings = settings => {
    // NB: A change to Nerd mode alone arrives without the appearance settings.
    if (Object.hasOwn(settings, "nerdMode")) {
        updateNerdMode(!!settings.nerdMode);
    }

    // NB: A change of position alone arrives without the appearance settings. Anything but "bottom" is the top.
    if (Object.hasOwn(settings, "addressBarPosition")) {
        setSegmentedValue(addressBarPosition, settings.addressBarPosition === "bottom" ? "bottom" : "top");
    }

    if (!Object.hasOwn(settings, "appearance")) {
        return;
    }

    APPEARANCE = settings.appearance || {};

    showMenuBar.checked = !!APPEARANCE.showMenuBar;
    showBookmarksBar.value = APPEARANCE.showBookmarksBar || "never";
    setSegmentedValue(interfaceTheme, APPEARANCE.interfaceTheme || "system");
    setSegmentedValue(websiteColorScheme, APPEARANCE.websiteColorScheme || "system");
    setSegmentedValue(colorTheme, APPEARANCE.colorTheme || "lavender");
};

function saveAppearance() {
    ladybird.sendMessage("setAppearance", APPEARANCE);
}

showMenuBar.addEventListener("change", () => {
    APPEARANCE.showMenuBar = showMenuBar.checked;
    saveAppearance();
});

showBookmarksBar.addEventListener("change", () => {
    APPEARANCE.showBookmarksBar = showBookmarksBar.value;
    saveAppearance();
});

interfaceTheme.addEventListener("change", () => {
    APPEARANCE.interfaceTheme = segmentedValue(interfaceTheme);
    saveAppearance();
});

colorTheme.addEventListener("change", () => {
    APPEARANCE.colorTheme = segmentedValue(colorTheme);
    saveAppearance();
});

websiteColorScheme.addEventListener("change", () => {
    APPEARANCE.websiteColorScheme = segmentedValue(websiteColorScheme);
    saveAppearance();
});

addressBarPosition.addEventListener("change", () => {
    const position = segmentedValue(addressBarPosition);
    if (position === "top" || position === "bottom") ladybird.sendMessage("setAddressBarPosition", position);
});

for (const control of [enableNerdMode, memoryNerdMode]) {
    control.addEventListener("change", () => {
        updateNerdMode(control.checked);
        ladybird.sendMessage("setNerdMode", control.checked);
    });
}

// Customizing Nerd mode shows its configuration variables, on the Advanced tab.
nerdModeCustomize.addEventListener("click", () => {
    document.querySelector("#tab-button-advanced").click();
    configFilter.value = "nerd_mode";
    configFilter.dispatchEvent(new Event("input", { bubbles: true }));
    configFilter.scrollIntoView({ block: "start" });
});

document.addEventListener("WebUIMessage", event => {
    if (event.detail.name === "loadFeatures") {
        loadFeatures(event.detail.data);
    } else if (event.detail.name === "loadSettings") {
        loadSettings(event.detail.data);
    }
});
