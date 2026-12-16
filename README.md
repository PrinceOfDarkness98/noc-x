<p align="center">
  <img src="docs/assets/noc-x.png" alt="Noc-X pixel art owl perched on an X against a striped sunset" width="384" />
</p>

<p align="center">
  <a href="#build-from-source">
    <img src="https://img.shields.io/badge/Build_Noc--X-FFC44A?style=for-the-badge" alt="Build Noc-X" height="46" />
  </a>
</p>

<p><br/></p>

<p align="center">
  <a href="VERSION">
    <img src="https://img.shields.io/badge/Noc--X-0.1-FF725E?style=for-the-badge&amp;labelColor=262338" alt="Noc-X 0.1" />
  </a>
  <a href="#running-on-x11">
    <img src="https://img.shields.io/badge/X11-bspwm-FFC44A?style=for-the-badge&amp;labelColor=262338" alt="X11 with bspwm" />
  </a>
  <a href="#nx-picom">
    <img src="https://img.shields.io/badge/nx--picom-bundled-C5A0FF?style=for-the-badge&amp;labelColor=262338" alt="Bundled nx-picom" />
  </a>
  <a href="#configuration">
    <img src="https://img.shields.io/badge/Configuration-FFF1CF?style=for-the-badge&amp;logo=gitbook&amp;logoColor=14121E" alt="Configuration" />
  </a>
</p>

# Noc-X

[Noc-X](https://github.com/CodyWan1990/noc-x) is an independent **hard fork of [Noctalia](CREDITS.md) built for X11**. It brings Noctalia’s bars, dock, widgets, and settings to bspwm, with a bundled compositor and tools for arranging monitors, managing workspaces, and recording shortcuts.

> [!NOTE]
> **AI disclosure** — AI tools have assisted with code, tests, and documentation in this fork. Generated suggestions can contain mistakes. Please review changes before deploying them and report any problems you find.

New installs start with **Almost NES**, a black, gray, and red palette inspired by the original console. Both dark and light modes include matching terminal colors. The [panoramic wallpaper](assets/noctalia-wallpaper.png) also comes in [18 desktop sizes](assets/wallpapers/almost-nes/), from 1280×720 to 4K and 5120×1440 ultrawide.

## What It Includes

- [nx-picom](#nx-picom), a custom build of picom v13 that follows the shape of Noc-X panels when blurring the desktop behind them.
- Three [bundled X11 plugins](#optional-x11-controls) for XRandR, bspwm, and sxhkd. Enable the ones you want in Settings.
- Multi-monitor bars with configurable widgets, taskbar, workspaces, system tray, media, network, battery, brightness, weather, clipboard, and custom script-backed widgets.
- Dock, launcher, control center, notification toasts/history, wallpaper picker, OSD overlays, lock screen, session panel, and desktop widgets.
- TOML configuration with hot reload, GUI-managed overrides, theme/palette support, template application, and IPC for runtime control.
- RandR display handling and Night Light, XKB keyboard layouts, clipboard history, screenshots, annotation, and a window switcher.

> [!WARNING]
> The **Noctalia plugin store** is available under **Settings → Plugins**. Compatibility with this X11 fork is **not guaranteed**. Plugins that depend on Wayland or a specific compositor may work only in part or fail to load. Please check [where to report issues](#reporting-issues) before opening a ticket.

## Build from source

Start with an X11 session running bspwm. Install the [build dependencies for your distribution](BUILDING.md#dependencies) and the [runtime tools](BUILDING.md#runtime-tools) for the features you want. Then build Noc-X and the bundled nx-picom from the same checkout.

```sh
git clone https://github.com/CodyWan1990/noc-x.git
cd noc-x
meson setup build-release --buildtype=release
meson compile -C build-release shell
sudo meson install -C build-release --no-rebuild
```

This installs both programs and their assets under `/usr/local`. For a [per-user install](BUILDING.md#per-user-install) or [upgrades](BUILDING.md#updating-an-existing-install), see the build guide.

> [!WARNING]
> The [Nix flake](flake.nix) and [NixOS, Home Manager, and Hjem modules](docs/user/getting-started/nixos.mdx) are **untested**. The Meson build above is the verified installation path.

## Running on X11

To start Noc-X at login, add this to `~/.config/bspwm/bspwmrc` if your session does not already start the shell.

```sh
if ! pgrep -u "$(id -u)" -x --env "DISPLAY=$DISPLAY" noc-x >/dev/null; then
    noc-x &
fi
```

The default build starts nx-picom if the X11 screen has no compositor. Remove separate nx-picom startup entries when switching to shell management. If you prefer to start your own compositor, disable **Manage nx-picom** in **Settings → Appearance → Motion**.

Run `noc-x msg settings-open` on the same `DISPLAY` to open Settings. Each display has its own IPC socket. The `--x11` flag remains valid in existing startup scripts. Version 0.1 reads `~/.config/noc-x/config.toml` and saves GUI settings in `~/.local/state/noc-x/settings.toml` by default.

Install `bspc` for workspace and window actions. Window screenshots include any windows covering the selected area.

### nx-picom

Noc-X manages only the nx-picom process it starts. **Settings → Appearance → Motion** controls shell animations, built-in window fades, built-in open, close, move and resize animations, and any move or resize animations configured in the nx-picom profile. **Window Fade Duration** sets the duration at 1× speed. Set it, **Move and Resize Animation** or **Blur Strength** to zero, or **Window Open/Close Animation** to **Profile**, to use the corresponding profile setting. Changing these controls restarts the managed compositor. Exiting Noc-X stops it.

**Settings → Appearance → Effects** sets shadow direction, X and Y offsets, and opacity for app windows and shell surfaces. Set opacity to zero to turn shadows off. Bars, panels, the dock and popups retain their own shadow toggles.

The first launch creates `$XDG_CONFIG_HOME/nx-picom/nx-picom.conf` (normally `~/.config/nx-picom/nx-picom.conf`). Edit this file to change effects. The compositor watches the file and preserves edits across restarts. Use `nx-picom --config /path/to/file` to select a different profile. It leaves system picom and Revenant profiles alone.

The shell supplies the visible blur regions for its dock, bar, notification cards and panels. An empty region disables blur while preserving shadows and room for magnified icons. A profile rule that disables blur for the entire dock overrides this feature.

### Session locking

Session locking uses `i3lock` for authentication and appearance. The lock widget editor is available, but its widgets do not appear on i3lock. See [BUILDING.md](BUILDING.md) for dependencies and the X11 smoke test.

### Optional X11 controls

Clear the Settings search box, then scroll down the sidebar to **Plugins**. Enable **Displays · XRandR** and click **Configure** on the same row.

You can also open **Settings → System** and look beside the **System** heading. If the button says **Enable XRandR controls**, click it once. The same button now reads **Displays · XRandR**. Click it to open the layout editor.

Drag the monitor boxes into position. Select a monitor to adjust its mode, scale or rotation, or set it as primary, then click **Preview layout**. Use **Keep changes** within 15 seconds or the previous layout returns. A kept layout is saved as the profile for the connected monitors. The enabled plugin applies the matching profile when Noc-X starts and when monitors are connected or disconnected, provided the saved modes and refresh rates are still supported. Layouts saved by plugin version 1.1 are not read; keep the layout once more to save it as a profile.

For a larger editor, turn on **Settings → System → System Settings window** and run `noc-x msg system-settings-open`. Its **Displays** page adds display profiles, font DPI and screen blanking timeouts. Its **bspwm**, **Window Rules** and **Keybinds** pages write Noc-X files that your bspwmrc and sxhkd load. See [System Settings](docs/user/configuration/system-settings.mdx).

All three bundled plugins are available under **Settings → Plugins** and require Python 3.

- **Displays · XRandR** uses the xrandr command for output modes, refresh rates, positions, rotation and primary selection.
- **bspwm** uses bspc for workspaces and screen blanking. It restores saved workspace placement on plugin startup. Forget placement clears saved workspace assignments. Gaps, borders, focus settings and window rules are on the System Settings **bspwm** and **Window Rules** pages. Enable the separate [bspwm color template](docs/user/theming/app-theming.mdx#bspwm-colors) to follow the palette for borders and split previews.
- **sxhkd** edits shortcuts from **Settings → Keybinds**. It writes overrides, new shortcuts and unbinds to a Noc-X file that sxhkd loads before your sxhkdrc, and never changes your sxhkdrc. Choose **Edit**, **Override** or **Add shortcut**, then **Record keys**. Escape cancels capture. Use **Unassigned** to find actions without a binding. Save writes the file, then **Reload sxhkd** activates the changes. sxhkd must be started with the Noc-X file first; see [Keybinds](docs/user/configuration/system-settings.mdx#keybinds). Recording requires python-xlib. The application picker uses Python GObject bindings and gtk-launch.

In **bspwm → Configure**, turn on **Prevent screen blanking**. This uses `xset` to disable the X11 screensaver timeout and automatic monitor power-off (DPMS) where supported. Turning it off restores the previous settings. Noc-X idle actions remain independent. If `[idle] manage_screen_blanking` is on, changing its timeouts overrides this option, so use only one of the two.

## Roadmap

Noc-X 0.1 supports **bspwm**. We plan to add support for more **X11 window managers**. For each one, we’ll test workspace switching, window focus and actions, and how bars and docks reserve screen space. For Wayland, see [Noctalia](CREDITS.md).

## Configuration

Start with [example.toml](example.toml) or open Settings with `noc-x msg settings-open`. Under **Appearance**, choose a built-in palette, including the original **Noctalia**. To switch back to the Noc-X default from a terminal, run

```sh
noc-x msg color-scheme-set builtin "Almost NES"
```

For [GTK and Qt themes](docs/user/templates/official/gtk-qt.mdx), enable the corresponding templates under **Settings → Templates**. The [theming guide](docs/user/theming/index.mdx) covers dark and light modes, custom palettes, and wallpaper colors. See the [Noc-X user guide](docs/user/index.mdx) for configuration, shortcuts and IPC commands.

## Reporting issues

Please [report Noc-X bugs here](https://github.com/CodyWan1990/noc-x/issues/new/choose), including problems with **nx-picom** and the bundled **XRandR, bspwm, and sxhkd** plugins. Include your window manager, compositor, and steps to reproduce the problem.

**Store and third-party plugins** are maintained separately. If a problem is specific to one of them, please keep it out of the Noc-X tracker. Check the plugin’s documentation and contact its maintainer only if they support Noc-X.

**Noc-X is an independent fork.** The Noctalia team is unaffiliated with this project and does not maintain it. Please keep Noc-X reports and support questions out of Noctalia’s issue tracker and community channels. Thanks for respecting both projects’ maintainers.

## Contributing

Fixes, documentation updates, themes, and configuration examples are welcome.

See [CONTRIBUTING.md](CONTRIBUTING.md) for development notes and [ARCHITECTURE.md](ARCHITECTURE.md) for the project layout.

## License

Noc-X is distributed under the [MIT License](LICENSE). The bundled [nx-picom](subprojects/nx-picom/COPYING) retains picom’s MPL-2.0 and MIT licenses. See [CREDITS.md](CREDITS.md) for the other projects and artists behind the shell.

## Packaging

See [PACKAGING.md](PACKAGING.md) for distribution packaging notes, dependencies, and install paths.

## Thank you

To the [Noctalia team and contributors](CREDITS.md), thank you for your amazing work on Wayland and for making this fork possible. From the smallest bar widget to the theme that ties the desktop together, your work is at the heart of Noc-X.
