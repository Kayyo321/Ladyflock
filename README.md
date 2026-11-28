<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="Documentation/Images/ladyflock-logo-dark.png">
  <img src="Base/res/ladybird/about-pages/dashboard/ladyflock-logo.png" alt="Ladyflock" width="480">
</picture>

**A more usable everyday browser, built on Ladybird.**

</div>

---

## About

Ladybird is building a truly independent web engine, and it's still in alpha. Ladyflock takes that engine and adds the things you'd miss using it day to day: extensions, a real new tab page, better dev tools and stronger privacy controls. It has its own profiles, so it runs side by side with Ladybird.

## What's added

- **Firefox extensions**: install signed add-ons from `about:addons`, with uBlock Origin and uBlock Origin Lite tested end to end. See [what's supported](Documentation/Extensions/Compatibility.md).
- **Tabs 'n' Such**: a customizable new tab dashboard with widgets, accent colors and site logos.
- **Inspect Element**: a reworked inspector you can dock or pop out, with live style editing, shadow DOM support and a console that knows `$0`.
- **Split View**: two tabs side by side in one window.
- **Privacy controls**: separate browsing identities with their own storage, offline and Tor-routed modes, tracking-parameter stripping, per-site scripting and an `about:privacy` page.
- **Nerd Mode**: live technical stats across the browser, toggled with Ctrl+Alt+N (Cmd+Alt+N on macOS).

## Build

Follow the [build instructions](Documentation/BuildInstructionsLadybird.md).

---

## Credits

Ladyflock wouldn't exist without the [Ladybird](https://github.com/LadybirdBrowser/ladybird) maintainers and contributors. The engine, from LibWeb to LibJS, is their work. If you like what you see here, go support them at [ladybird.org](https://ladybird.org).

Ladyflock is an independent project and isn't affiliated with the Ladybird Browser Initiative. It keeps Ladybird's Git history and copyright notices, and is distributed under the [BSD 2-Clause license](LICENSE).
