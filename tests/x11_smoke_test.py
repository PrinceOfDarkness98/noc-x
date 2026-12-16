"""Exercise the real shell on a disposable X display and session bus."""

import ctypes
import importlib.util
import json
import os
from pathlib import Path
import re
import select
import shutil
import signal
import struct
import subprocess as sp
import sys
import tempfile
import time


def run(*args, **kwargs):
    return sp.check_output(args, timeout=5, **kwargs)


def check_window_depth(title):
    window = int(run("xdotool", "search", "--onlyvisible", "--name", f"^{title}$").splitlines()[0])
    xlib = ctypes.CDLL("libX11.so.6")
    xlib.XOpenDisplay.restype = ctypes.c_void_p
    display = ctypes.c_void_p(xlib.XOpenDisplay(None))
    assert display
    try:
        root = ctypes.c_ulong()
        fields = [ctypes.c_int() for _ in range(6)]
        assert xlib.XGetGeometry(display, ctypes.c_ulong(window), ctypes.byref(root),
                                 *(ctypes.byref(field) for field in fields))
        depth = fields[-1].value
        if title in ("noctalia-dock", "noctalia-notification"):
            xext = ctypes.CDLL("libXext.so.6")
            bounds = [ctypes.c_int() for _ in range(10)]
            deadline = time.monotonic() + 3
            while True:
                assert xext.XShapeQueryExtents(display, ctypes.c_ulong(window), *(ctypes.byref(v) for v in bounds))
                axis = 2 if title == "noctalia-dock" else 3
                if bounds[0].value and 0 < bounds[axis + 1].value < fields[axis].value:
                    break
                assert time.monotonic() < deadline, (title, "missing content shape", [v.value for v in bounds])
                time.sleep(0.05)
        assert depth == 32, f"{title} has depth {depth}, expected 32 for transparency"
    finally:
        xlib.XCloseDisplay(display)


def wait_for(predicate, description):
    deadline = time.monotonic() + 8
    while not predicate():
        if time.monotonic() >= deadline:
            raise RuntimeError(f"Timed out waiting for {description}")
        time.sleep(0.05)


def check_nx_picom(msg):
    from Xlib import X, Xatom, display, error

    connection = display.Display()
    try:
        selection = connection.intern_atom("_NET_WM_CM_S0")
        blur = connection.intern_atom("_NX_PICOM_BLUR_S0")
        pid_atom = connection.intern_atom("_NET_WM_PID")

        def compositor_args():
            owner = connection.get_selection_owner(blur)
            if not owner or owner != connection.get_selection_owner(selection):
                return []
            try:
                pid = owner.get_full_property(pid_atom, Xatom.CARDINAL).value[0]
                return Path(f"/proc/{pid}/cmdline").read_bytes().split(b"\0")
            except (error.BadWindow, FileNotFoundError, ProcessLookupError):
                return []

        wait_for(compositor_args, "bundled compositor at startup")
        profile = Path.home() / ".config/nx-picom/nx-picom.conf"
        original = profile.read_bytes()

        def effects_applied(speed, duration):
            args = compositor_args()
            options = dict(zip(args, args[1:]))
            return (options.get(b"--animation-speed") == speed and options.get(b"--blur-strength") == b"7"
                    and (b"--fading" in args) == (duration is not None)
                    and options.get(b"--fade-delta") == duration)

        msg("config-set", "shell.nx_picom.fade_duration_ms", "160")
        msg("config-set", "shell.nx_picom.blur_strength", "7")
        wait_for(lambda: effects_applied(b"1", b"160"), "window effects applied")
        msg("config-set", "shell.animation.speed", "2.0")
        wait_for(lambda: effects_applied(b"2", b"160"), "faster window fades")
        msg("config-set", "shell.animation.enabled", "false")
        wait_for(lambda: effects_applied(b"0", None), "fades disabled without changing blur")
        msg("config-set", "shell.animation.speed", "0.5")
        msg("config-set", "shell.animation.enabled", "true")
        wait_for(lambda: effects_applied(b"0.5", b"160"), "slower fades with original base duration")
        msg("config-set", "shell.nx_picom.fade_duration_ms", "0")
        msg("config-set", "shell.animation.speed", "1.0")
        wait_for(lambda: effects_applied(b"1", None), "profile fade settings restored")
        preset_flags = (b"--open-close-animation", b"--animation-direction", b"--animation-duration",
                        b"--move-resize-duration")

        def presets_applied(expected):
            args = compositor_args()
            options = dict(zip(args, args[1:]))
            return bool(args) and {flag: options[flag] for flag in preset_flags if flag in args} == expected

        assert presets_applied({}), compositor_args()
        msg("config-set", "shell.nx_picom.open_close_animation", '"slide"')
        msg("config-set", "shell.nx_picom.animation_direction", '"left"')
        msg("config-set", "shell.nx_picom.animation_duration_ms", "200")
        msg("config-set", "shell.nx_picom.move_resize_duration_ms", "300")
        wait_for(lambda: presets_applied({b"--open-close-animation": b"slide", b"--animation-direction": b"left",
                                          b"--animation-duration": b"200", b"--move-resize-duration": b"300"}),
                 "window presets applied")
        msg("config-set", "shell.nx_picom.open_close_animation", '"scale"')
        wait_for(lambda: presets_applied({b"--open-close-animation": b"scale", b"--animation-duration": b"200",
                                          b"--move-resize-duration": b"300"}), "scale preset without direction")
        msg("config-set", "shell.animation.enabled", "false")
        wait_for(lambda: presets_applied({}) and effects_applied(b"0", None), "presets off with shell animations")
        msg("config-set", "shell.animation.enabled", "true")
        msg("config-set", "shell.nx_picom.open_close_animation", '"profile"')
        msg("config-set", "shell.nx_picom.animation_direction", '"up"')
        msg("config-set", "shell.nx_picom.animation_duration_ms", "160")
        msg("config-set", "shell.nx_picom.move_resize_duration_ms", "0")
        wait_for(lambda: presets_applied({}) and effects_applied(b"1", None), "profile animations restored")
        assert profile.read_bytes() == original
        shadow = connection.intern_atom("_NX_PICOM_SHADOW_REGION")

        def bar_shadow():
            try:
                for w in connection.screen().root.query_tree().children:
                    if w.get_wm_name() == "noctalia-bar-default":
                        region = w.get_full_property(shadow, Xatom.CARDINAL)
                        return region.value if region else []
            except error.BadWindow:
                pass
            return []

        def shadow_applied(x, y):
            args = compositor_args()
            options = dict(zip(args, args[1:]))
            return (b"--shadow" in args and b"--shell-shadows" in args
                    and options.get(b"--shadow-opacity") == b"0.4"
                    and options.get(b"--shadow-offset-x") == str(x - 12).encode()
                    and options.get(b"--shadow-offset-y") == str(y - 12).encode())

        msg("config-set", "shell.shadow.direction", '"up_right"')
        msg("config-set", "shell.shadow.alpha", "0.4")
        wait_for(lambda: shadow_applied(2, -2), "Effects shadow direction and opacity")
        wait_for(lambda: len(bar_shadow()) >= 5, "bar shadow delegated to nx-picom")
        assert 0 < bar_shadow()[0] <= 26214
        msg("config-set", "shell.shadow.offset_x", "-9")
        wait_for(lambda: shadow_applied(-9, -2), "horizontal offset with inherited vertical direction")
        msg("config-set", "shell.shadow.offset_y", "15")
        wait_for(lambda: shadow_applied(-9, 15), "independent vertical offset")
        msg("config-set", "shell.shadow.offset_x", "0")
        msg("config-set", "shell.shadow.offset_y", "0")
        wait_for(lambda: shadow_applied(0, 0), "explicit zero offsets center the shadow")
        msg("config-set", "shell.shadow.alpha", "0.0")
        wait_for(lambda: not bar_shadow(), "bar shadow disabled")
        msg("config-set", "shell.shadow.alpha", "0.55")
        msg("config-set", "shell.shadow.direction", '"down"')
        msg("config-set", "shell.shadow.offset_y", "2")
        wait_for(lambda: len(bar_shadow()) >= 5, "bar shadow restored")
        assert profile.read_bytes() == original
        msg("config-set", "shell.nx_picom.enabled", "false")
        wait_for(lambda: not connection.get_selection_owner(selection), "managed compositor stopped")
        wait_for(lambda: not bar_shadow(), "shell resumed local shadows")
        root = connection.screen().root
        root.set_selection_owner(selection, X.CurrentTime)
        connection.sync()
        msg("config-set", "shell.nx_picom.enabled", "true")
        time.sleep(0.5)
        assert connection.get_selection_owner(selection) == root
        assert not connection.get_selection_owner(blur)
    finally:
        connection.close()


def check_shell(binary):
    def msg(*args):
        return run(binary, "--x11", "msg", *args)

    def window(title, visible=True):
        # search reads legacy WM_NAME, while getwindowname reads the UTF-8 title.
        pattern = re.sub(r"[^\x00-\x7f]+", ".*", title)
        ids = []

        def matches():
            result = sp.run(["xdotool", "search", "--onlyvisible", "--name", f"^{pattern}$"],
                            stdout=sp.PIPE, timeout=3)
            ids[:] = [int(wid) for wid in result.stdout.split() if title.isascii() or
                      run("xdotool", "getwindowname", wid).decode().strip() == title]
            return result.returncode in (0, 1) and bool(ids) == visible
        wait_for(matches, f"{title} visible={visible}")
        return ids

    def image_size():
        data = run("xclip", "-selection", "clipboard", "-target", "image/png", "-o", stderr=sp.DEVNULL)
        if not data.startswith(b"\x89PNG\r\n\x1a\n"):
            raise RuntimeError("Invalid PNG signature")
        return struct.unpack_from(">II", data, 16)

    def png_available():
        targets = sp.run(["xclip", "-selection", "clipboard", "-target", "TARGETS", "-o"],
                         stdout=sp.PIPE, stderr=sp.DEVNULL, timeout=5)
        return b"image/png" in targets.stdout

    options = ["--no-save-to-file", "--copy-to-clipboard", "--no-annotate"]
    window("noctalia-bar-default")
    check_window_depth("noctalia-bar-default")
    window("noctalia-wallpaper")
    wait_for(lambda: any(Path(os.environ["XDG_RUNTIME_DIR"]).glob("noctalia.x11-*.sock")), "IPC socket")
    if "--nx-picom" in sys.argv and importlib.util.find_spec("Xlib"):
        check_nx_picom(msg)
    assert msg("color-scheme-get").strip() == b"builtin Almost NES"
    msg("color-scheme-set", "builtin", "Noctalia")
    assert msg("color-scheme-get").strip() == b"builtin Noctalia"
    msg("color-scheme-set", "builtin", "Almost NES")
    assert msg("color-scheme-get").strip() == b"builtin Almost NES"
    colors = Path.home() / ".config/noc-x/bspwm/colors.conf"
    assert not colors.exists()
    run("bspc", "config", "focused_border_color", "#123456")
    msg("config-set", "theme.templates.builtin_ids", '["bspwm"]')
    wait_for(colors.exists, "bspwm palette")
    palette = dict(line.split() for line in colors.read_text().splitlines())
    assert len(palette) == 4 and palette["focused_border_color"] == palette["presel_feedback_color"]

    def themed():
        return all(run("bspc", "config", key).decode().strip().lower() == value.lower()
                   for key, value in palette.items())

    wait_for(themed, "bspwm theme applied")
    run("bspc", "config", "focused_border_color", "#223344")
    run("bspc", "wm", "-r")
    wait_for(themed, "bspwm theme after restart")
    msg("config-set", "theme.templates.builtin_ids", "[]")
    wait_for(lambda: run("bspc", "config", "focused_border_color").strip() == b"#123456", "bspwm undo")

    def bottom_padding():
        return int(run("bspc", "config", "-m", "focused", "bottom_padding"))

    run("bspc", "config", "-m", "focused", "bottom_padding", "13")
    msg("config-set", "dock.pinned", '["noctalia-test"]')
    msg("config-set", "dock.enabled", "true")
    window("noctalia-dock")
    wait_for(lambda: bottom_padding() > 13, "dock reservation")
    msg("config-set", "dock.reserve_space", "false")
    wait_for(lambda: bottom_padding() == 13, "original monitor padding")
    msg("config-set", "dock.reserve_space", "true")
    wait_for(lambda: bottom_padding() > 13, "restored dock reservation")
    msg("config-set", "shell.shadow.alpha", "0.25")
    window("noctalia-dock")
    check_window_depth("noctalia-dock")
    run("xdotool", "mousemove", "640", "755", "sleep", "0.3", "click", "3")
    window("noctalia-popup")
    run("xdotool", "key", "Escape")
    window("noctalia-popup", False)
    run("bspc", "config", "-m", "focused", "bottom_padding", "17")
    msg("config-set", "dock.enabled", "false")
    window("noctalia-dock", False)
    assert bottom_padding() == 17
    run("bspc", "config", "-m", "focused", "bottom_padding", "0")
    if shutil.which("notify-send"):
        msg("notification-dnd-set", "off")
        run("notify-send", "-t", "1200", "X11 toast", "Check the notification bounds")
        window("noctalia-notification")
        check_window_depth("noctalia-notification")
    msg("caffeine-enable")
    msg("caffeine-disable")
    msg("settings-open")
    window("Noctalia Settings")
    check_window_depth("Noctalia Settings")
    wait_for(lambda: run("xdotool", "getactivewindow", "getwindowname").strip() == b"Noctalia Settings",
             "focused settings window")
    if importlib.util.find_spec("Xlib"):
        from Xlib import Xatom, display
        connection = display.Display()
        try:
            settings = connection.create_resource_object("window", int(run("xdotool", "getactivewindow")))
            icon = settings.get_full_property(connection.intern_atom("_NET_WM_ICON"), Xatom.CARDINAL)
            assert icon and list(icon.value[:2]) == [128, 128] and len(icon.value) == 2 + 128 * 128
        finally:
            connection.close()
    geometry = run("xdotool", "getactivewindow", "getwindowgeometry", "--shell")
    size = dict(line.split(b"=", 1) for line in geometry.splitlines())
    msg("screenshot-window", *options)
    wait_for(png_available, "window screenshot")
    assert image_size() == (int(size[b"WIDTH"]), int(size[b"HEIGHT"]))
    msg("window-switcher")
    window("noctalia-window-switcher")
    run("xdotool", "key", "Escape")
    window("noctalia-window-switcher", False)
    msg("settings-close")
    window("Noctalia Settings", False)
    if importlib.util.find_spec("Xlib"):
        from Xlib import X, display
        connection = display.Display()
        try:
            root = connection.screen().root

            def grab_keyboard():
                return root.grab_keyboard(False, X.GrabModeAsync, X.GrabModeAsync, X.CurrentTime)

            # A shortcut daemon holds the keyboard until the triggering key is released.
            assert grab_keyboard() == X.GrabSuccess
            msg("panel-open", "launcher")
            window("noctalia-panel")
            connection.ungrab_keyboard(X.CurrentTime)
            connection.sync()

            def launcher_has_keyboard():
                if grab_keyboard() == X.AlreadyGrabbed:
                    return True
                connection.ungrab_keyboard(X.CurrentTime)
                connection.sync()
                return False

            wait_for(launcher_has_keyboard, "launcher keyboard grab after shortcut release")
            run("xdotool", "type", "noctalia test")
            run("xdotool", "key", "ctrl+a", "ctrl+c")
            wait_for(lambda: msg("clipboard-text") == b"noctalia test", "launcher search text")
            run("xdotool", "key", "Escape")
            window("noctalia-panel", False)
        finally:
            connection.close()

    msg("panel-open", "launcher")
    window("noctalia-panel")
    check_window_depth("noctalia-panel")
    run("xdotool", "key", "Escape")
    window("noctalia-panel", False)

    msg("panel-open", "launcher")
    window("noctalia-panel")
    run("xdotool", "mousemove", "2", "400", "click", "1")
    window("noctalia-panel", False)

    msg("workspace-switch", "next")
    wait_for(lambda: run("bspc", "query", "-D", "-d", "focused", "--names").strip() == b"two", "desktop two")
    msg("workspace-switch", "prev")
    wait_for(lambda: run("bspc", "query", "-D", "-d", "focused", "--names").strip() == b"one", "desktop one")

    msg("desktop-widgets-edit")
    window("noctalia-desktop-widgets-editor")
    run("xdotool", "key", "Escape")
    window("noctalia-desktop-widgets-editor", False)
    msg("lockscreen-widgets-edit")
    window("noctalia-lockscreen-widgets-editor")
    msg("lockscreen-widgets-exit")
    window("noctalia-lockscreen-widgets-editor", False)

    msg("clipboard-copy", "héllo")
    assert run("xclip", "-selection", "clipboard", "-o") == "héllo".encode()
    large = b"x" * 600000
    with sp.Popen(["xclip", "-selection", "clipboard", "-i", "-quiet"], stdin=sp.PIPE, stderr=sp.DEVNULL) as owner:
        try:
            owner.stdin.write(large)
            owner.stdin.close()
            wait_for(lambda: msg("clipboard-text") == large, "incremental clipboard read")
            assert owner.poll() is None
        finally:
            owner.terminate()
    wait_for(lambda: sp.run(["xclip", "-selection", "clipboard", "-o"], capture_output=True, timeout=5).stdout == large,
             "incremental clipboard paste after owner exit")

    msg("screenshot-fullscreen", *options)
    wait_for(png_available, "full screenshot")
    assert image_size() == (1280, 800)
    msg("screenshot-region", "--freeze-screen", "--no-confirm-region", *options)
    window("noctalia-screenshot-region")
    run("xdotool", "mousemove", "120", "200", "mousedown", "1", "mousemove", "--sync", "450", "380", "mouseup", "1")
    window("noctalia-screenshot-region", False)
    wait_for(lambda: image_size() == (330, 180), "region capture")
    msg("annotate")
    window("noctalia-annotate")
    run("xdotool", "key", "Escape")
    window("noctalia-annotate", False)

    if shutil.which("xrandr"):
        def calibration():
            return [line for line in run("xrandr", "--verbose").splitlines()
                    if b"Gamma:" in line or b"Brightness:" in line]

        run("xrandr", "--output", "screen", "--gamma", "1.2:1.1:1.0")
        before = calibration()
        msg("nightlight-enable")
        msg("nightlight-temperature-set", "2500")
        wait_for(lambda: calibration() != before, "Night Light gamma")
        msg("nightlight-disable")
        wait_for(lambda: calibration() == before, "original calibration")
    if shutil.which("setxkbmap"):
        run("setxkbmap", "-layout", "us,fr")
        wait_for(lambda: sp.run([binary, "--x11", "msg", "keyboard-layout-cycle"],
                                stdout=sp.DEVNULL, stderr=sp.DEVNULL, timeout=5).returncode == 0,
                 "XKB layout cycle")
    check_plugins(msg, window, wait_for)
    if shutil.which("i3lock"):
        msg("panel-open", "launcher")
        window("noctalia-panel")
        msg("session", "lock")
        window("i3lock")
        assert json.loads(msg("status"))["locked"]
        msg("session", "lock")
        assert json.loads(msg("status"))["locked"]


def check_plugins(msg, window, wait_for):
    plugins = Path(os.environ["NOCTALIA_APP_ASSETS_DIR"]) / "plugins"
    bspwm_data = Path.home() / ".local/state/noc-x/plugins/data/x11/bspwm"
    sxhkd = Path.home() / ".config/sxhkd/sxhkdrc"
    sxhkd.parent.mkdir(parents=True, exist_ok=True)
    sxhkd.write_text("super + Return\n    kitty\n")

    def plugin_status(plugin):
        rows = [row.split() for row in msg("plugins", "list").decode().splitlines()]
        return next((row[3] for row in rows if row[:2] == [plugin, "[bundled]"]), None)

    windows = {}
    for name, title in (("bspwm", "bspwm"), ("sxhkd", "sxhkd"), ("displays", "Displays · XRandR")):
        plugin = "x11/" + name
        assert plugin_status(plugin) == "disabled"
        msg("plugins", "enable", plugin)
        wait_for(lambda: plugin_status(plugin) == "enabled", plugin)
        title = "Noc-X - " + title
        msg("settings-open-plugin", plugin)
        window("Noctalia Settings")
        if name == "bspwm":
            wait_for((bspwm_data / "settings.lock").exists, "embedded bspwm settings loaded")
        window(title, False)
        msg("panel-open", plugin + ":settings")
        wid, = window(title)
        msg("settings-close")
        window("Noctalia Settings", False)
        assert window(title) == [wid]
        wait_for(lambda: wid in [int(node, 16) for node in run("bspc", "query", "-N", "-n", ".window").split()],
                 f"{title} managed by bspwm")
        windows[name] = (title, wid)
    window("noctalia-panel", False)
    title, wid = windows["bspwm"]
    msg("panel-open", "x11/bspwm:settings")
    wait_for(lambda: int(run("xdotool", "getactivewindow")) == wid, "refocus original bspwm window")
    run("bspc", "node", hex(wid), "-t", "floating")
    run("xdotool", "windowsize", "--sync", str(wid), "520", "480")
    assert b"WIDTH=520" in run("xdotool", "getwindowgeometry", "--shell", str(wid))
    run("xdotool", "key", "Escape")
    window(title, False)
    window(windows["sxhkd"][0])
    window(windows["displays"][0])
    run("bspc", "node", hex(windows["sxhkd"][1]), "-c")
    window(windows["sxhkd"][0], False)
    msg("panel-close", "x11/displays:settings")
    window(windows["displays"][0], False)
    for name in ("sxhkd", "displays"):
        msg("panel-open", f"x11/{name}:settings")
        window(windows[name][0])
        wait_for(lambda: run("xdotool", "getactivewindow", "getwindowname").decode().strip() == windows[name][0],
                 f"focused {name} window")
        run("xdotool", "key", "Escape")
        window(windows[name][0], False)

    if importlib.util.find_spec("Xlib"):
        for key, expected in (("Escape", {"cancelled": True}), ("super+shift+t", {"chord": "shift + super + t"})):
            with sp.Popen([sys.executable, plugins / "sxhkd/key_editor.py", "capture", "Test shortcut"],
                          stdout=sp.PIPE) as recorder:
                try:
                    window("Test shortcut")
                    run("xdotool", "key", key)
                    assert json.loads(recorder.communicate(timeout=3)[0]) == expected
                finally:
                    if recorder.poll() is None:
                        recorder.terminate()

    def bspwm(action, payload):
        result = json.loads(run(sys.executable, plugins / "bspwm/bspwm_config.py", action,
                                bspwm_data, json.dumps(payload)))
        assert "error" not in result and not result.get("warning"), result
        return result

    assert bspwm("apply", {"window_gap": 12})["values"]["window_gap"] == 12
    run("bspc", "config", "window_gap", "4")
    bspwm("restore", {})
    assert run("bspc", "config", "window_gap").strip() == b"12"
    values = bspwm("apply", {"pointer_action2": "focus", "left_monocle_padding": 8})["values"]
    assert values["pointer_action2"] == "focus" and values["left_monocle_padding"] == 8
    run("bspc", "rule", "-a", "NocTest", "border=off")
    external = run("bspc", "rule", "-l")
    rule = {"class": "NocTest", "desktop": "two", "state": "floating"}
    assert bspwm("rule", {"new": rule})["rules"] == [rule]
    saved = run("bspc", "rule", "-l")
    assert saved.startswith(external) and b"desktop=two state=floating" in saved
    bspwm("restore", {})
    assert run("bspc", "rule", "-l") == saved
    msg("settings-open-plugin", "x11/bspwm")
    settings_id, = window("Noctalia Settings")
    msg("plugins", "disable", "x11/bspwm")
    wait_for(lambda: plugin_status("x11/bspwm") == "disabled", "disabled bspwm plugin")
    try:
        msg("settings-open-plugin", "x11/bspwm")
    except sp.CalledProcessError as error:
        assert b"not enabled or has no settings" in error.output
    else:
        raise AssertionError("disabled bspwm settings page is still available")
    assert window("Noctalia Settings") == [settings_id]
    msg("settings-close")
    window("Noctalia Settings", False)
    run("bspc", "rule", "-r", "tail")
    msg("plugins", "enable", "x11/bspwm")
    wait_for(lambda: run("bspc", "rule", "-l") == saved, "bspwm service restoring rules")
    changed = dict(rule, state="tiled")
    assert bspwm("rule", {"old": rule, "new": changed})["rules"] == [changed]
    assert b"desktop=two state=tiled" in run("bspc", "rule", "-l")
    assert bspwm("rule", {"old": changed})["rules"] == []
    assert run("bspc", "rule", "-l") == external
    run("bspc", "rule", "-r", "tail")
    if shutil.which("xset"):
        run("xset", "s", "123", "42")
        assert bspwm("apply", {"prevent_blanking": True})["values"]["prevent_blanking"]
        assert re.search(rb"timeout:\s+0\s+cycle:\s+42", run("xset", "q"))
        run("xset", "s", "90")
        bspwm("restore", {})
        assert re.search(rb"timeout:\s+0\s+cycle:\s+42", run("xset", "q"))
        assert not bspwm("apply", {"prevent_blanking": False})["values"]["prevent_blanking"]
        assert re.search(rb"timeout:\s+123\s+cycle:\s+42", run("xset", "q"))
    monitor = run("bspc", "query", "-M", "--names").decode().strip()
    desks = bspwm("add", {"workspace": "test", "output": monitor})["desktops"]
    added = next(d for d in desks if d["workspace"] == "test")
    bspwm("edit", {"workspace": "test", "id": added["id"], "name": "renamed"})
    bspwm("edit", {"workspace": "renamed", "id": added["id"]})
    assert run("bspc", "query", "-D", "--names").splitlines() == [b"one", b"two"]

    if shutil.which("xrandr"):
        data = Path.home() / ".local/state/noc-x/plugins/data/x11/displays"
        saved = data / "layout.json"

        def display(action, value=""):
            result = json.loads(run(sys.executable, plugins / "displays/display.py", action, data, value))
            assert "error" not in result, result
            return result

        original = display("list")["outputs"]
        changed = [dict(original[0], primary=not original[0]["primary"])]
        token = display("preview", json.dumps(changed))["token"]
        assert display("revert", token)["outputs"] == original
        assert not saved.exists()
        token = display("preview", json.dumps(changed))["token"]
        assert display("keep", token)["outputs"] == changed
        assert json.loads(saved.read_text())[0]["primary"] == changed[0]["primary"]
        msg("plugins", "disable", "x11/displays")
        wait_for(lambda: plugin_status("x11/displays") == "disabled", "disabled display plugin")
        run("xrandr", *(["--noprimary"] if changed[0]["primary"] else ["--output", "screen", "--primary"]))
        assert display("list")["outputs"] == original
        msg("plugins", "enable", "x11/displays")
        wait_for(lambda: (b"screen connected primary" in run("xrandr", "--query")) == changed[0]["primary"],
                 "saved XRandR layout at plugin startup")
        token = display("preview", json.dumps(original))["token"]
        assert display("keep", token)["outputs"] == original


def check_smart_docks(binary):
    from Xlib import X, display
    from Xlib.ext import shape

    connection = display.Display()
    root = connection.screen().root
    run("xrandr", "--setmonitor", "Left", "640/160x800/200+0+0", "screen")
    run("xrandr", "--setmonitor", "Right", "640/160x800/200+640+0", "none")
    run("bspc", "monitor", "screen", "-g", "640x800+0+0")
    run("bspc", "monitor", "screen", "-n", "Left")
    run("bspc", "wm", "-a", "Right", "640x800+640+0")
    run("bspc", "monitor", "-f", "Right")
    run("bspc", "config", "window_gap", "0")
    run("bspc", "config", "border_width", "0")
    run("xdotool", "mousemove", "960", "300")
    config = Path.home() / "dock-test/noc-x"
    config.mkdir(parents=True)
    (config / "config.toml").write_text(
        '[shell]\nsetup_wizard_enabled=false\n[dock]\nenabled=true\nsmart_auto_hide=true\n'
        'active_monitor_only=true\nreserve_space=false\nmargin_edge=10\npinned=["noctalia-test"]\n'
    )
    (Path.home() / ".local/share/applications/dock-test.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Dock Test\nExec=/bin/true\n"
        "Icon=utilities-terminal\nStartupWMClass=DockTest\n"
    )
    env = dict(os.environ, XDG_CONFIG_HOME=str(config.parent), XDG_STATE_HOME=str(config.parent / "state"))
    with sp.Popen([binary], env=env) as shell:
        try:
            def docks():
                return [w for w in root.query_tree().children if w.get_wm_name() == "noctalia-dock"]

            wait_for(lambda: len(docks()) == 2, "two monitor docks")
            left, right = sorted(docks(), key=lambda w: w.get_geometry().x)

            def height(w):
                return w.shape_query_extents().bounding_shape_extents_height

            def width(w):
                return w.shape_query_extents().bounding_shape_extents_width

            def is_above(window, sibling):
                children = root.query_tree().children
                return sibling in children and window in children and children.index(window) > children.index(sibling)

            wait_for(lambda: height(left) > 2 and height(right) > 2, "visible docks on empty workspaces")
            left_pins, right_pins = width(left), width(right)
            client = root.create_window(800, 120, 200, 200, 0, X.CopyFromParent)
            client.set_wm_class("dock-test", "DockTest")
            client.map()
            connection.sync()
            wait_for(lambda: height(left) > 2 and height(right) == 2, "hidden right dock")
            wait_for(lambda: is_above(right, client), "hidden right dock above the newly mapped window")
            run("xdotool", "mousemove", "960", "799")
            wait_for(lambda: height(right) > 2 and width(right) > right_pins, "right dock reveals its local running app")
            assert width(left) == left_pins, "left dock shows an app running on the right monitor"
            run("xdotool", "mousemove", "960", "300")
            wait_for(lambda: height(right) == 2, "dock hiding after pointer leave")
            run("bspc", "node", hex(client.id), "-t", "fullscreen")
            wait_for(lambda: is_above(client, right), "fullscreen window above the top-layer dock")
            run("bspc", "node", hex(client.id), "-t", "tiled")
            wait_for(lambda: is_above(right, client), "top-layer dock above the restored tiled window")
            run("bspc", "node", hex(client.id), "-m", "Left")
            wait_for(lambda: height(left) == 2 and height(right) > 2, "moved window on left monitor")
            run("xdotool", "mousemove", "320", "799")
            wait_for(lambda: height(left) > 2 and width(left) > left_pins, "left dock reveals the moved app")
            assert width(right) == right_pins, "right dock shows an app moved to the left monitor"
            run("xdotool", "mousemove", "320", "300")
            wait_for(lambda: height(left) == 2, "left dock hiding after pointer leave")
            run("bspc", "node", hex(client.id), "-g", "hidden=on")
            wait_for(lambda: height(left) > 2, "hidden client on left monitor")
        finally:
            shell.terminate()
            connection.close()
        assert shell.wait(timeout=5) == 0


def run_session(binary, smart_docks=False):
    with sp.Popen(["bspwm", "-c", "/bin/true"]) as wm:
        try:
            for _ in range(80):
                if sp.run(["bspc", "query", "-M"], stdout=sp.DEVNULL, stderr=sp.DEVNULL).returncode == 0:
                    break
                time.sleep(0.05)
            else:
                raise RuntimeError("bspwm failed to start")
            run("bspc", "monitor", "-d", "one", "two")
            if smart_docks:
                check_smart_docks(binary)
                return
            if hasattr(os, "pidfd_open"):
                started = sp.check_output([os.path.relpath(binary), "--daemon"], timeout=15, text=True)
                pid = int(re.search(r"noc-x started \[pid: (\d+)\]", started).group(1))
                fd = os.pidfd_open(pid)
                try:
                    assert os.path.samefile(f"/proc/{pid}/exe", binary)
                    try:
                        assert json.loads(run(binary, "msg", "status"))["barVisible"]
                    finally:
                        signal.pidfd_send_signal(fd, signal.SIGTERM)
                        assert select.select([fd], [], [], 5)[0], "Daemon did not stop"
                finally:
                    os.close(fd)
            with sp.Popen([binary]) as shell:
                try:
                    check_shell(binary)
                finally:
                    shell.terminate()
                assert shell.wait(timeout=5) == 0
        finally:
            wm.terminate()


def main(binary):
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as home:
        apps = Path(home) / ".local/share/applications"
        apps.mkdir(parents=True)
        (apps / "noctalia-test.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Noctalia Test\nExec=/bin/true\nIcon=utilities-terminal\n"
        )
        env = dict(PATH=os.environ["PATH"], HOME=home, XDG_RUNTIME_DIR=home, XDG_SESSION_TYPE="x11",
                   DBUS_SYSTEM_BUS_ADDRESS=f"unix:path={home}/no-system-bus", LANG="C.UTF-8",
                   LIBGL_ALWAYS_SOFTWARE="1", GIT_ALLOW_PROTOCOL="file",
                   NOCTALIA_APP_ASSETS_DIR=root / "assets", NOCTALIA_LIBRARY_ASSETS_DIR=root / "lib/assets")
        session = ["dbus-run-session", "--", "xvfb-run", "-a", "-s", "-screen 0 1280x800x24 -nolisten tcp",
                   sys.executable, "-B", "-c",
                   "import sys, x11_smoke_test as test; test.run_session(sys.argv[1], 'smart-docks' in sys.argv)",
                   str(Path(binary).resolve()), *sys.argv[2:]]
        if shutil.which("xrandr") and importlib.util.find_spec("Xlib"):
            sp.run([*session, "smart-docks"], cwd=root / "tests", env=env, check=True)
        sp.run(session, cwd=root / "tests", env=env, check=True)


if __name__ == "__main__":
    main(sys.argv[1])
