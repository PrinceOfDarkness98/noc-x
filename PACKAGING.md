# Packaging Noc-X

These notes cover the X11 fork and its bundled compositor. See [BUILDING.md](BUILDING.md) for source dependencies and install commands.

## Package description

Use this exact short description for package metadata (`pkgdesc`, `Summary`, AppStream, etc.):

> A sleek, customizable desktop shell crafted for X11.

## Identity

| Component       | Value                                                                                                                                            |
| --------------- | ------------------------------------------------------------------------------------------------------------------------------------------------ |
| Package         | `noc-x`                                                                                                                                          |
| Version         | [VERSION](VERSION)                                                                                                                               |
| License         | [MIT](LICENSE) for the shell, [MPL-2.0 and MIT](subprojects/nx-picom/COPYING) for nx-picom. See [CREDITS.md](CREDITS.md) for other dependencies. |
| Binaries        | `noc-x` and `nx-picom`                                                                                                                           |
| Desktop entries | `dev.noctalia.Noctalia.desktop` and `dev.noctalia.Noctalia.Annotator.desktop` retain their upstream IDs.                                         |
| Icon            | `noc-x` in the hicolor theme, shipped as PNGs from 16 to 512 pixels                                                                              |

## Source releases

Build from the [Noc-X repository](https://github.com/CodyWan1990/noc-x) or a source archive of the selected revision. Keep `subprojects/nx-picom/`, its nested test library, both asset trees, and the vendored sources in the archive. Include the shell and compositor licenses when redistributing packages.

## Maintenance Policy

Use [VERSION](VERSION) as the package version. Include the source revision in bug reports for development builds.

## Architectures / libc

First-class targets:

- `x86_64` (amd64)
- `aarch64` (arm64)

Linux only. There is no intentional arch-specific code path; other little-endian Linux arches may build if dependencies are available, but they are not first-class supported.

**musl**: known to build (e.g. Alpine / Void musl). Not first-class tested. `jemalloc` is glibc-only, on musl leave `-Djemalloc=disabled` (or `auto`, which skips it).

## Compilers / linkers

C++23 is required.

| Toolchain                   | Minimum       | Notes                                                                            |
| --------------------------- | ------------- | -------------------------------------------------------------------------------- |
| GCC + libstdc++             | **GCC 13+**   | Default on most distros                                                          |
| Clang + libstdc++ or libc++ | **Clang 16+** | libc++ needs Meson’s experimental-library flags (already wired in `meson.build`) |

Debian 12 “bookworm” needs a newer toolchain than the default `g++` (e.g. `g++-13` with `CXX=g++-13`).

No special linker is required. The default linker from the compiler driver is fine (**GNU ld** / gold, **lld**, **mold** via `-fuse-ld=` all work). Release builds pass `-Wl,--gc-sections` and `-Wl,--as-needed`, which those linkers support.

## Build

- Build system: [Meson](https://mesonbuild.com/) + Ninja. The repo’s [`justfile`](justfile) is convenience only; packaging can call Meson directly.
- Language / toolchain: see [Compilers / linkers](#compilers--linkers).
- Use a staging directory to inspect the package before installation.

```sh
meson setup build --buildtype=release --prefix=/usr
meson compile -C build shell
meson install -C build --no-rebuild --destdir "$PWD/package-root"
```

- Do **not** enable `-Dnative_optimizations=true` for distro packages (CPU-local codegen; not portable).
- Tests: `-Dtests=disabled` (or leave `auto`, which skips tests for release).
- `jemalloc`: recommended on glibc; Meson feature option `-Djemalloc=auto|enabled|disabled`. Only used on glibc builds.
- `system_libraries`: `-Dsystem_libraries=true` links system copies of the vendored libraries instead of building `third_party/`. See [Vendored](#vendored-no-system-package) for the expected layout.
- `-Dnx_picom=false` omits the bundled compositor. Its profile defaults to `~/.config/nx-picom/nx-picom.conf`.

Prefix/datadir are baked into the binary via `NOCTALIA_INSTALL_PREFIX` / `NOCTALIA_INSTALL_DATADIR`. Install with the same prefix you configured.

### Installed layout

```text
<prefix>/bin/noc-x
<prefix>/bin/nx-picom
<prefix>/share/noc-x/assets/...
<prefix>/share/applications/dev.noctalia.Noctalia.desktop
<prefix>/share/applications/dev.noctalia.Noctalia.Annotator.desktop
<prefix>/share/icons/hicolor/<size>x<size>/apps/noc-x.png
```

The shipped `assets/` tree is **required at runtime**. Shipping only the binary breaks fonts, translations, templates, glyphs, and sounds. X11 locking uses `i3lock`.

### Runtime asset lookup

Besides the prefix layout above, portable bundle layouts are supported:

```text
bundle/
  noc-x
  nx-picom
  assets/
```

```text
bundle/
  bin/noc-x
  bin/nx-picom
  share/noc-x/assets/
```

Noc-X resolves the asset root in this order:

1. `NOCTALIA_APP_ASSETS_DIR` (a warning is logged if it is set but invalid)
2. `assets/` next to the executable
3. `assets/` one level above the executable (this is how a `build-debug/` binary finds the source tree's `assets/`)
4. `../<datadir>/noc-x/assets` relative to the executable, when the configured Meson `datadir` is relative
5. `../share/noc-x/assets` relative to the executable
6. the compiled install path from Meson (`<prefix>/<datadir>/noc-x/assets`)

A candidate is only accepted if it contains `translations/en.json`. If none qualifies, Noc-X logs a warning and uses the compiled install path.

The shared UI library's own assets (the glyph font and its metadata, `lib/assets/` in the source tree) are resolved separately, in this order:

1. `NOCTALIA_LIBRARY_ASSETS_DIR` (a warning is logged if it is set but invalid)
2. the asset root resolved above; the library assets are installed into the same `share/noc-x/assets/` directory, so a bundle that copies the installed asset directory carries them
3. `lib/assets/` one level above the executable (this is how a `build-debug/` binary finds the source tree's `lib/assets/`)

A candidate is only accepted if it contains `fonts/noctalia-tabler.ttf` and `fonts/tabler.json`. If none qualifies, Noc-X exits with an error.

To run tests from an out-of-tree build directory, set both `NOCTALIA_APP_ASSETS_DIR=<src>/assets` and `NOCTALIA_LIBRARY_ASSETS_DIR=<src>/lib/assets`.

Meson leaves systemd activation to the packager. The sample user service is included with the shell assets.

### Shell completions

Static completion files are not shipped. Generate them from the freshly built binary and install them in the distribution's completion directories:

```text
./build-<mode>/noc-x completions bash  → share/bash-completion/completions/noc-x
./build-<mode>/noc-x completions zsh   → share/zsh/site-functions/_noc-x
./build-<mode>/noc-x completions fish  → share/fish/vendor_completions.d/noc-x.fish
```

This is intentionally a packaging step rather than a Meson install rule: executing the target binary during installation would break cross-compilation.

## Dependencies

The shell renders with X11 and OpenGL ES. The optional toolkit templates and plugin helpers have separate [runtime requirements](BUILDING.md#runtime-tools).

### Build-time (required)

Canonical list is the `dependency(...)` / header checks in [`meson.build`](meson.build), [`lib/meson.build`](lib/meson.build) and [the compositor build file](subprojects/nx-picom/src/meson.build). Distro package names differ; [BUILDING.md](BUILDING.md) has copy-paste install lines for common distros.

Notes packagers hit often:

- **stb** must provide `stb/stb_image_resize2.h` (and `stb/stb_image_write.h`). Older packages that only ship `stb_image_resize` are not enough. Meson fails the configure check if `stb_image_resize2` is missing.
- Meson requires **WirePlumber 0.5** (`wireplumber-0.5` pkg-config). 0.4 is not enough.
- The X11 shell requires pkg-config modules `x11`, `xrandr`, `xi`, `xext`, `xcb`, `xcb-xfixes`, `xcb-xtest` and `xcb-screensaver`. Include `bspc` for window and workspace integration and `i3lock` for session locking. A compositing manager provides transparency.

### Vendored (no system package)

Shipped under `third_party/`: Luau, fzy, Material Color Utilities; Wuffs ships under `lib/third_party/`, beside the shared UI library that uses it. Each carries its own license file beside the code.

With `-Dsystem_libraries=true`, Meson uses system copies of all four instead; the option is all-or-nothing. None of them ship pkg-config files, so Meson finds them by library and header name on the compiler search paths:

| Library                  | Libraries                                                                             | Headers                          |
| ------------------------ | ------------------------------------------------------------------------------------- | -------------------------------- |
| Wuffs                    | none (single-file release, compiled into Noc-X)                                       | `wuffs-v0.4.c`                   |
| fzy                      | `libfzy` (built from `src/match.c`)                                                   | `fzy/match.h`                    |
| Material Color Utilities | `libmaterial-color-utilities` (C++ implementation)                                    | `cpp/...` (upstream layout)      |
| Luau                     | `libLuau.Compiler`, `libLuau.Bytecode`, `libLuau.Ast`, `libLuau.VM`, `libLuau.Common` | `lua.h`, `lualib.h`, `luacode.h` |

Vendored versions: Wuffs 0.4.0-alpha.9, Luau 0.742 (0.724 also builds), fzy 1.1, Material Color Utilities C++ at upstream commit `1a34bd2` with abseil replaced by the standard library and missing standard includes added. The public headers do not use abseil, so a system copy built with or without abseil links the same way. Plugins only get the Luau language features of the linked release.

### Runtime

| Dependency                                   | Role                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| -------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| PipeWire **daemon** (+ WirePlumber 0.5)      | Audio, volume OSD, privacy indicators, spectrum. Libraries alone are not enough; without a running daemon those features stay off.                                                                                                                                                                                                                                                                                                                                                                                  |
| `bspwm` and `bspc`                           | Window actions and workspace integration                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| `sxhkd`, `xrandr`, `setxkbmap`               | Shortcuts, monitor controls and keyboard layouts                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
| Python 3                                     | Bundled X11 plugins, bspwm colors and GTK/Qt templates                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| Python Xlib, Python GObject and `gtk-launch` | Shortcut recording and the application picker                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| i3lock                                       | X11 session locking and authentication                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| Fontconfig / fonts                           | Text rendering (users still need usable fonts installed)                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| `git`                                        | Plugin git sources / auto-update invoke `git` on `PATH`                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| `upower`                                     | Optional: battery / power devices                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| `power-profiles-daemon`                      | Optional: power profile switching                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| `ddcutil`                                    | Optional: external monitor brightness                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| Secret Service provider                      | Optional but recommended for credential / encrypted-state persistence (GNOME Keyring, KWallet, KeePassXC, ...). `libsecret` is only the client library; without a session provider those features cannot persist secrets.                                                                                                                                                                                                                                                                                           |
| `sound-theme-freedesktop`                    | Shell sounds                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| `libheif` (`libheif.so.1`)                   | Optional but recommended: HEIC, HEIF, and AVIF decoding for wallpapers, thumbnails, clipboard previews, and notification images. Loaded with `dlopen` on first use, so it is neither a build dependency nor a link dependency; declare it as a weak dependency (Arch `optdepends`, Debian/Fedora `Recommends`). AVIF needs libheif's dav1d or aom decoder plugin; HEIC needs an HEVC decoder plugin such as libde265. Fedora's main `libheif` lacks the HEVC decoder; RPM Fusion's `libheif-freeworld` provides it. |

X11 session locking uses i3lock and its system authentication configuration.

## Startup and IPC

Start Noc-X from your X11 session or the desktop entry (`noc-x --daemon`). Control a running instance with `noc-x msg ...` (Unix socket under `XDG_RUNTIME_DIR`).

Keep the `.desktop` daemon Exec unless you intentionally package a different session integration. Prefer the canonical description above for `Comment=` / AppStream summary as well.

An experimental systemd user service is provided in `<prefix>/share/noc-x/assets/noc-x.service`. See the [service setup](docs/user/compositor-settings/systemd-service.mdx) for details.

## Session conflicts

On bspwm, Noc-X provides and registers:

- `org.freedesktop.Notifications`
- `org.kde.StatusNotifierWatcher` (system tray host)

Disable other notification daemons and StatusNotifier hosts before starting Noc-X. Run only one compositor per X11 display. The desktop entry IDs overlap with upstream Noctalia, so check for file conflicts when packaging both.

## User data paths

| Kind   | Default                                                                        |
| ------ | ------------------------------------------------------------------------------ |
| Config | `$XDG_CONFIG_HOME/noc-x` (`~/.config/noc-x`), e.g. `config.toml`               |
| State  | `$XDG_STATE_HOME/noc-x` (`~/.local/state/noc-x`), e.g. `settings.toml`, caches |
| Data   | `$XDG_DATA_HOME/noc-x` (`~/.local/share/noc-x`)                                |
| Logs   | `$XDG_CACHE_HOME/noc-x` (`~/.cache/noc-x`)                                     |

Override bases with `NOCTALIA_CONFIG_HOME`, `NOCTALIA_STATE_HOME`, `NOCTALIA_DATA_HOME` (each still appends `/noc-x`).

## Distribution defaults

To change Noc-X's defaults for every user on a system, install `*.toml` files into `/etc/xdg/noc-x/` (more precisely, `noc-x/` under each directory in `$XDG_CONFIG_DIRS`). They use the same format as the user config and load before it, so user files and `settings.toml` take precedence. Only set the keys you want to change. Anything left out keeps the built-in default, including the default bar, idle behaviors, and session actions.

```toml
# /etc/xdg/noc-x/10-distro.toml
[wallpaper.default]
path = "/usr/share/backgrounds/distro/default.png"
```

## Session components

Noc-X targets bspwm on X11. Noc-X starts the bundled `nx-picom` for transparency and desktop effects when the X11 screen has no compositor.

## Versioning

Prefer packaging **tagged releases** rather than random `main` snapshots unless you maintain a `-git` / nightly package on purpose.
