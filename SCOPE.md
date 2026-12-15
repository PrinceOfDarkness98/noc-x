# Scope

Noc-X is a native X11 desktop shell built with OpenGL ES for bspwm.

See [CONTRIBUTING.md](CONTRIBUTING.md) for development guidelines and [ARCHITECTURE.md](ARCHITECTURE.md) for the shell design.

## In scope

- Bugs, crashes, regressions, and protocol misbehavior in anything Noc-X already does.
- Refinement of the surfaces that already exist: bars and their widgets, dock, launcher, control center, notifications, wallpaper, lock screen, idle behavior, session actions, clipboard history, OSDs, tray, and desktop widgets.
- Configuration keys that expose behavior Noc-X already implements, plus IPC actions for state it already tracks.
- X11 display handling and bspwm integration through `CompositorPlatform`.
- An opt-in **System Settings** window (`[system_settings] enabled`, off by default) that gathers the optional X11 desktop controls: display arrangement, scaling and profiles through the bundled XRandR plugin, screen blanking, bspwm layout settings, window rules and sxhkd keybinds written to Noc-X-owned files that bspwmrc and sxhkd load. With it disabled, Settings and the shell behave as before.
- Correct behavior on scaled outputs, multiple monitors, hotplug, and across the supported compositors.
- Theming, palettes, and templates that keep the desktop visually consistent.
- Plugin API surface that lets features outside the core live as plugins.
- Documentation, translations, packaging across major distros, and test coverage for all of the above.

## Out of scope

- **Replacing the window manager.** bspwm owns tiling and rules. Noc-X includes nx-picom and optional controls for XRandR, bspwm and sxhkd.
- **Managing your compositor settings or dotfiles.** Core Noc-X is non-invasive. Compositor-specific controls are opt-in plugins, not core shell behavior.
- **Replacing desktop applications and system services.** File management, removable-drive mounting, printer management, and screen mirroring or casting belong to dedicated tools. Your display manager handles the login screen.
- **Features that are useful to some users but not essential to the shell.** Extra bar widgets, launcher providers, panels, hardware-specific controls, and third-party service integrations belong in plugins.
- **Toolkits and other rendering stacks.** No Qt, no GTK, no web views. UI is built from `lib/ui/controls/`.
- **Configuration languages other than TOML**, and compatibility aliases, migration readers, or silent fallbacks for renamed keys, IPC names, or paths.
- **Patching vendored code** under `third_party/`.
- **A plugin permission or sandbox model.** Plugins are trusted Luau code, equivalent to a user-owned script.
- **Feature parity with another shell as the motivation.** "Project X has this" describes Project X, not a problem you have.
- **Per-compositor or per-application special cases** outside `CompositorPlatform`, or ones a plugin or script can already handle.
- **Anything already reachable** through configuration, IPC, custom script-backed widgets, or a plugin.

"Out of scope" is not a verdict on the idea. It means the work does not belong in this project, at this stage, with this maintenance budget.

## How a request is judged

1. **Does it need the shell core?** If the compositor, a dedicated application, a script, or a plugin can do it, that is where it belongs.
2. **Does it extend something that exists, or open a new front?** Sharpening current behavior beats adding surface.
3. **Does it fit the existing stack?** A feature that needs a new dependency, toolkit, or machinery of its own costs far more than its diff.
4. **Who maintains it in a year?** Every option, key, widget, and code path is carried forward and re-tested across every supported compositor and distro.

A request that survives all four is worth an issue. One that does not is still worth a conversation, just not a tracking issue.

## Where to raise things

- For a **Noc-X bug or regression**, check the [reporting guidelines](README.md#reporting-issues) and open a bug report. Small bugs are welcome too.
- Share ideas and questions in the [Noc-X issue tracker](https://github.com/CodyWan1990/noc-x/issues).
- **Large or invasive pull request:** agree on the change before writing it. An unsolicited rewrite can be declined on scope alone, and nobody enjoys that outcome.

This file is not a promise that the answer stays no forever. Scope widens deliberately, when the foundation is stable enough to carry the addition, and it is recorded here when it does.
