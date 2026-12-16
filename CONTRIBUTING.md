# Contributing

Use this guide for changes to [Noc-X](https://github.com/CodyWan1990/noc-x), the independent X11 fork of Noctalia.

For dependencies and normal build commands, start with [BUILDING.md](BUILDING.md). For the architecture and the invariants reviewers enforce (UI phases, layer boundaries, rendering, surfaces, config, plugins), read [ARCHITECTURE.md](ARCHITECTURE.md).

Read [SCOPE.md](SCOPE.md) before proposing a new feature. Check the [reporting guidelines](README.md#reporting-issues) before opening an issue.

Please use the [Noc-X issue tracker](https://github.com/CodyWan1990/noc-x/issues/new/choose) for the shell, nx-picom, and the bundled XRandR, bspwm, and sxhkd plugins. The Noctalia team is unaffiliated with this fork and does not maintain it. Please keep Noc-X questions and reports here.

If you suspect a store or third-party plugin, try disabling it and repeating the steps. If the problem persists, include those steps in your Noc-X report. For issues specific to that plugin, check its documentation and contact its maintainer only if they support Noc-X.

## Design Principles

- Direct X11 + OpenGL ES only -- no toolkit overhead
- Minimal scene graph, domain-specific to shell UI
- Packaging should work across all major Linux distros: Arch, NixOS, Fedora, Gentoo, Debian, Void, openSUSE

## Stack

Direct project dependencies are listed below; transitive dependencies are owned by their providing system packages.

| Layer                      | Library                                                                                                                                                             |
| -------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| X11                        | Xlib, XCB, XRandR, XInput2, XFixes, XTest, XScreenSaver                                                                                                             |
| Workspaces                 | bspwm IPC and bspc                                                                                                                                                  |
| Lockscreen                 | i3lock                                                                                                                                                              |
| Keyboard                   | `xkbcommon`                                                                                                                                                         |
| Rendering                  | `EGL`, `OpenGL ES 2.0+` (`libepoxy` fallback)                                                                                                                       |
| Dynamic loading            | `libdl` when provided separately by the platform                                                                                                                    |
| Text                       | `cairo`, `cairo-ft`, `pango`, `pangocairo`, `pangoft2`, `harfbuzz`, `freetype2`, `fontconfig`                                                                       |
| Images                     | `Wuffs` (vendored), `stb_image_resize2`, `stb_image_write`, `libwebp`, `libjxl`, `libjxl_threads`, `librsvg`, `libheif` (optional, loaded at runtime with `dlopen`) |
| IPC and service runtime    | `sdbus-c++`, `glib-2.0`, `gobject-2.0`, `gio-2.0`                                                                                                                   |
| Audio                      | `libpipewire-0.3`, `wireplumber-0.5`, `libsndfile`                                                                                                                  |
| Authentication             | `polkit-agent-1`, `polkit-gobject-1`                                                                                                                                |
| Credentials and encryption | `libsecret-1`, `libsodium`                                                                                                                                          |
| HTTP                       | `libcurl`                                                                                                                                                           |
| XML                        | `libxml2`                                                                                                                                                           |
| Calendar data              | `libical`                                                                                                                                                           |
| Config                     | `tomlplusplus`                                                                                                                                                      |
| JSON                       | `nlohmann/json`                                                                                                                                                     |
| Markdown                   | `md4c`                                                                                                                                                              |
| Fuzzy matching             | `fzy` (vendored)                                                                                                                                                    |
| Math expressions           | `libqalculate`                                                                                                                                                      |
| Scripting                  | `Luau` (vendored)                                                                                                                                                   |
| Theme generation           | Material Color Utilities (vendored)                                                                                                                                 |
| Memory allocation          | `jemalloc` (optional)                                                                                                                                               |

## Code Style

Run `just format` before committing and `just format-check` to check. Both run a code half (`format-code`, `format-code-check`) and a docs half (`format-docs`, `format-docs-check`), which you can also run on their own.

Code formatting accepts [clang-format](https://clang.llvm.org/docs/ClangFormat.html) 23 or newer and covers `lib/`, `src/`, and `tests/`. The code recipes reject formatter versions older than 23 and print the version in use.

CI runs `just format-code-check` and `just lint` on Arch with clang-format and clang-tidy 23, and fails if the installed major differs. Newer versions may produce different formatting or diagnostics, so a local check with a newer toolchain does not guarantee CI will pass. Use version 23 to reproduce or resolve CI formatting and lint failures.

For CI parity, install `clang` on Arch (currently 23). If your distribution installs Clang 23 outside the default PATH, prepend its binary directory when running either recipe, for example `PATH=/usr/lib/llvm23/bin:$PATH just format-code-check`. Keep editor formatting on the same version as your command-line formatter.

The repository uses `tools/remark/format.mjs` to format Markdown and MDX for GitHub. Its dependencies are pinned in `tools/remark/package-lock.json`; the docs recipes need Node.js and npm and install them into `tools/remark/node_modules` on first use. Do not hard-wrap prose: the formatter writes each paragraph, list item, and table cell on one line, keeping GitHub alert markers (`> [!NOTE]`) on their own line. It refuses to write a result whose parsed document differs from the input beyond whitespace. CI runs `just format-docs-check`.

For editor integration, `just configure` creates a root `compile_commands.json` symlink to the selected Meson build directory. Run `just configure`, `just configure release`, or `just configure asan` for the build mode you want clangd to use.

The repo also includes `lefthook.yml`. Run `lefthook install` to install the pre-commit hook; it runs `just format-code` when C++ files are staged and `just format-docs` when Markdown or MDX files are staged, then refreshes the git index for tracked formatting changes.

### Lint

Code must pass clang-tidy with warnings treated as errors. `just lint` checks the whole tree; while iterating, lint only the `.cpp` files you touched:

```sh
just lint src/shell/settings/settings_registry.cpp
```

Headers are linted through the `.cpp` files that include them. Fix every finding before opening a pull request.

sdbus-c++ async reply handlers take the error as `std::optional<sdbus::Error>` by value. sdbus-c++ releases before 2.3 (shipped by Fedora 44, Debian 13, and Ubuntu 26.04) do not recognize a `const&` error parameter, so the code fails to compile there even though it builds on Arch. Suppress the resulting clang-tidy finding on that lambda with `// NOLINT(performance-unnecessary-value-param)`. The `Build (Fedora 44)` CI job guards this.

### Naming Conventions

|                        | Convention           | Example              |
| ---------------------- | -------------------- | -------------------- |
| Files                  | snake_case           | `widget_factory.cpp` |
| Directories            | snake_case           | `shell/bar/widgets/` |
| Types / Classes        | PascalCase           | `WidgetFactory`      |
| Functions / Methods    | camelCase            | `createWidget()`     |
| Variables / Parameters | camelCase            | `busName`            |
| Private members        | m_camelCase          | `m_changeCallback`   |
| Enumerators            | PascalCase           | `TextAlign::Center`  |
| Macros                 | SCREAMING_SNAKE_CASE | `MAX_SIZE`           |

clang-format inserts braces around every control statement body and clang-tidy enforces the naming table for enumerators and private members.

Scoped enums (`enum class`) use an explicit `std::uint8_t` underlying type where it makes sense.

Getters are the noun, without a `get` prefix: `width()`, `selected()`, `textureManager()`.

D-Bus wire-protocol string literals, such as `player["bus_name"]`, stay snake_case because they are wire names, not C++ identifiers.

### Source Conventions

- `lib/` and `src/` are the include roots; project includes are relative to them (`#include "ui/controls/button.h"`, `#include "app/application.h"`).
- `lib/` (`core`, `i18n`, `render`, `ui`, `util`, `display`) is the self-contained `noc-x-ui` library (`noc_x_ui_dep`) plus the opt-in codec pack (`noc_x_ui_codecs_dep`, `lib/render/codecs/`). It compiles with only `lib/` and its own generated protocol headers on the include path, so it cannot include shell code from `src/`, and nothing in `lib/` references files outside it. Code that only the shell uses belongs in `src/`, even when it looks generic. See ARCHITECTURE.md for what the application supplies at startup.
- `lib/meson.build` defines the UI and codec libraries. The root `meson.build` defines the shell, helper, compositor subproject, and tests.
- Library tests link `noc_x_ui_dep` (or `noc_x_ui_codecs_dep`) and `tests/test_identity.cpp`, which sets the shell's identity before `main()`. Tests of shell code link `noc_x_core_dep`, which includes `tests/test_shell_library.cpp`: it calls `configureSharedLibrary()` before `main()`, as the shell does.
- Headers and sources are co-located; there is no separate `include/` tree.
- Use `[[nodiscard]]` only where ignoring the result is likely a bug: a call with side effects that reports failure or hands back something the caller must own, consume or keep (a handle, token or id), and `&&` builders. Mark result and status types with `struct [[nodiscard]] Name` instead of each function that returns them. Getters and pure functions go without it.

### Standalone UI library consumers

A consumer copies `lib/` and runs `subdir('lib')` to obtain `noc_x_ui_dep`. The core does not configure or build the codec pack, probe its dependencies, or require `lib/render/codecs/` or `lib/third_party/`. Install an application-owned `ImageDecoder` when supplying your own image formats.

To enable the bundled codec pack, set `noc_x_ui_build_codecs = true` before `subdir('lib')` and link `noc_x_ui_codecs_dep`. This also defines `noc_x_ui_codecs_lib`. `noc_x_ui_system_wuffs = true` selects system Wuffs headers when the codec pack is enabled. Noc-X explicitly enables the pack; its existing image support and dependencies are unchanged.

Applications with their own asset layout call `paths::setAssetRoots({.application = applicationAssets, .library = libraryAssets})` from `core/files/resource_paths.h` once at startup, before any asset lookup or workers. The application chooses its canonical environment/install paths and validates its own required files. The library validates both directories and requires regular `fonts/noctalia-tabler.ttf` and `fonts/tabler.json` files in the library root. The roots may be the same installed bundle or separate application and `lib/assets` directories. Relative roots are anchored to the working directory at configuration time. Invalid roots throw; explicit roots never enter discovery or require a translation catalog. Reconfiguration and configuration after the first lookup throw to preserve borrowed path references.

Without explicit roots, the shell keeps its existing application-bundle discovery through its environment override, executable location and install directory, identified by `translations/en.json`. Library discovery checks the application bundle and build-tree `lib/assets` for both the font and metadata; missing library assets are an error.

Plain single-line `Label` text with `TextEllipsize::Middle` uses a compact ellipsis run: remaining width stays outside the text instead of creating a gap next to the ellipsis. Pango still chooses grapheme boundaries and shapes the retained text. Start/end ellipsis, markup and multiline wrapping retain their existing layout.

VirtualGridAdapter can optionally expose strictly increasing section starts beginning at item zero, a fixed header height and pooled noninteractive header nodes. Item indices remain contiguous and each section starts a new row; empty section lists retain the flat layout. VirtualGridLayout supplies the common row/index geometry for layout, hits, area selection, item bounds, keyboard verticalIndex and scroll restoration. Headers and unused cells in short rows are background. Decorations bind separately per visible section so selection artwork cannot cross headings. Signed firstVisibleOffset values retain a heading above the first file; aligned scrollToIndex accepts that signed offset. Minimal reveal includes the heading when it fits with the target row. Section header/decoration nodes are pooled for the viewport plus overscan, and adapter replacement retires them. Consumer-owned grouping, labels, identities and persistence stay outside the library.

### Comments

Comments explain what the current code does and any non-obvious constraint a reader needs. Do not narrate history, rejected alternatives, or "why we don't do X"; git holds that. If a comment is longer than the code it describes, cut it down.

## Contribution Rules

### One change per pull request

Keep each pull request to a single feature, fix, or refactor. Unrelated changes, including drive-by cleanups and formatting of untouched code, go in separate pull requests so each can be reviewed and reverted on its own.

### One canonical name, no fallbacks

Every config key, IPC name, path, and identifier has exactly one canonical name. Do not add aliases, "try name X then name Y" resolution, backwards-compatibility shims, or silent default chains that hide misconfiguration. When input is wrong or missing, fail or report it loudly instead of papering over it. A maintainer may explicitly request a migration path; do not add one unprompted.

This applies to identity and configuration, not runtime resilience. Graceful degradation of an operation, such as serving a cached last-known-good value when a network or IO call fails, is fine.

### User documentation

End-user documentation lives in [`docs/user/`](docs/user/) (MDX), with images under `docs/assets/`. Any change that adds, removes, or changes user-facing configuration, or behavior users need to know about to use or configure the shell, updates the relevant page in the same commit as the code. `docs/user/` is user documentation, not a feature changelog: don't document purely cosmetic or self-explanatory UI additions.

Use relative links to the corresponding `.mdx` files in [the user guide](docs/user/index.mdx) so links work on GitHub and in local checkouts.

### Vendored code

Do not patch vendored code under `third_party/` or `lib/third_party/` for Noc-X behavior; local edits are lost when the dependency is refreshed. Put compatibility code in Noc-X sources under `lib/` or `src/`, or fix the issue upstream and update the vendored snapshot from upstream.

### Palette colors

Fills, tints, and borders use a palette role: `surface_container_low` to `surface_container_highest` for raised backgrounds, the `*_container` roles for tinted fills, and `outline_variant` for borders. Do not blend a role with a hardcoded alpha (`colorSpecFromRole(ColorRole::Primary, 0.16F)`) to get a color the palette does not have; if no role fits, propose a new one. Alpha is for real transparency only: shadows, scrims, overlays, disabled content, and hover or pressed state layers, ideally through a named `Style` constant. `just role-alpha-check` (run in CI) counts role-plus-literal-alpha uses and fails when the count goes up; after removing some, run `just role-alpha-update` to lower the baseline.

### State colors

Interactive state uses three roles, each with one meaning:

- `primary`: chosen, applied, or active. A selected tab, the applied wallpaper, the file picked in a dialog, a multi-selection, an enabled toggle.
- `secondary`: where the keyboard is. A focused control, an arrow-key cursor, the highlighted result in a launcher-style list. Do not use `secondary` for other meanings in panels, dialogs, or applications.
- `hover`: under the pointer. Never `primary` or `secondary`.

When states overlap, focus beats chosen, and chosen beats hover. A solid `primary` or `secondary` fill only goes behind content drawn in the matching `on_` color, such as a button's label and glyph. Items that show icons, thumbnails, or other colored content use the container role instead, because a folder icon in the primary color would vanish on a `primary` fill. How a state is drawn depends on the kind of item:

| Item                                                                           | Focus                                     | Chosen                                                   | Focus on a chosen item                   |
| ------------------------------------------------------------------------------ | ----------------------------------------- | -------------------------------------------------------- | ---------------------------------------- |
| Controls (buttons, tabs, inputs, selects, toggles, checkboxes)                 | `secondary` ring, `Style::focusRingWidth` | `primary` fill, `on_primary` content                     | `secondary` fill, `on_secondary` content |
| Rows and tiles (file lists, launchers, menus, pickers, clipboard, stores)      | `secondary` ring, `Style::focusRingWidth` | `primary_container` fill, `on_primary_container` content | `secondary` ring over the chosen fill    |
| Thumbnails and cards shown through their outline (wallpapers, window previews) | `secondary` border                        | `primary` border                                         | `secondary` border                       |

`itemStateColors()` in `ui/palette.h` returns the fill and content colors for rows and tiles; draw focus on top with `focusRingColorSpec()`. `itemStateBorder()` returns the outline for thumbnails and cards.

Whether an item is chosen or only focused depends on what a click does. When a click runs the item (launcher, clipboard, window switcher, menus), the highlight marks where Enter acts: it is focus, always shown, and since nothing else marks it, the row also gets a `secondary_container` fill with `on_secondary_container` content under its ring (`highlightedItemColors()`), unless it is chosen. When a click picks the item and another control acts on it (a file dialog's Open button, a picker's confirm), the highlight is a choice, drawn as chosen.

Focus that code moves, such as a dialog focusing its first control on open, shows only after keyboard input: check `InputDispatcher::keyboardModality()`. Text inputs are the exception and show their ring on any focus.

## Testing

Unit tests are not required for every change. Choose the verification that exercises the changed behavior most directly, and describe it in the pull request's Testing section.

Add or modify a permanent unit test only when all of the following hold:

- It protects an observable, deterministic contract.
- A plausible future regression would have meaningful impact.
- Existing tests do not already cover the contract.
- The test would fail for a plausible broken implementation.
- The test is cheaper and more reliable than exercising the behavior in the running shell.

Unit tests are most valuable for configuration parsing and migration, persistent data, security boundaries, parsers and decoders, non-trivial state machines, and deterministic protocol transformations.

Do not add tests for trivial forwarding, getters, constants, duplicated implementation logic, implementation details, or visual behavior modelled through mocks. Rendering, layout, animation, X11 lifecycle, and compositor integration changes are verified in the real shell; do not synthesize brittle pointer-event or mock-based tests to avoid a visual check.

For bug fixes, reproduce the bug and confirm the reproduction no longer fails. Add a regression test only when it provides durable coverage beyond that check.

Write test checks with `TEST_CHECK` from `tests/test_check.h`, never `assert`. `assert` compiles away under `NDEBUG`, so a release build would pass a broken test silently; `TEST_CHECK` prints the failed expression with its file and line and exits non-zero. The header refuses to compile with `NDEBUG`, so test executables set `override_options: ['b_ndebug=false']` in `meson.build`.

Compare parsed floating-point values with an appropriate tolerance, not exact equality to a decimal literal. For double-precision fixtures near 1, use `std::abs(actual - expected) <= std::numeric_limits<double>::epsilon()`, as in the plugin manifest tests. This also accommodates excess precision on 32-bit x87 builds.

## Releases

Use [VERSION](VERSION) for the release number. Check the [source archive contents](PACKAGING.md#source-releases), build from a clean tree and test a staged install before publishing. See [MAINTAINERS.md](MAINTAINERS.md) for the release destination.

[CI](.github/workflows/ci.yml) builds debug versions of `noc-x` and `nx-picom` on Arch Linux and runs the test suite. Pushes to `main` or `master` also build on Fedora 44. CI does not publish packages, tags or releases.

## Commit Messages

Follow the Conventional Commits style used in the history: `type(scope): summary`, or `type: summary` when no scope helps. Use lowercase types such as `feat`, `fix`, `refactor`, `chore`, `test`, `i18n`, `ui`, or `config`, and a focused subsystem scope when useful, for example `refactor(bar): use widget option structs`. Keep the summary concise, imperative, and specific.

Default to the summary line alone. Add a body only when it carries information a reader would otherwise miss: a non-obvious root cause, a constraint that forced the approach, a behavior change users will notice, or a `Fixes #N` reference. Do not restate the diff or list touched files.

AI-assisted contributions are welcome. You may credit tools such as Codex in the commit message or a `Co-authored-by` trailer. Review and test what you submit. You remain responsible for every change.

## Pull Request Template

Use the [pull request template](.github/PULL_REQUEST_TEMPLATE.md) to describe the change and the checks you ran. Include screenshots for visible changes.

## Translations

Noc-X inherits translations from Noctalia. Use `assets/translations/en.json` as the source catalog for new strings and keep locale updates in separate translation changes. The optional import and export scripts require `NOC_X_TRANSLATION_API_URL`. Uploads also require `NOC_X_TRANSLATION_PUSH_SECRET` and target the `noc-x` project.

Keep the `common` namespace narrow, for actions shared across the UI. Settings labels live under `settings.widgets.settings.<config_key>.label` and `settings.widgets.settings.<config_key>.description`.

After adding or renaming translation keys, run:

```sh
python3 tools/i18n-check.py
```

## Project Layout

```text
lib/                Shared UI library (noc-x-ui); self-contained, built without src/ on its include path
  meson.build       Library targets (noc-x-ui, opt-in noc-x-ui-codecs), and dependencies
  assets/fonts/     Glyph font and Tabler metadata the library loads
  third_party/
    wuffs/          Raster image decoding for the codec pack (vendored)
  core/             Application identity, UI strings hook, logging, timers, resource paths, input chords
  i18n/             Translation catalog and language tag handling
  render/
    animation/      Animation manager, easing, motion settings
    backend/        GLES render backend, framebuffers, texture manager
    codecs/         Opt-in codec pack: raster/SVG/HEIF decoders, image encoders, thumbnails
    core/           Render data types, image decoder interface, texture caches
    programs/       GLES shader programs
    scene/          Scene graph nodes and pointer input dispatch
    text/           Cairo/Pango text and glyph rendering
  ui/
    controls/       Reusable controls (Button, Input, Label, Select, Slider, Box, ...)
  util/             Generic helpers
  display/          Surface rendering, input events, popup geometry and output scaling
src/
  main.cpp          Entry point
  app/              Application bootstrap, build info, main loop, poll sources
  calendar/         CalDAV, Google Calendar, iCalendar parsing, polling
  capture/          Screenshots, screencopy capture, region overlay
  compositors/      Compositor detection, runtime adapters, workspace/output/keyboard backends
  config/           Configuration schema, validation, hot reload, state store, overrides
    schema/         Typed config schema engine
  dbus/             Session/system bus wrappers and service integrations
    accounts/       AccountsService user metadata
    bluetooth/      BlueZ service and pairing agent
    idle/           Screensaver D-Bus service
    logind/         logind integration
    modem/          ModemManager cellular integration
    mpris/          Media player integration and artwork cache
    network/        NetworkManager, wpa_supplicant, and secret agent integration
    notification/   Desktop notification D-Bus service
    polkit/         Polkit authentication agent
    power/          power-profiles-daemon integration
    tray/           StatusNotifierItem watcher/host
    upower/         Battery and power device integration
  debug/            Debug D-Bus service
  hooks/            User hook state and hook manager
  idle/             Idle manager, inhibitor, grace overlay
  ipc/              IPC client/service, CLI command parsing, plugin pixel stream companion protocol
  launcher/         Launcher providers (apps, emoji, calculator, sessions, windows, plugins), fuzzy matching
  net/              HTTP client, URI parsing, URL opening
  notification/     Notification model, manager, filtering, history
  pipewire/         PipeWire audio service, sound playback, spectrum analyzer
  scripting/        Luau plugin runtime, manifests, registry, source management, bindings
  shell/
    backdrop/       Backdrop layer surfaces
    bar/            Bar surface, instance, widget base/factory
      widgets/      Bar widget implementations
    clipboard/      Clipboard history panel and paste helpers
    control_center/ Control center panel, tabs, shortcut registry
    controls/       Shell-owned controls: markdown view, search picker, color and glyph pickers
    desktop/        Desktop widget host, factory, layout, editor support
      widgets/      Desktop widget implementations
    dialogs/        Dialog popup hosts; file, color, glyph, and search picker dialogs
    dock/           Dock surface, model, pinned apps, context menu
    greeter/        Greeter appearance sync
    launcher/       Launcher panel
    lockscreen/     Session lock surfaces and lockscreen widgets
    notification/   Notification toasts
    osd/            On-screen display overlays
    overview/       Overview capture helpers
    panel/          Panel base, manager, attached-panel context
    polkit/         Polkit prompt panel
    render/         Shell-only custom draw nodes, shader programs, and render styles
    screen_corners/ Screen corner overlays
    session/        Session panel and action runners
    settings/       Settings window, setting controls, registries, popups
    setup_wizard/   First-run setup wizard
    surface/        Shared shell surface geometry and shadow helpers
    switcher/       Window switcher UI
    tooltip/        Tooltip manager
    tray/           Tray drawer and D-Bus menu UI
    visuals/        Audio visualizer and graph controls
    wallpaper/      Wallpaper surfaces, paths, picker panel
    display/        X11 surfaces, popups, clipboard and window metadata
    widgets_editor/ Background widget editor
  system/           Desktop entries, directory scanning, brightness, weather, location, system monitor, hardware services
  theme/            Palette generation, templates, theme service, template application
  time/             Time service, polling, and time formatting
assets/
  fonts/            Bundled Noctalia Tabler and UI fonts
  sounds/           Notification and UI sounds
  templates/        Built-in theme templates
  translations/     Exported translation catalogs
tests/              Unit tests and config validation fixtures
tools/              Developer and translation helper scripts
nix/                Nix package, module, and dev shell definitions
third_party/
  fzy/            Fuzzy matching (vendored)
  luau/           Plugin scripting runtime (vendored)
  material_color_utilities/ Material Design color generation (vendored)
```

## Debugging

All debug commands use the `dev.noctalia.Debug` D-Bus service, available at runtime.

```sh
# Enable verbose debug logs
gdbus call --session --dest dev.noctalia.Debug --object-path /dev/noctalia/Debug --method dev.noctalia.Debug.SetVerboseLogs true

# Disable verbose debug logs
gdbus call --session --dest dev.noctalia.Debug --object-path /dev/noctalia/Debug --method dev.noctalia.Debug.SetVerboseLogs false

# Check current verbose log state
gdbus call --session --dest dev.noctalia.Debug --object-path /dev/noctalia/Debug --method dev.noctalia.Debug.GetVerboseLogs

# Emit an internal notification (app_name, summary, body, timeout_ms, urgency 0-2)
gdbus call --session --dest dev.noctalia.Debug --object-path /dev/noctalia/Debug --method dev.noctalia.Debug.EmitInternalNotification "Noc-X" "Test" "Hello from debug" 5000 1
```

### Crash output

When reporting a crash, include the complete terminal output from the process if it is available. Do not paste only `Segmentation fault`; that line does not contain a useful stack trace or the error context.

### ASan crash reports

AddressSanitizer (ASan) can find memory errors that a normal build reports only as a crash. It requires a temporary source build; it does not replace the Noc-X package you already use.

Install the source-build dependencies for your distribution using the commands in [BUILDING.md](BUILDING.md#dependencies), then clone the repository:

```sh
git clone https://github.com/CodyWan1990/noc-x.git
cd noc-x
```

Stop the Noc-X instance started by your compositor, then configure and build ASan:

```sh
just configure asan && just build asan
```

Start the ASan binary in the foreground and save its output:

```sh
ASAN_OPTIONS=log_path=/tmp/noc-x-asan ./build-asan/noc-x 2>&1 | tee noc-x-asan-terminal.log
```

Reproduce the crash once. If Noc-X does not exit, press `Ctrl+C`. Attach both `noc-x-asan-terminal.log` and every `/tmp/noc-x-asan.*` file to the GitHub issue. The files in `/tmp` preserve the ASan report if the crash takes down the terminal. If the build or startup fails, attach that complete output instead.
