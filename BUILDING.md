# Building Noc-X from source

Use [the quick start](README.md#build-from-source) for a system install. The commands below assume you are in the root of the [Noc-X source tree](https://github.com/CodyWan1990/noc-x). The shell, nx-picom and vendored libraries are in this repository. No submodule checkout is needed.

## Dependencies

Use Meson 1.1 or newer, Ninja, pkg-config and a C++23 toolchain. The optional `just` recipes use Bash.

The bspwm shell requires the pkg-config modules `x11`, `xrandr`, `xi`, `xext`, `xcb`, `xcb-xfixes`, `xcb-xtest` and `xcb-screensaver`. The test suite uses the same X11 development libraries. Install `bspc` for window management and `i3lock` for X11 locking.

With tests enabled, Meson registers `x11_smoke` when Python 3, dbus-run-session, Xvfb, xvfb-run, xauth, bspwm, bspc, xdotool and xclip are available. Run `meson test -C build x11_smoke --print-errorlogs` with your build directory. The test uses a temporary home, private D-Bus session and virtual X display. Install xrandr, setxkbmap and i3lock to exercise Night Light, keyboard layout cycling and the lock handoff on the virtual display.

The default build includes `nx-picom`. It needs libev, libconfig ≥ 1.7, uthash, pixman, libepoxy, PCRE2, Xlib-XCB and the XCB composite, damage, GLX, present, RandR, render, shape, sync, XFixes, image, renderutil and util development packages. To build only the shell and helper, configure Meson with `-Dnx_picom=false`.

The package lists below target recent distribution releases. Check for WirePlumber 0.5 and `stb/stb_image_resize2.h` if you are building on an older system. If your distribution lacks libconfig 1.7, use a newer package or build with `-Dnx_picom=false` and supply your own X11 compositor.

### Arch

```sh
sudo pacman -S git meson ninja pkgconf gcc just \
  libx11 libxrandr libxi libxext libxcb \
  libev libconfig libepoxy pixman pcre2 uthash xcb-util xcb-util-image xcb-util-renderutil \
  libglvnd freetype2 fontconfig \
  cairo pango harfbuzz \
  libxkbcommon glib2 \
  libsecret libsodium \
  sdbus-cpp libpipewire wireplumber polkit \
  curl libwebp libjxl libsndfile librsvg \
  libqalculate libxml2 \
  md4c tomlplusplus libical \
  nlohmann-json stb \
  jemalloc
```

### Fedora

```sh
sudo dnf install git meson ninja-build pkgconf-pkg-config gcc-c++ just \
  libX11-devel libXrandr-devel libXi-devel libXext-devel libxcb-devel \
  libev-devel libconfig-devel libepoxy-devel pixman-devel pcre2-devel uthash-devel xcb-util-devel xcb-util-image-devel xcb-util-renderutil-devel \
  libEGL-devel mesa-libGLES-devel \
  freetype-devel fontconfig-devel \
  cairo-devel pango-devel harfbuzz-devel \
  libxkbcommon-devel glib2-devel \
  libsecret-devel libsodium-devel \
  sdbus-cpp-devel pipewire-devel wireplumber-devel \
  polkit-devel libcurl-devel libwebp-devel libjxl-devel libsndfile-devel librsvg2-devel \
  libqalculate-devel libxml2-devel \
  md4c-devel tomlplusplus-devel libical-devel \
  json-devel stb_image_resize2-devel stb_image_write-devel \
  jemalloc-devel
```

### openSUSE Tumbleweed / Slowroll

```sh
sudo zypper install git meson ninja pkg-config gcc-c++ just \
  libX11-devel libXrandr-devel libXi-devel libXext-devel libxcb-devel \
  libev-devel uthash-devel 'pkgconfig(libconfig) >= 1.7' 'pkgconfig(epoxy)' 'pkgconfig(pixman-1)' \
  'pkgconfig(libpcre2-8)' 'pkgconfig(x11-xcb)' 'pkgconfig(xcb-util)' 'pkgconfig(xcb-image)' 'pkgconfig(xcb-renderutil)' \
  Mesa-libEGL-devel Mesa-libGLESv2-devel \
  freetype2-devel fontconfig-devel \
  cairo-devel pango-devel harfbuzz-devel \
  libxkbcommon-devel glib2-devel \
  libsecret-devel libsodium-devel \
  sdbus-cpp-devel pipewire-devel wireplumber-devel \
  polkit-devel libcurl-devel libwebp-devel libjxl-devel libsndfile-devel librsvg-devel \
  libqalculate-devel libxml2-devel \
  md4c-devel tomlplusplus-devel libical-devel \
  nlohmann_json-devel stb-devel \
  jemalloc-devel
```

### Debian / Ubuntu

```sh
sudo apt install git meson ninja-build pkg-config g++ just \
  libx11-dev libxrandr-dev libxi-dev libxext-dev libxcb1-dev libxcb-xfixes0-dev libxcb-xtest0-dev libxcb-screensaver0-dev \
  libev-dev libconfig-dev libepoxy-dev libpixman-1-dev libpcre2-dev uthash-dev libx11-xcb-dev \
  libxcb-composite0-dev libxcb-damage0-dev libxcb-glx0-dev libxcb-present-dev libxcb-randr0-dev \
  libxcb-render0-dev libxcb-shape0-dev libxcb-sync-dev libxcb-image0-dev libxcb-render-util0-dev libxcb-util-dev \
  libegl-dev libgles-dev \
  libfreetype-dev libfontconfig-dev \
  libcairo2-dev libpango1.0-dev libharfbuzz-dev \
  libxkbcommon-dev libglib2.0-dev \
  libsecret-1-dev libsodium-dev \
  libsdbus-c++-dev libpipewire-0.3-dev libwireplumber-0.5-dev \
  libpolkit-agent-1-dev libpolkit-gobject-1-dev \
  libcurl4-openssl-dev libwebp-dev libjxl-dev libsndfile1-dev librsvg2-dev \
  libqalculate-dev libxml2-dev \
  libmd4c-dev libtomlplusplus-dev libical-dev \
  nlohmann-json3-dev libstb-dev \
  libjemalloc-dev
```

### Void Linux

The compositor dependencies follow the [Void picom package](https://github.com/void-linux/void-packages/blob/master/srcpkgs/picom/template).

```sh
sudo xbps-install base-devel meson ninja pkg-config git \
  libX11-devel libXrandr-devel libXi-devel libXext-devel libxcb-devel libepoxy-devel \
  libev-devel libconfig-devel pixman-devel pcre2-devel uthash xcb-util-devel xcb-util-image-devel xcb-util-renderutil-devel \
  MesaLib-devel libglvnd-devel cairo-devel \
  pango-devel fontconfig-devel freetype-devel \
  harfbuzz-devel libxkbcommon-devel pipewire-devel wireplumber-devel \
  libsecret-devel libsodium-devel \
  libcurl-devel libwebp-devel libjxl-devel libsndfile-devel \
  basu-devel sdbus-c++-devel \
  libmd4c-devel tomlplusplus-devel libical-devel \
  json-c++ stb \
  polkit-devel librsvg-devel libqalculate-devel libxml2-devel jemalloc-devel
```

### aerynOS

The command below covers the base shell libraries. Install Git, Ninja, pkg-config and the [X11 and nx-picom development dependencies](#dependencies) separately. Check the compositor modules before configuring the default build.

```sh
pkg-config --print-errors --exists 'libconfig >= 1.7' epoxy pixman-1 libpcre2-8 x11-xcb xcb-util xcb-image xcb-renderutil \
  xcb-composite xcb-damage xcb-glx xcb-present xcb-randr xcb-render xcb-shape xcb-sync xcb-xfixes
```

You also need libev and the `uthash.h` header.

```sh
sudo moss pkg add meson gcc clang just \
  libglvnd-devel freetype-devel fontconfig-devel \
  cairo-devel pango-devel harfbuzz-devel \
  libxkbcommon-devel glib2-devel \
  libsecret-devel libsodium-devel \
  sdbus-cpp-devel pipewire-devel wireplumber-devel polkit-devel \
  curl libwebp-devel libjxl-devel libsndfile-devel librsvg-devel \
  libqalculate-devel libxml2-devel \
  md4c-devel tomlplusplus-devel libical-devel \
  nlohmann-json stb \
  jemalloc-devel
```

### Common requirements

The repository includes `Wuffs`, `Luau`, `fzy`, and Material Color Utilities. Packagers who ship these separately can link them with `-Dsystem_libraries=true`; see [PACKAGING.md](PACKAGING.md).

System packages required beyond the X11/GL stack: `libwebp` handles WebP decoding and encoding (thumbnails, screenshots), `libjxl` handles JPEG XL decoding and screenshot encoding, `libsndfile` decodes shell sound effects (WAV, FLAC, Ogg/Vorbis, Opus, MP3, and AIFF), and Wuffs handles the other supported raster image formats. `libqalculate` powers the launcher calculator (arithmetic, unit and currency conversion).

HEIC, HEIF, and AVIF decoding is optional and needs no build-time package: Noc-X loads `libheif.so.1` with `dlopen` the first time it meets such an image. Install `libheif` with its AV1 (dav1d or aom) and HEVC (libde265) decoder plugins to use those formats; on Fedora the HEVC plugin comes from RPM Fusion's `libheif-freeworld`.

Polkit agent support requires development files that provide the `polkit-agent-1` and `polkit-gobject-1` pkg-config modules. Some distros ship these in the runtime `polkit` package, while split-package distros use names such as `polkit-devel`, `polkit-dev`, or `libpolkit-agent-1-dev` / `libpolkit-gobject-1-dev`.

PipeWire libraries/headers are sufficient to build Noc-X, but the PipeWire daemon is required for audio features at runtime. Noc-X remains running and reconnects in the background while the daemon is unavailable. If your distro splits the PipeWire libraries and daemon into separate packages, make sure you have both installed.

`upower` is an optional dependency used for battery and power device integration.

`ddcutil` is an optional dependency used for controlling monitor brightness.

Credential and encrypted-state persistence requires a Secret Service provider at runtime, such as GNOME Keyring, KWallet, or KeePassXC. `libsecret` is the client library and does not provide the session service by itself. Noc-X continues to run when no provider is available, but features requiring durable secrets cannot persist them. CalDAV accounts may instead read their password from one explicitly configured regular file, which supports secret provisioners such as agenix and sops-nix without installing a Secret Service provider. Google refresh tokens and other writable credentials still require Secret Service. Encrypted state, including clipboard history and the calendar event cache, may instead read one storage master key from an explicitly configured file.

`jemalloc` is recommended but optional. It reduces memory fragmentation in long-running sessions, and on glibc systems it is used automatically when detected. Use Meson's `-Djemalloc=enabled` or `-Djemalloc=disabled` option to require or disable it explicitly.

Sanitizer runtime packages are only needed for ASan/UBSan builds configured with `just configure asan`.

Use a C++23 compiler and standard library. See the [toolchain notes](PACKAGING.md#compilers--linkers).

## Runtime tools

Run Noc-X in an X11 session with bspwm and its `bspc` command. The default build starts nx-picom on screens without a compositor. See the [bspwm startup example](README.md#running-on-x11).

| Feature                                    | Install or configure                                            |
| ------------------------------------------ | --------------------------------------------------------------- |
| Restart guard in the bspwm example         | `pgrep` with `--env` support (procps-ng)                        |
| Screen locking                             | `i3lock`                                                        |
| Prevent screen blanking in bspwm           | `xset`                                                          |
| Display layout and keyboard layout cycling | `xrandr` and `setxkbmap`                                        |
| Bundled plugins and toolkit templates      | Python 3                                                        |
| Global shortcuts and key capture           | `sxhkd` and Python Xlib                                         |
| Application picker                         | Python GObject bindings and `gtk-launch`                        |
| GTK theme switching                        | adw-gtk3 and a running xsettingsd with a user configuration     |
| Qt palettes                                | qt5ct and qt6ct with a matching platform theme set before login |

For example, on Fedora install the runtime tools for the features you use.

```sh
sudo dnf install bspwm procps-ng sxhkd i3lock xrandr xset setxkbmap python3 python3-xlib python3-gobject gtk3 \
  adw-gtk3-theme xsettingsd qt5ct qt6ct
```

For [GTK and Qt setup](docs/user/templates/official/gtk-qt.mdx), start xsettingsd before Noc-X if it is your XSettings provider. Keep only one provider per display. Enable the desired templates in Settings.

## Building and installing

### Release build

The default prefix is `/usr/local`. Run setup once in a new build directory.

```sh
meson setup build-release --buildtype=release
meson compile -C build-release shell
sudo meson install -C build-release --no-rebuild
```

The `shell` target includes Noc-X and nx-picom. To limit memory usage, add `-j 4` to the compile command. To enable CPU-specific optimizations for this computer, pass `-Dnative_optimizations=true` at setup.

### Per-user install

Use a separate build directory so the installation paths match the prefix compiled into the programs.

```sh
meson setup build-local --buildtype=release --prefix="$HOME/.local"
meson compile -C build-local shell
meson install -C build-local --no-rebuild
```

Include `$HOME/.local/bin` in the X11 session's `PATH` before bspwm starts. Check `command -v noc-x` and `command -v nx-picom` if you have multiple installations.

### Updating an existing install

After updating your source checkout, reuse the original build directory and prefix. For example, for a system install in `build-release` run

```sh
meson compile -C build-release shell
sudo meson install -C build-release --no-rebuild
```

If you started with `build-x11`, substitute it for `build-release` in both commands. For a per-user install, use `build-local` and omit `sudo`. Log out and back in to load the updated binaries. Your personal configuration and GUI settings live outside the install prefix.

### Just recipes

If you use [just](https://github.com/casey/just), the release recipes enable link-time optimization.

```sh
just configure release
just build release
sudo just install release
```

The install recipe uses the existing build. The matching uninstall recipe is `just uninstall release` with the same permissions used for installation.

To try the build on X11, run `just run release`. The shell starts the bundled nx-picom when needed. Use `just run-picom release` to test the compositor separately on a screen without a compositor. Omit `release` for a debug build.

### Debug build

```sh
# Debug build in build-debug/ for local development and troubleshooting.
just configure
just build

# Test your local debug build with
just run
```

Unit tests are not compiled by `just build`, which targets the shell and the enabled compositor. Build and run them explicitly with `just test` (use `just test release` to force them on for a release build). Direct Meson users can control test target generation with the `-Dtests=enabled|disabled|auto` option. Production sources compile once into an internal static library shared by the shell and test executables.

### Installed files

By default, Meson installs the shell, compositor, desktop entries, icons, and runtime assets under the configured prefix.

```text
/usr/local/bin/noc-x
/usr/local/bin/nx-picom
/usr/local/share/noc-x/assets/...
/usr/local/share/icons/hicolor/<size>x<size>/apps/noc-x.png
```

Noc-X needs the shipped `assets/` tree at runtime, and X11 session locking needs `i3lock`. Copying only the `noc-x` binary is not enough.

Firefox theming uses the built-in template `post_action = "firefox-theme"` (same pattern as `kde-color-scheme`) plus the [Pywalfox](https://addons.mozilla.org/en-US/firefox/addon/pywalfox/) browser extension. Manual host helpers: `noc-x firefox-theme --help`.

Portable bundle layouts are also supported:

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

See [PACKAGING.md](PACKAGING.md#runtime-asset-lookup) for the full runtime asset lookup order.
