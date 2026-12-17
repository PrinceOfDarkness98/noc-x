"""Preview, confirm and restore XRandR layouts with an independent rollback deadline."""
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import tempfile
import time

ROTATIONS = ('normal', 'left', 'inverted', 'right')
TIMEOUT = 15
SCALE_RANGE = (0.25, 4.0)
DPI_RANGE = (48, 480)
# A hotplug apply fires another output change; the same profile is not re-applied inside this window.
HOTPLUG_GUARD_SECONDS = 10


def xrandr(*args):
    result = subprocess.run(['xrandr', *args], env=dict(os.environ, LC_ALL='C'),
                            capture_output=True, text=True, timeout=6)
    if result.returncode:
        raise ValueError(result.stderr.strip() or 'XRandR rejected this layout.')
    return result.stdout


def mode_size(mode):
    match = re.match(r'(\d+)x(\d+)', mode or '')
    return (int(match[1]), int(match[2])) if match else None


def parse(query):
    outputs = []
    current = None
    geometry = {}
    for line in query.splitlines():
        if not line.startswith((' ', '\t')):
            current = None
            match = re.match(r'(\S+) connected\b(.*)', line)
            if not match:
                continue
            name, details = match.groups()
            active = re.search(r'\b(\d+)x(\d+)([+-]\d+)([+-]\d+)(?:\s+(left|inverted|right|normal)\b)?', details)
            rotation = (active[5] if active else None) or 'normal'
            current = dict(name=name, primary=' primary ' in details, enabled=bool(active),
                           x=int(active[3]) if active else 0, y=int(active[4]) if active else 0,
                           rotation=rotation, modes={}, mode='', rate='', scale=1.0)
            if active:
                geometry[name] = (int(active[1]), int(active[2]))
            outputs.append(current)
        elif current:
            fields = line.split()
            if len(fields) < 2:
                continue
            for rate in fields[1:]:
                if not re.fullmatch(r'\d+(?:\.\d+)?[*+]*', rate):
                    continue
                value = rate.rstrip('*+')
                current['modes'].setdefault(fields[0], []).append(value)
                if '*' in rate or (not current['enabled'] and ('+' in rate or not current['mode'])):
                    current.update(mode=fields[0], rate=value)
    if not outputs:
        raise ValueError('No connected outputs found.')
    for output in outputs:
        size = mode_size(output['mode'])
        if output['name'] in geometry and size:
            width, height = size
            if output['rotation'] in ('left', 'right'):
                width, height = height, width
            output['scale'] = round(geometry[output['name']][0] / width, 3) if width else 1.0
    return outputs


def scale_arg(scale):
    return f'{scale:g}x{scale:g}'


def valid_scale(value):
    return type(value) in (int, float) and SCALE_RANGE[0] <= value <= SCALE_RANGE[1]


def layout_args(outputs, layout):
    if not isinstance(layout, list) or len(outputs) != len(layout):
        raise ValueError('Displays changed. Refresh and try again.')
    by_name = {row['name']: row for row in layout if isinstance(row, dict) and isinstance(row.get('name'), str)}
    args = []
    active = primary = 0
    for output in outputs:
        row = by_name.get(output['name'])
        if not row:
            raise ValueError('Displays changed. Refresh and try again.')
        args += ['--output', output['name']]
        if row.get('enabled') is False:
            args += ['--off']
            continue
        mode, rate = row.get('mode'), row.get('rate')
        x, y = row.get('x'), row.get('y')
        if (row.get('enabled') is not True or type(row.get('primary')) is not bool
                or not isinstance(mode, str) or rate not in output['modes'].get(mode, [])
                or row.get('rotation') not in ROTATIONS or not valid_scale(row.get('scale'))
                or not all(type(n) is int and 0 <= n <= 32767 for n in (x, y))):
            raise ValueError('Check the mode, rotation, scale and nonnegative position for ' + output['name'])
        active += 1
        args += ['--mode', mode, '--rate', rate, '--pos', f'{x}x{y}', '--rotate', row['rotation']]
        # Only touch the transform when needed: some servers (Xvfb) reject any RRSetCrtcTransform.
        # An already-scaled output still gets --scale 1x1 so returning to 1.0 resets it.
        if row['scale'] != 1.0 or output.get('scale', 1.0) != 1.0:
            args += ['--scale', scale_arg(row['scale'])]
        if row['primary']:
            args += ['--primary']
            primary += 1
    if not active or primary > 1:
        raise ValueError('Enable at least one display and choose at most one primary.')
    if not primary:
        args += ['--noprimary']
    return args


def profile_key(outputs):
    """Profiles are keyed by the sorted connector names of the connected outputs."""
    return ','.join(sorted(output['name'] for output in outputs))


def empty_state():
    return {'dpi': None, 'profiles': {}}


def validate_state(state):
    if not isinstance(state, dict) or set(state) != {'dpi', 'profiles'}:
        raise ValueError('Invalid saved display profiles.')
    dpi = state['dpi']
    if dpi is not None and (type(dpi) is not int or not DPI_RANGE[0] <= dpi <= DPI_RANGE[1]):
        raise ValueError('Invalid saved DPI.')
    profiles = state['profiles']
    if not isinstance(profiles, dict):
        raise ValueError('Invalid saved display profiles.')
    for key, profile in profiles.items():
        if (not isinstance(profile, dict) or set(profile) != {'name', 'outputs'}
                or not isinstance(profile['name'], str) or not profile['name'].strip()
                or not isinstance(profile['outputs'], list)
                or not all(isinstance(row, dict) and isinstance(row.get('name'), str) for row in profile['outputs'])
                or profile_key(profile['outputs']) != key):
            raise ValueError('Invalid saved display profile ' + key)
    return state


def read_state(path):
    if not path.exists():
        return empty_state()
    return validate_state(json.loads(path.read_text()))


def write_state(path, state):
    validate_state(state)
    with tempfile.TemporaryDirectory(dir=path.parent) as staging:
        staged = Path(staging) / path.name
        staged.write_text(json.dumps(state))
        staged.replace(path)


def stored_rows(outputs):
    return [{k: v for k, v in output.items() if k != 'modes'} for output in outputs]


def store_profile(state, outputs, name=None):
    key = profile_key(outputs)
    previous = state['profiles'].get(key)
    label = (name or '').strip() or (previous['name'] if previous else key)
    state['profiles'][key] = {'name': label, 'outputs': stored_rows(outputs)}
    return key


def profile_summary(state, outputs):
    current = profile_key(outputs)
    return [{'key': key, 'name': profile['name'], 'current': key == current}
            for key, profile in sorted(state['profiles'].items(), key=lambda item: item[1]['name'].lower())]


def should_apply_hotplug(last, key, args, now):
    """Loop guard: skip a profile apply that matches the previous one inside the guard window."""
    if not isinstance(last, dict):
        return True
    return not (last.get('key') == key and last.get('args') == args
                and 0 <= now - last.get('time', -HOTPLUG_GUARD_SECONDS - 1) < HOTPLUG_GUARD_SECONDS)


def dpi_resource(dpi):
    if type(dpi) is not int or not DPI_RANGE[0] <= dpi <= DPI_RANGE[1]:
        raise ValueError(f'DPI must be a whole number from {DPI_RANGE[0]} to {DPI_RANGE[1]}.')
    return f'Xft.dpi: {dpi}\n'


def merge_dpi(dpi):
    result = subprocess.run(['xrdb', '-merge'], input=dpi_resource(dpi), env=dict(os.environ, LC_ALL='C'),
                            capture_output=True, text=True, timeout=6)
    if result.returncode:
        raise ValueError(result.stderr.strip() or 'xrdb rejected the DPI setting.')


def without_unit_scale(args):
    """Drop '--scale 1x1': a reset emitted before apply is absent once the output is unscaled."""
    result = []
    for arg in args:
        if arg == '1x1' and result and result[-1] == '--scale':
            result.pop()
        else:
            result.append(arg)
    return result


def save_layout(path, expected, name=None):
    outputs = parse(xrandr('--query'))
    if expected is not None and without_unit_scale(layout_args(outputs, outputs)) != without_unit_scale(expected):
        raise ValueError('The display layout changed during preview.')
    state = read_state(path)
    store_profile(state, outputs, name)
    write_state(path, state)


def watch(directory, lock, token, original, changed, path):
    try:
        deadline = time.monotonic() + TIMEOUT
        while time.monotonic() < deadline:
            if (directory / f'{token}.keep').exists():
                try:
                    save_layout(path, changed)
                except (OSError, ValueError, subprocess.SubprocessError):
                    break
                (directory / 'pending').replace(directory / 'kept')
                return
            if (directory / f'{token}.revert').exists():
                break
            time.sleep(0.1)
        xrandr(*original)
    finally:
        (directory / 'pending').unlink(missing_ok=True)
        for action in ('keep', 'revert'):
            (directory / f'{token}.{action}').unlink(missing_ok=True)
        os.close(lock)


def listing(path, outputs):
    state = read_state(path)
    return {'outputs': outputs, 'profiles': profile_summary(state, outputs), 'dpi': state['dpi']}


def apply_profile(path, directory, outputs, original, hotplug):
    state = read_state(path)
    if state['dpi'] is not None and not hotplug:
        merge_dpi(state['dpi'])
    key = profile_key(outputs)
    profile = state['profiles'].get(key)
    if profile is None:
        return {}
    changed = layout_args(outputs, profile['outputs'])
    if original == changed:
        return {}
    marker = directory / 'hotplug'
    if hotplug:
        try:
            last = json.loads(marker.read_text())
        except (OSError, ValueError):
            last = None
        now = time.time()
        if not should_apply_hotplug(last, key, changed, now):
            return {}
        marker.write_text(json.dumps({'key': key, 'args': changed, 'time': now}))
    xrandr('--dryrun', *changed)
    try:
        xrandr(*changed)
    except (OSError, ValueError, subprocess.SubprocessError):
        xrandr(*original)
        raise
    return {'applied': profile['name']}


def main(operation, data_dir, value='', extra=''):
    path = Path(data_dir) / 'profiles.json'
    key = hashlib.sha256(os.environ['DISPLAY'].encode()).hexdigest()[:16]
    directory = Path(os.environ['XDG_RUNTIME_DIR']) / ('noctalia-randr-' + key)
    directory.mkdir(mode=0o700, exist_ok=True)
    pending = directory / 'pending'
    if operation in ('keep', 'revert'):
        if not pending.exists() or not value or pending.read_text() != value:
            raise ValueError('The preview has expired. Refresh to see the current layout.')
        (directory / f'{value}.{operation}').touch()
        for _ in range(130):
            if not pending.exists():
                break
            time.sleep(0.1)
        else:
            raise ValueError('Display confirmation timed out. Refresh to check the layout.')
        kept = directory / 'kept'
        if operation == 'keep' and (not kept.exists() or kept.read_text() != value):
            raise ValueError('Could not save this preview. Refresh and try again.')
        return listing(path, parse(xrandr('--query')))

    with (directory / 'lock').open('a') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            if operation in ('restore', 'hotplug'):
                return {}
            raise ValueError('Another preview is running. Wait for it to finish.')
        outputs = parse(xrandr('--query'))
        if operation == 'list':
            return listing(path, outputs)
        if operation in ('save-profile', 'rename-profile', 'delete-profile', 'set-dpi'):
            state = read_state(path)
            if operation == 'save-profile':
                store_profile(state, outputs, value)
            elif operation == 'set-dpi':
                dpi = None if value == '' else int(value) if re.fullmatch(r'\d{1,4}', value) else -1
                if dpi is not None:
                    merge_dpi(dpi)
                state['dpi'] = dpi
            elif value not in state['profiles']:
                raise ValueError('That display profile no longer exists.')
            elif operation == 'delete-profile':
                del state['profiles'][value]
            elif not extra.strip():
                raise ValueError('Enter a profile name.')
            else:
                state['profiles'][value]['name'] = extra.strip()
            write_state(path, state)
            return listing(path, outputs)
        original = layout_args(outputs, outputs)
        if operation in ('restore', 'hotplug'):
            return apply_profile(path, directory, outputs, original, operation == 'hotplug')
        if operation != 'preview':
            raise ValueError('Unknown display action.')
        changed = layout_args(outputs, json.loads(value))
        xrandr('--dryrun', *changed)
        token = secrets.token_hex(16)
        pending.write_text(token)
        subprocess.Popen([sys.executable, __file__, 'watch', str(directory), str(lock.fileno()),
                          token, json.dumps(original), json.dumps(changed), str(path)],
                         pass_fds=(lock.fileno(),), start_new_session=True,
                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            xrandr(*changed)
        except (OSError, ValueError, subprocess.SubprocessError):
            (directory / f'{token}.revert').touch()
            raise
        return {'token': token, 'seconds': TIMEOUT}


if __name__ == '__main__':
    if sys.argv[1] == 'watch':
        watch(Path(sys.argv[2]), int(sys.argv[3]), sys.argv[4], json.loads(sys.argv[5]),
              json.loads(sys.argv[6]), Path(sys.argv[7]))
    else:
        try:
            print(json.dumps(main(*sys.argv[1:])))
        except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
            print(json.dumps({'error': str(error)}))
