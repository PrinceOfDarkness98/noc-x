#!/usr/bin/env python3
"""Read and apply bspwm settings and colors for Noc-X."""
from collections import Counter
from contextlib import contextmanager
import errno
import fcntl
import json
import os
from pathlib import Path
import re
import select
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import time


def bspc(*args):
    result = subprocess.run(['bspc', *args], capture_output=True, text=True, timeout=3)
    if result.returncode:
        raise ValueError(result.stderr.strip() or f'BSPWM did not accept the {args[0]} request.')
    return result.stdout.strip()


def config(key, value=None):
    if value is None:
        return bspc('config', key)
    return bspc('config', key, str(value).lower() if isinstance(value, bool) else str(value))


def xset(*args):
    result = subprocess.run(['xset', *args], env=dict(os.environ, LC_ALL='C'),
                            capture_output=True, text=True, timeout=3)
    if result.returncode:
        raise ValueError(result.stderr.strip() or 'Could not change X11 screen blanking.')
    return result.stdout


def read_blanking():
    query = xset('q')
    timeout = re.search(r'timeout:\s+(\d+)', query)
    dpms = re.search(r'DPMS is (Enabled|Disabled)', query)
    if not timeout or (not dpms and 'does not have the DPMS Extension' not in query):
        raise ValueError('Could not read X11 screen blanking settings.')
    return {'timeout': int(timeout[1]), 'dpms': dpms[1] == 'Enabled' if dpms else None}


def set_blanking(settings):
    timeout, dpms = settings['timeout'], settings['dpms']
    args = ['s', str(timeout) if timeout else 'off']
    if dpms is not None:
        args.append('+dpms' if dpms else '-dpms')
    xset(*args)


def update_blanking(state, prevent):
    saved = state.get('blanking')
    if 'blanking' in state and (
            not isinstance(saved, dict) or type(saved.get('timeout')) is not int
            or not 0 <= saved['timeout'] <= 32767 or 'dpms' not in saved
            or (saved['dpms'] is not None and type(saved['dpms']) is not bool)):
        raise ValueError('Invalid saved screen blanking settings.')
    if not prevent and saved is None:
        return
    current = read_blanking()
    target = dict(timeout=0, dpms=False) if prevent else saved.copy()
    if current['dpms'] is None or target['dpms'] is None:
        target['dpms'] = current['dpms']
    if current != target:
        try:
            set_blanking(target)
            if read_blanking() != target:
                raise ValueError('X11 did not apply the screen blanking settings.')
        except (OSError, ValueError, subprocess.SubprocessError):
            set_blanking(current)
            raise
    if prevent:
        state.setdefault('blanking', current)
    else:
        del state['blanking']
    return current


def plan_placement(locations, targets):
    current = locations.copy()
    if set(current.values()) != set((current | targets).values()):
        raise ValueError('Keep at least one workspace on each monitor.')
    commands = []
    while (pending := {desk: target for desk, target in targets.items() if current[desk] != target}):
        counts = Counter(current.values())
        desk = next((desk for desk in pending if counts[current[desk]] > 1), None)
        if desk is not None:
            commands.append(('desktop', hex(desk), '--to-monitor', hex(pending[desk]), '--follow'))
        else:
            # Every remaining source has one desktop, so the remaining moves form cycles.
            desk = next(iter(pending))
            other = next(other for other in pending if current[other] == pending[desk])
            commands.append(('desktop', hex(desk), '--swap', hex(other), '--follow'))
            current[other] = current[desk]
        current[desk] = pending[desk]
    return commands


def read_monitors():
    return json.loads(bspc('wm', '-d'))['monitors']


def placement_state():
    monitors = read_monitors()
    outputs = {monitor['name']: monitor['id'] for monitor in monitors}
    names = Counter(desk['name'] for monitor in monitors for desk in monitor['desktops'])
    desks = {desk['name']: desk['id'] if names[desk['name']] == 1 else None
             for monitor in monitors for desk in monitor['desktops']}
    locations = {desk['id']: monitor['id'] for monitor in monitors for desk in monitor['desktops']}
    return outputs, desks, locations


def validate_placement(changes):
    if not isinstance(changes, list) or any(
            not isinstance(row, dict) or row.keys() - {'workspace', 'output', 'created', 'renamedFrom'}
            or not all(isinstance(row.get(key), str) and row[key] for key in ('workspace', 'output'))
            or ('renamedFrom' in row and not isinstance(row['renamedFrom'], str))
            or type(row.get('created', False)) is not bool for row in changes):
        raise ValueError('Invalid BSPWM workspace placement.')
    if len({row['workspace'] for row in changes}) != len(changes):
        raise ValueError('Each workspace can be assigned only once.')


def validate_workspace_name(name):
    if not name.strip():
        raise ValueError('Enter a workspace name or number.')
    # BSPWM stores names in a 32-byte buffer and includes them verbatim in its JSON state.
    if len(name.encode('utf-8')) > 31:
        raise ValueError('Workspace names can use up to 31 UTF-8 bytes.')
    if '..' in name or re.search(r'[\x00-\x1f\x7f"\\#:]', name):
        raise ValueError('Use a name without control characters, quotes, backslashes, #, : or two consecutive dots.')


def create_workspace(name, monitor):
    validate_workspace_name(name)
    bspc('monitor', hex(monitor), '--add-desktops', name)


def confirm_placement(changes, outputs, desks, locations):
    return [row for row in changes if row['output'] in outputs
            and locations.get(desks.get(row['workspace'])) == outputs[row['output']]]


def add_workspace(row):
    validate_placement([row])
    outputs, desks, _ = placement_state()
    name, output = row['workspace'], row['output']
    if name in desks:
        raise ValueError(f'Workspace {name} already exists.')
    if output not in outputs:
        raise ValueError(f'Monitor {output} is unavailable.')
    create_workspace(name, outputs[output])
    applied = confirm_placement([dict(row, created=True)], *placement_state())
    if not applied:
        raise ValueError('BSPWM did not report the new workspace on the selected monitor.')
    return {'applied': applied, 'warning': ''}


def edit_workspace(edit):
    if (not isinstance(edit, dict) or edit.keys() - {'id', 'workspace', 'name'}
            or type(edit.get('id')) is not int or not isinstance(edit.get('workspace'), str)
            or ('name' in edit and not isinstance(edit['name'], str))):
        raise ValueError('Invalid BSPWM workspace edit.')
    desk_id, old = edit['id'], edit['workspace']
    name = edit.get('name')
    monitors = read_monitors()
    monitor = next((monitor for monitor in monitors if any(
        desk['id'] == desk_id and desk['name'] == old for desk in monitor['desktops'])), None)
    if monitor is None:
        raise ValueError('The workspace has changed. Select it again.')
    if name is None:
        if len(monitor['desktops']) <= 1:
            raise ValueError('Keep at least one workspace on each monitor.')
        if any(d['id'] == desk_id and d['root'] is not None for d in monitor['desktops']):
            raise ValueError('Move windows to another workspace before removing it.')
        bspc('desktop', hex(desk_id), '--remove')
    else:
        validate_workspace_name(name)
        if any(desk['name'] == name for monitor in monitors for desk in monitor['desktops']):
            raise ValueError(f'Workspace {name} already exists.')
        bspc('desktop', hex(desk_id), '--rename', name)
    outputs, desks, locations = placement_state()
    if (desk_id in locations if name is None else desks.get(name) != desk_id):
        raise ValueError('BSPWM did not confirm the workspace change.')
    return {'workspace': old, 'name': name, 'lastWithName': old not in desks,
            'output': next((output for output, ident in outputs.items() if ident == locations.get(desk_id)),
                           monitor['name'])}


def apply_placement(changes, *, restoring=False, removed=()):
    validate_placement(changes)
    if not isinstance(removed, (list, tuple)) or any(not isinstance(name, str) for name in removed):
        raise ValueError('Invalid list of removed BSPWM workspaces.')
    outputs, desks, locations = placement_state()
    warnings = []
    kept_names = {row['workspace'] for row in changes}
    if restoring:
        missing = [row for row in changes if row.get('created')
                   and row['workspace'] not in desks and row['output'] in outputs]
        for row in missing:
            try:
                name, origin = row['workspace'], row.get('renamedFrom')
                if origin in removed and origin not in kept_names and desks.get(origin) is not None:
                    validate_workspace_name(name)
                    bspc('desktop', hex(desks[origin]), '--rename', name)
                    desks.pop(origin)
                else:
                    create_workspace(name, outputs[row['output']])
            except (OSError, ValueError, subprocess.SubprocessError) as error:
                warnings.append(str(error))
        if missing:
            outputs, desks, locations = placement_state()
    targets = {}
    for row in changes:
        workspace, output = row['workspace'], row['output']
        if desks.get(workspace) is not None and output in outputs:
            targets[desks[workspace]] = outputs[output]
        elif not restoring:
            raise ValueError(f'Workspace {workspace} is missing or ambiguous, or monitor {output} is unavailable.')
    commands = plan_placement(locations, targets)
    try:
        for command in commands:
            bspc(*command)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        warnings.append(str(error))
    if commands:
        outputs, desks, locations = placement_state()
    applied = confirm_placement(changes, outputs, desks, locations)
    if restoring:
        kept_names.update(row['renamedFrom'] for row in changes
                          if row.get('renamedFrom') and row not in applied)
        counts = Counter(locations.values())
        for name in dict.fromkeys(removed):
            desk = desks.get(name)
            if name in kept_names or desk is None or counts[locations[desk]] < 2:
                continue
            try:
                bspc('desktop', hex(desk), '--remove')
                counts[locations[desk]] -= 1
            except (OSError, ValueError, subprocess.SubprocessError) as error:
                warnings.append(str(error))
    if not restoring and len(applied) != len(changes) and not warnings:
        warnings.append('BSPWM did not report all requested workspace moves.')
    return {'applied': applied, 'warning': '\n'.join(warnings)}


COLOR_KEYS = ('normal_border_color', 'active_border_color', 'focused_border_color', 'presel_feedback_color')


def checked_colors(values):
    if not isinstance(values, dict) or set(values) != set(COLOR_KEYS) or any(
            not isinstance(value, str) or not re.fullmatch(r'#[0-9a-fA-F]{6}', value) for value in values.values()):
        raise ValueError('Invalid bspwm colors.')
    return values


def update_colors(operation):
    directory = Path(os.getenv('XDG_CONFIG_HOME') or Path.home() / '.config') / 'noc-x/bspwm'
    palette = directory / 'colors.conf'
    state = directory / 'colors.json'
    if operation != 'colors-apply' and not state.exists():
        return
    with (directory / 'colors.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        saved = json.loads(state.read_text()) if state.exists() else None
        if saved is not None:
            if not isinstance(saved, dict):
                raise ValueError('Invalid saved bspwm colors.')
            original = checked_colors(saved.get('original'))
            applied = checked_colors(saved.get('applied'))
        elif operation != 'colors-apply':
            return
        if operation != 'colors-undo':
            lines = palette.read_text().splitlines()
            if len(lines) != len(COLOR_KEYS):
                raise ValueError('Expected four bspwm colors.')
            colors = checked_colors(dict(line.split() for line in lines))
            if operation == 'colors-restore' and colors != applied:
                raise ValueError('Saved bspwm colors were edited. Reapply the template.')
        current = checked_colors({key: config(key) for key in COLOR_KEYS})
        if operation == 'colors-undo':
            colors = {key: original[key] for key in COLOR_KEYS if current[key].lower() == applied[key].lower()}
        changed = []
        try:
            for key, value in colors.items():
                if current[key].lower() != value.lower():
                    config(key, value)
                    changed.append(key)
            if operation == 'colors-undo':
                state.unlink()
            elif operation == 'colors-apply':
                with tempfile.NamedTemporaryFile('w', dir=directory, delete=False) as staged:
                    json.dump(dict(original=original if saved else current, applied=colors), staged)
                os.replace(staged.name, state)
        except (OSError, ValueError, subprocess.SubprocessError):
            for key in reversed(changed):
                config(key, current[key])
            raise


# System Settings writes bspwm settings and rules to a file Noc-X owns. The user's bspwmrc sources it from
# its last line, so its values win over earlier bspwmrc lines at startup.
BOOLEAN = ('true', 'false')
SETTINGS = {
    'window_gap': (-1000, 1000),
    'top_padding': (-1000, 1000),
    'right_padding': (-1000, 1000),
    'bottom_padding': (-1000, 1000),
    'left_padding': (-1000, 1000),
    'border_width': (0, 1000),
    'borderless_monocle': BOOLEAN,
    'borderless_singleton': BOOLEAN,
    **{key: '#rrggbb' for key in COLOR_KEYS},
    'split_ratio': (0.0, 1.0),
    'automatic_scheme': ('longest_side', 'alternate', 'spiral'),
    'initial_polarity': ('first_child', 'second_child'),
    'removal_adjustment': BOOLEAN,
    'single_monocle': BOOLEAN,
    'gapless_monocle': BOOLEAN,
    'focus_follows_pointer': BOOLEAN,
    'pointer_follows_focus': BOOLEAN,
    'pointer_follows_monitor': BOOLEAN,
    'click_to_focus': ('any', 'button1', 'button2', 'button3', 'none'),
    'swallow_first_click': BOOLEAN,
    'pointer_modifier': ('shift', 'control', 'lock', 'mod1', 'mod2', 'mod3', 'mod4', 'mod5'),
    **{f'pointer_action{button}': ('move', 'resize_side', 'resize_corner', 'focus', 'none') for button in (1, 2, 3)},
}
RULE_FIELDS = ('class', 'instance', 'name')
SELECTOR = re.compile(r'[^\s\'"\\=]{1,64}')
FLAG = ('on', 'off')
CONSEQUENCES = {
    'monitor': SELECTOR,
    'desktop': SELECTOR,
    'node': SELECTOR,
    'state': ('tiled', 'pseudo_tiled', 'floating', 'fullscreen'),
    'layer': ('below', 'normal', 'above'),
    'split_dir': ('north', 'west', 'south', 'east'),
    'split_ratio': re.compile(r'0?\.[0-9]*[1-9][0-9]*'),
    'rectangle': re.compile(r'[0-9]{1,5}x[0-9]{1,5}[+-][0-9]{1,5}[+-][0-9]{1,5}'),
    'honor_size_hints': ('true', 'false', 'tiled', 'floating'),
    **{key: FLAG for key in ('hidden', 'sticky', 'private', 'locked', 'marked', 'center', 'follow', 'manage',
                             'focus', 'border')},
}
# bspwm copies rule consequences into a 256-byte buffer, so longer ones would be cut short.
MAX_EFFECTS = 255
INSTALL_MARKER = '# Noc-X: generated settings below'
GENERATED_SHELL = '"${XDG_CONFIG_HOME:-$HOME/.config}/noc-x/bspwm/bspwmrc.sh"'
INSTALL_LINE = f'[ -f {GENERATED_SHELL} ] && . {GENERATED_SHELL}'
GENERATED_HEADER = ('# Generated by Noc-X System Settings. Noc-X rewrites this file; edit bspwmrc instead.',
                    '# bspwmrc sources it from its last line.')
# Floating by default is one match-all rule. Its generated line carries a marker so it never reads as a window rule.
FLOATING_ARGS = ('rule', '-a', '*:*:*', 'state=floating')
FLOATING_LINE = shlex.join(['bspc', *FLOATING_ARGS]) + '  # Noc-X: floating by default'
# How `bspc rule -l` lists the floating rule.
FLOATING_LISTED = '*:*:* => state=floating'
LITERAL = re.compile(r'bspc[ \t]+config[ \t]+([a-z0-9_]+)[ \t]+'
                     r'(?:\'([^\'\s]*)\'|"([^"\s\\$`]*)"|([^\s\'"\\$`;&|<>()]+))[ \t]*(?:#.*)?')


def config_home(env=None):
    env = os.environ if env is None else env
    # An empty XDG_CONFIG_HOME counts as unset, like ${XDG_CONFIG_HOME:-...} in the shell.
    return Path(env.get('XDG_CONFIG_HOME') or Path(env.get('HOME') or Path.home()) / '.config')


def generated_path():
    return config_home() / 'noc-x/bspwm/bspwmrc.sh'


def bspwmrc_path():
    return config_home() / 'bspwm/bspwmrc'


def parse_setting(key, text):
    kind = SETTINGS[key]
    if kind == '#rrggbb':
        if not re.fullmatch(r'#[0-9a-fA-F]{6}', text):
            raise ValueError(f'Invalid value for {key}.')
        return text.lower()
    if kind == BOOLEAN:
        if text not in BOOLEAN:
            raise ValueError(f'Invalid value for {key}.')
        return text == 'true'
    if isinstance(kind[0], int):
        if not re.fullmatch(r'-?[0-9]{1,4}', text):
            raise ValueError(f'Invalid value for {key}.')
        return check_setting(key, int(text))
    if isinstance(kind[0], float):
        if not re.fullmatch(r'[0-9]*\.?[0-9]+', text):
            raise ValueError(f'Invalid value for {key}.')
        return check_setting(key, round(float(text), 4))
    return check_setting(key, text)


def check_setting(key, value):
    kind = SETTINGS.get(key)
    if kind is None:
        raise ValueError('Unknown bspwm setting.')
    if kind == BOOLEAN:
        valid = type(value) is bool
    elif kind == '#rrggbb':
        valid = isinstance(value, str) and re.fullmatch(r'#[0-9a-fA-F]{6}', value)
        value = value.lower() if valid else value
    elif isinstance(kind[0], int):
        valid = type(value) is int and kind[0] <= value <= kind[1]
    elif isinstance(kind[0], float):
        valid = type(value) in (int, float) and kind[0] < value < kind[1]
    else:
        valid = value in kind
    if not valid:
        raise ValueError(f'Invalid value for {key}.')
    return value


def format_setting(key, value):
    if type(value) is bool:
        return 'true' if value else 'false'
    if type(value) is float:
        return f'{value:.4f}'.rstrip('0')
    return str(value)


def check_field(value):
    if not isinstance(value, str) or re.search(r'[\x00-\x1f\x7f]', value) or value.endswith('\\'):
        raise ValueError('Rule class, instance and title use one line without a trailing backslash.')
    if len(value.encode()) > 255:
        raise ValueError('Rule class, instance and title can use up to 255 bytes.')
    return value or '*'


def effects_text(effects):
    return ' '.join(f'{key}={value}' for key, value in effects.items())


def check_rule(rule):
    if (not isinstance(rule, dict) or rule.keys() - {*RULE_FIELDS, 'oneShot', 'effects'}
            or type(rule.get('oneShot', False)) is not bool or not isinstance(rule.get('effects'), dict)):
        raise ValueError('Invalid bspwm rule.')
    effects = rule['effects']
    if not effects or effects.keys() - CONSEQUENCES.keys():
        raise ValueError('Choose at least one known rule consequence.')
    for key, value in effects.items():
        kind = CONSEQUENCES[key]
        if not isinstance(value, str) or not (kind.fullmatch(value) if isinstance(kind, re.Pattern) else value in kind):
            raise ValueError(f'Invalid value for the {key} consequence.')
    checked = {field: check_field(rule.get(field, '*')) for field in RULE_FIELDS}
    checked['oneShot'] = rule.get('oneShot', False)
    checked['effects'] = {key: effects[key] for key in CONSEQUENCES if key in effects}
    if len(effects_text(checked['effects']).encode()) > MAX_EFFECTS:
        raise ValueError(f'bspwm keeps at most {MAX_EFFECTS} bytes of rule consequences. Remove some.')
    return checked


def rule_triple(rule):
    return ':'.join(rule[field] if rule[field] == '*' else rule[field].replace(':', '\\:') for field in RULE_FIELDS)


def rule_args(rule):
    return ['rule', '-a', rule_triple(rule), *(['-o'] if rule['oneShot'] else []),
            *(f'{key}={value}' for key, value in rule['effects'].items())]


def parse_rule(words):
    fields = [part.replace('\\:', ':') for part in re.split(r'(?<!\\):', words[0])]
    if len(fields) > len(RULE_FIELDS):
        raise ValueError('Invalid bspwm rule.')
    fields += ['*'] * (len(RULE_FIELDS) - len(fields))
    one_shot = words[1:2] == ['-o']
    effects = dict(word.partition('=')[::2] for word in words[1 + one_shot:])
    return check_rule(dict(zip(RULE_FIELDS, fields), oneShot=one_shot, effects=effects))


def read_generated(path):
    """Return (settings, rules, invalid lines, floating by default) from the generated file."""
    try:
        text = path.read_text()
    except FileNotFoundError:
        return {}, [], [], False
    settings, rules, invalid, floating = {}, [], [], False
    for number, line in enumerate(text.splitlines(), 1):
        if line == FLOATING_LINE:
            floating = True
            continue
        try:
            words = shlex.split(line, comments=True)
            if not words:
                continue
            if len(words) == 4 and words[:2] == ['bspc', 'config'] and words[2] in SETTINGS:
                settings[words[2]] = parse_setting(words[2], words[3])
            elif len(words) > 3 and words[:3] == ['bspc', 'rule', '-a']:
                rules.append(parse_rule(words[3:]))
            else:
                raise ValueError(line)
        except ValueError:
            invalid.append(f'{number}: {line}')
    return settings, rules, invalid, floating


def writable_generated(path):
    """Read the generated file for a rewrite as (settings, rules, floating); refuse when a line would be lost."""
    settings, rules, invalid, floating = read_generated(path)
    if invalid:
        raise ValueError(f'Noc-X cannot read these lines of {path}; fix or delete them, then try again:\n'
                         + '\n'.join(invalid))
    return settings, rules, floating


def invalid_warning(path, invalid):
    return f'Noc-X cannot read these lines of {path}:\n' + '\n'.join(invalid) if invalid else ''


def render_generated(settings, rules, floating=False):
    lines = [*GENERATED_HEADER]
    lines += [f'bspc config {key} {format_setting(key, settings[key])}' for key in SETTINGS if key in settings]
    # Rules match head to tail and later consequences win, so window rules follow the floating rule.
    lines += [FLOATING_LINE] if floating else []
    lines += [shlex.join(['bspc', *rule_args(rule)]) for rule in rules]
    return '\n'.join(lines) + '\n'


@contextmanager
def generated_lock(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    directory = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        fcntl.flock(directory, fcntl.LOCK_EX)
        yield
    finally:
        os.close(directory)


def write_generated(path, text):
    with tempfile.NamedTemporaryFile('w', dir=path.parent, prefix='.bspwmrc-', delete=False) as staged:
        try:
            staged.write(text)
            staged.flush()
            os.fchmod(staged.fileno(), 0o644)
            os.fsync(staged.fileno())
            os.replace(staged.name, path)
        finally:
            Path(staged.name).unlink(missing_ok=True)


def scan_bspwmrc(text):
    """Return the index of the install line and, per setting, the bspwmrc lines that set it.

    Each hit is (line index, value); value is None unless the line is a simple top-level literal."""
    lines = text.splitlines()
    source = next((index for index, line in enumerate(lines) if line.strip() == INSTALL_LINE), None)
    found = {}
    for index, line in enumerate(lines):
        if index == source or line.lstrip().startswith('#'):
            continue
        match = LITERAL.fullmatch(line.rstrip())
        if match and match[1] in SETTINGS:
            raw = next(group for group in match.groups()[1:] if group is not None)
            try:
                value = parse_setting(match[1], raw)
            except ValueError:
                value = None
            found.setdefault(match[1], []).append((index, value))
        elif re.search(r'\bbspc\b.*\bconfig\b', line):
            for key in SETTINGS:
                if re.search(rf'\b{key}\b', line):
                    found.setdefault(key, []).append((index, None))
    return source, found


def ownership(key, generated, source, found):
    hits = found.get(key, [])
    if key in generated:
        owner = 'shadowed' if source is not None and any(index > source for index, _ in hits) else 'noc-x'
    else:
        owner = 'user' if hits else 'unset'
    # bspwmrc runs top to bottom, so its last line for a key decides the startup value.
    literal = hits[-1][1] if hits else None
    return dict(owner=owner, value=generated.get(key), userValue=literal, userKnown=literal is not None)


def read_bspwmrc(path):
    try:
        info = os.lstat(path)
        text = path.read_text(errors='replace')
    except (FileNotFoundError, NotADirectoryError):
        return 'missing', ''
    lines = {line.strip() for line in text.splitlines()}
    if INSTALL_LINE in lines or INSTALL_MARKER in lines:
        return 'installed', text
    if stat.S_ISLNK(info.st_mode):
        return 'symlink', text
    if not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid() or info.st_nlink != 1:
        return 'unsafe', text
    return 'not-installed', text


def read_rc(path):
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
    except OSError as error:
        if error.errno == errno.ELOOP:
            raise ValueError('Your bspwmrc is a symbolic link. Add the lines below to the file it points to.') from error
        if error.errno == errno.ENOENT:
            raise ValueError('No bspwmrc was found. Create it, then add the lines below.') from error
        raise
    with os.fdopen(fd, 'rb') as stream:
        return os.fstat(fd), stream.read()


def install_bspwmrc(path):
    directory = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        fcntl.flock(directory, fcntl.LOCK_EX)
        info, content = read_rc(path)
        lines = {line.strip() for line in content.decode(errors='replace').splitlines()}
        if INSTALL_LINE in lines or INSTALL_MARKER in lines:
            return
        if not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid() or info.st_nlink != 1:
            raise ValueError('bspwmrc must be a regular file you own with a single link. Add the lines below by hand.')
        separator = b'' if not content or content.endswith(b'\n') else b'\n'
        updated = content + separator + f'\n{INSTALL_MARKER}\n{INSTALL_LINE}\n'.encode()
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix='.bspwmrc-', delete=False) as staged:
            try:
                staged.write(updated)
                staged.flush()
                os.fchmod(staged.fileno(), stat.S_IMODE(info.st_mode))
                os.fsync(staged.fileno())
                current, now = read_rc(path)
                if (current.st_dev, current.st_ino, current.st_ctime_ns) != (
                        info.st_dev, info.st_ino, info.st_ctime_ns) or now != content:
                    raise ValueError('bspwmrc changed during the write. Try again.')
                os.replace(staged.name, path)
            finally:
                Path(staged.name).unlink(missing_ok=True)
    finally:
        os.close(directory)


def live_value(key):
    try:
        return parse_setting(key, bspc('config', key))
    except (OSError, ValueError, subprocess.SubprocessError):
        return None


def settings_state(warning='', restart=()):
    path, rc_path = generated_path(), bspwmrc_path()
    generated, rules, invalid, _ = read_generated(path)
    install, text = read_bspwmrc(rc_path)
    source, found = scan_bspwmrc(text)
    settings = {key: dict(ownership(key, generated, source, found), live=live_value(key)) for key in SETTINGS}
    warning = '\n'.join(filter(None, (warning, invalid_warning(path, invalid))))
    return dict(generated=str(path), bspwmrc=str(rc_path), install=install, installLines=[INSTALL_MARKER, INSTALL_LINE],
                settings=settings, rules=rules, restartNeeded=list(restart), warning=warning)


def check_settings(changes):
    if not isinstance(changes, dict) or not changes:
        raise ValueError('Invalid bspwm settings.')
    return {key: check_setting(key, value) for key, value in changes.items()}


def write_settings(checked):
    """Write checked settings to the generated file, then set them live. Returns the live errors."""
    path = generated_path()
    with generated_lock(path):
        generated, rules, floating = writable_generated(path)
        generated.update(checked)
        write_generated(path, render_generated(generated, rules, floating))
    errors = []
    for key, value in checked.items():
        try:
            bspc('config', key, format_setting(key, value))
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            errors.append(f'{key}: {error}')
    return errors


def apply_settings(changes):
    return settings_state('\n'.join(write_settings(check_settings(changes))))


def check_setting_keys(keys):
    if not keys or any(key not in SETTINGS for key in keys):
        raise ValueError('Unknown bspwm setting.')
    return keys


def reset_settings(keys):
    errors, restart = unset_settings(check_setting_keys(keys))
    return settings_state('\n'.join(errors), restart)


def unset_settings(keys):
    """Drop `keys` from the generated file and set their bspwmrc literals live. Returns (errors, restart keys)."""
    path = generated_path()
    with generated_lock(path):
        generated, rules, floating = writable_generated(path)
        for key in keys:
            generated.pop(key, None)
        write_generated(path, render_generated(generated, rules, floating))
    _, found = scan_bspwmrc(read_bspwmrc(bspwmrc_path())[1])
    errors, restart = [], []
    for key in keys:
        literal = found[key][-1][1] if found.get(key) else None
        if literal is None:
            # bspc cannot unset a value, and the bspwmrc value is unknown or bspwm's default.
            restart.append(key)
            continue
        try:
            bspc('config', key, format_setting(key, literal))
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            errors.append(f'{key}: {error}')
    return errors, restart


def normal_triple(text):
    """A rule triple in rule_triple() form, with missing fields as '*'; None when it has too many fields."""
    parts = re.split(r'(?<!\\):', text)
    if len(parts) > len(RULE_FIELDS):
        return None
    return ':'.join(parts + ['*'] * (len(RULE_FIELDS) - len(parts)))


def scan_bspwmrc_rules(text):
    """The `bspc rule -a` lines of bspwmrc in file order, as (triple, bspc arguments).

    The arguments are None unless the line is a simple top-level literal that can be run again; the triple is None
    when the line does not show it literally."""
    found = []
    for line in text.splitlines():
        if line.lstrip().startswith('#') or not re.search(r'\bbspc\b.*\brule\b.*\s(-a|--add)(\s|$)', line):
            continue
        try:
            words = shlex.split(line, comments=True)
        except ValueError:
            words = []
        triple = None
        if len(words) > 3 and words[:2] == ['bspc', 'rule'] and words[2] in ('-a', '--add'):
            triple = normal_triple(words[3])
        literal = triple is not None and not line[:1].isspace() and not re.search(r'[$`;&|<>()\\]', line)
        found.append((triple, tuple(words[1:]) if literal else None))
    return found


def rule_commands(previous, rules, user_rules=()):
    """Return (removals, user re-adds, additions, lost triples) that replace Noc-X's live rules.

    `bspc rule -r` removes every rule with the triple, so the user's bspwmrc rules with a removed triple are added
    again first, as at startup. Unchanged one-shot rules are not added again."""
    unchanged = list(previous)
    additions = []
    for rule in rules:
        if rule['oneShot'] and rule in unchanged:
            unchanged.remove(rule)
            continue
        additions.append(tuple(rule_args(rule)))
    added = {command[2] for command in additions}
    kept = [rule for rule in previous if rule['oneShot'] and rule in rules]
    # Never use '*', which removes all rules. A triple used only by unchanged one-shot rules stays, so they can fire.
    triples = [triple for triple in dict.fromkeys(rule_triple(rule) for rule in previous)
               if triple in added or any(rule_triple(rule) == triple and rule not in kept for rule in previous)]
    readds = [args for triple, args in user_rules if triple in triples and args is not None]
    lost = [triple for triple in triples
            if any(args is None and (found is None or found == triple) for found, args in user_rules)]
    return [('rule', '-r', triple) for triple in triples], readds, additions, lost


def listed_rules():
    return bspc('rule', '-l').splitlines()


def listed_triple(triple):
    """How `bspc rule -l` prints a rule_triple(): fields joined by ':' without escapes."""
    return ':'.join(part.replace('\\:', ':') for part in re.split(r'(?<!\\):', triple))


def remove_rules(triples):
    """Remove the live rules whose class, instance and name equal one of `triples` exactly.

    bspc treats a '*' field in `rule -r <triple>` as a wildcard that also matches other rules, so triples with a '*'
    field are removed by their 1-based `rule -l` index instead, highest first so the lower indices stay valid."""
    wildcard = [triple for triple in triples if '*' in re.split(r'(?<!\\):', triple)]
    for triple in triples:
        if triple in wildcard:
            continue
        try:
            bspc('rule', '-r', triple)
        except (OSError, ValueError, subprocess.SubprocessError):
            # Nothing to remove: bspwm restarted, or a one-shot rule already fired.
            pass
    if not wildcard:
        return
    prefixes = tuple(f'{listed_triple(triple)} {kind}> ' for triple in wildcard for kind in '=-')
    indices = [index for index, line in enumerate(listed_rules(), 1) if line.startswith(prefixes)]
    if indices:
        bspc('rule', '-r', *(f'^{index}' for index in reversed(indices)))


def run_rule_commands(removals, readds, additions, floating):
    """Replace live rules; re-adds the floating rule first when a removed '*:*:*' triple took it."""
    errors = []
    triples = [command[2] for command in removals]
    try:
        remove_rules(triples)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        errors.append(str(error))
    readd_floating = [FLOATING_ARGS] if floating and '*:*:*' in triples else []
    for command in [*readd_floating, *readds, *additions]:
        try:
            bspc(*command)
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            errors.append(str(error))
    return errors


def lost_warning(lost):
    return ('bspwmrc rules for ' + ', '.join(lost) + ' could not be added again here; '
            'they return at the next bspwm restart.') if lost else ''


def apply_rules(rules):
    if not isinstance(rules, list):
        raise ValueError('Invalid bspwm rules.')
    checked = [check_rule(rule) for rule in rules]
    path = generated_path()
    with generated_lock(path):
        generated, previous, floating = writable_generated(path)
        write_generated(path, render_generated(generated, checked, floating))
    user_rules = scan_bspwmrc_rules(read_bspwmrc(bspwmrc_path())[1])
    removals, readds, additions, lost = rule_commands(previous, checked, user_rules)
    errors = run_rule_commands(removals, readds, additions, floating)
    return settings_state('\n'.join(filter(None, [*errors, lost_warning(lost)])))


def user_floating_copies(user_rules):
    """bspwmrc rule lines that may list as the floating rule; a line Noc-X cannot read counts as one."""
    return sum(1 for triple, args in user_rules
               if triple in (None, '*:*:*') and (args is None or args[3:] == ('state=floating',)))


def set_floating(enabled):
    """Turn floating by default on or off: the generated file first, then live.

    Returns (live errors, whether bspwm needs a restart to drop the rule)."""
    path = generated_path()
    with generated_lock(path):
        generated, rules, floating = writable_generated(path)
        if floating != enabled:
            write_generated(path, render_generated(generated, rules, enabled))
    user_rules = scan_bspwmrc_rules(read_bspwmrc(bspwmrc_path())[1])
    try:
        if enabled:
            bspc(*FLOATING_ARGS)
            # bspc adds rules at the tail, so add Noc-X's window rules again to keep them after it.
            removals, readds, additions, lost = rule_commands(rules, rules, user_rules)
            return [*run_rule_commands(removals, readds, additions, True), *filter(None, [lost_warning(lost)])], False
        # bspwmrc rules come before it and Noc-X's window rules after it, so it is the last match before the
        # window rules that list the same way. Remove it only when more rules match than bspwmrc and the window
        # rules account for, so a user's own copy is never taken; otherwise a restart drops it.
        own = sum(1 for rule in rules if not rule['oneShot']
                  and f'{listed_triple(rule_triple(rule))} => {effects_text(rule["effects"])}' == FLOATING_LISTED)
        indices = [index for index, line in enumerate(listed_rules(), 1) if line == FLOATING_LISTED]
        if len(indices) <= own + user_floating_copies(user_rules):
            return [], len(indices) > own
        bspc('rule', '-r', f'^{indices[-1 - own]}')
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        return [str(error)], False
    return [], False


def window_title(window, atoms):
    for atom, kind in atoms:
        value = window.get_full_property(atom, kind)
        if value is not None and value.value:
            data = value.value
            return data.decode(errors='replace') if isinstance(data, bytes) else str(data)
    return ''


def detect():
    try:
        from Xlib import X, XK, display, error
    except ImportError as exc:
        raise ValueError('Detecting a window needs python-xlib.') from exc
    try:
        connection = display.Display()
    except error.DisplayError as exc:
        raise ValueError('Could not connect to X11 to detect a window.') from exc
    pointer = keyboard = False
    try:
        root = connection.screen().root
        font = connection.open_font('cursor')
        # XC_crosshair from the X cursor font.
        cursor = font.create_glyph_cursor(font, 34, 35, (65535, 65535, 65535), (0, 0, 0))
        for _ in range(20):
            if not pointer:
                pointer = root.grab_pointer(False, X.ButtonPressMask, X.GrabModeAsync, X.GrabModeAsync,
                                            X.NONE, cursor, X.CurrentTime) == X.GrabSuccess
            if not keyboard:
                keyboard = root.grab_keyboard(False, X.GrabModeAsync, X.GrabModeAsync,
                                              X.CurrentTime) == X.GrabSuccess
            if pointer and keyboard:
                break
            time.sleep(0.025)
        if not pointer:
            raise ValueError('Could not grab the pointer. Close any open menu and try again.')
        escape = connection.keysym_to_keycode(XK.string_to_keysym('Escape'))
        deadline = time.monotonic() + 15
        child = None
        while time.monotonic() < deadline:
            if not connection.pending_events():
                select.select([connection.fileno()], [], [], max(0, deadline - time.monotonic()))
                continue
            event = connection.next_event()
            if event.type == X.KeyPress and event.detail == escape:
                break
            if event.type == X.ButtonPress:
                # bspwm does not reparent, so the root's child under the pointer is the client window.
                window = getattr(event.child, 'id', event.child)
                if event.detail == 1 and window:
                    child = connection.create_resource_object('window', window)
                break
        if pointer:
            connection.ungrab_pointer(X.CurrentTime)
        if keyboard:
            connection.ungrab_keyboard(X.CurrentTime)
        pointer = keyboard = False
        connection.sync()
        if child is None:
            return {'cancelled': True}
        title = window_title(child, ((connection.intern_atom('_NET_WM_NAME'), connection.intern_atom('UTF8_STRING')),
                                     (connection.intern_atom('WM_NAME'), X.AnyPropertyType)))
    except error.XError as exc:
        raise ValueError('The window closed before it could be read.') from exc
    finally:
        if pointer:
            connection.ungrab_pointer(X.CurrentTime)
        if keyboard:
            connection.ungrab_keyboard(X.CurrentTime)
        connection.close()
    try:
        node = bspc('query', '-N', '-n', hex(child.id))
    except ValueError as exc:
        raise ValueError('That window is not managed by bspwm.') from exc
    client = json.loads(bspc('query', '-T', '-n', node)).get('client') or {}
    return {'class': client.get('className', ''), 'instance': client.get('instanceName', ''), 'name': title}


# Canonical layout order: the picker, the Enabled layouts list and layout-cycle follow it. bspwm has tiled and
# monocle; the others are bsp-layout layouts.
LAYOUTS = ('tiled', 'monocle', 'tall', 'rtall', 'wide', 'rwide', 'grid', 'rgrid', 'even')
BSPWM_LAYOUTS = ('tiled', 'monocle')
MASTER_LAYOUTS = ('tall', 'rtall', 'wide', 'rwide')
MASTER_SIZE = (10, 90)
TILING_KEYS = ('enabled_layouts', 'floating_default')
DESKTOP_KEY = 'desktop:'


def bsp_layout_available():
    return shutil.which('bsp-layout') is not None


def bsp_layout(*args):
    executable = shutil.which('bsp-layout')
    if executable is None:
        raise ValueError('Install bsp-layout to use tall, wide, grid and even layouts.')
    # `set` leaves a listener running. It gets its own session and no pipes, so neither a helper timeout nor
    # Noc-X waiting for end of output is tied to it.
    capture = args[0] == 'get'
    result = subprocess.run([executable, *args], stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE if capture else subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL, text=True, timeout=10, start_new_session=True)
    if result.returncode:
        raise ValueError(f'bsp-layout did not accept the {args[0]} request. It needs bc, bspc and man on PATH.')
    return result.stdout.strip() if capture else ''


def check_layout_entry(entry):
    if (not isinstance(entry, dict) or entry.keys() - {'layout', 'master_size'}
            or entry.get('layout') not in LAYOUTS):
        raise ValueError('Invalid workspace layout.')
    checked = {'layout': entry['layout']}
    if 'master_size' in entry:
        size = entry['master_size']
        if entry['layout'] not in MASTER_LAYOUTS:
            raise ValueError('Master size applies only to the tall and wide layouts.')
        if type(size) is not int or not MASTER_SIZE[0] <= size <= MASTER_SIZE[1]:
            raise ValueError(f'Master size must be {MASTER_SIZE[0]} to {MASTER_SIZE[1]} percent.')
        checked['master_size'] = size
    return checked


def check_enabled_layouts(layouts):
    if not isinstance(layouts, list) or any(layout not in LAYOUTS for layout in layouts):
        raise ValueError('Invalid list of enabled layouts.')
    if not layouts:
        raise ValueError('Keep at least one layout enabled.')
    return [layout for layout in LAYOUTS if layout in layouts]


def check_tiling(saved):
    if not isinstance(saved, dict) or saved.keys() - {'desktops', *TILING_KEYS}:
        raise ValueError('Invalid saved tiling settings.')
    desktops = saved.get('desktops', {})
    if not isinstance(desktops, dict) or any(not isinstance(name, str) or not name for name in desktops):
        raise ValueError('Invalid saved tiling settings.')
    floating = saved.get('floating_default', False)
    if type(floating) is not bool:
        raise ValueError('Invalid value for floating_default.')
    return dict(desktops={name: check_layout_entry(entry) for name, entry in desktops.items()},
                enabled_layouts=check_enabled_layouts(saved.get('enabled_layouts', list(LAYOUTS))),
                floating_default=floating)


def read_tiling(directory):
    path = directory / 'tiling.json'
    return check_tiling(json.loads(path.read_text()) if path.exists() else {})


def write_tiling(directory, tiling):
    with tempfile.NamedTemporaryFile('w', dir=directory, delete=False) as staged:
        json.dump(tiling, staged)
    os.replace(staged.name, directory / 'tiling.json')


def desktop_ids():
    """Desktop name -> (id, user layout), for names used by exactly one desktop."""
    desks = [desk for monitor in read_monitors() for desk in monitor['desktops']]
    names = Counter(desk['name'] for desk in desks)
    return {desk['name']: (desk['id'], desk['userLayout']) for desk in desks if names[desk['name']] == 1}


def set_layout(name, desk, entry, available):
    """Set one workspace's layout. Returns a warning when bsp-layout could not stop its listener."""
    layout = entry['layout']
    if layout in BSPWM_LAYOUTS:
        warning = ''
        if available:
            # A bsp-layout listener would keep rearranging the workspace, so stop it before bspwm's layout is set.
            try:
                current = bsp_layout('get', name)
                if current in LAYOUTS and current not in BSPWM_LAYOUTS:
                    bsp_layout('remove', name)
            except (OSError, ValueError, subprocess.SubprocessError) as error:
                warning = f'{name}: {error}'
        bspc('desktop', hex(desk), '-l', layout)
        return warning
    if not available:
        raise ValueError(f'Install bsp-layout to use the {layout} layout.')
    # bsp-layout takes the master share as a fraction.
    size = ['--master-size', f'{entry["master_size"] / 100:g}'] if 'master_size' in entry else []
    bsp_layout('set', layout, name, *size)
    return ''


def tiling_state(directory):
    saved = read_tiling(directory)
    desktops = [dict(name=desk['name'], monitor=monitor['name'], layout=desk['layout'], userLayout=desk['userLayout'])
                for monitor in read_monitors() for desk in monitor['desktops']]
    return dict(desktops=desktops, saved=saved['desktops'], enabledLayouts=saved['enabled_layouts'],
                floatingDefault=saved['floating_default'], bspLayout=bsp_layout_available(), layouts=list(LAYOUTS))


def tiling_response(directory, warnings=(), restart=()):
    state = settings_state('\n'.join(filter(None, warnings)), restart)
    state['tiling'] = tiling_state(directory)
    return state


def apply_tiling(directory, changes):
    """Apply {settings?, desktops?, enabled_layouts?, floating_default?}; checks everything before any change."""
    if not isinstance(changes, dict) or not changes or changes.keys() - {'settings', 'desktops', *TILING_KEYS}:
        raise ValueError('Invalid tiling settings.')
    tiling = read_tiling(directory)
    settings = check_settings(changes['settings']) if 'settings' in changes else {}
    desktops = changes.get('desktops', {})
    if not isinstance(desktops, dict):
        raise ValueError('Invalid tiling settings.')
    desktops = {name: check_layout_entry(entry) for name, entry in desktops.items()}
    enabled = check_enabled_layouts(changes.get('enabled_layouts', tiling['enabled_layouts']))
    floating = changes.get('floating_default', tiling['floating_default'])
    if type(floating) is not bool:
        raise ValueError('Invalid value for floating_default.')
    available = bsp_layout_available()
    ids = desktop_ids() if desktops else {}
    for name, entry in desktops.items():
        if name not in ids:
            raise ValueError(f'Workspace {name} is missing or its name is used twice.')
        # Tiled and monocle stay choosable; the enabled list limits the bsp-layout layouts and the cycle.
        if entry['layout'] not in BSPWM_LAYOUTS and entry['layout'] not in enabled:
            raise ValueError(f'Enable the {entry["layout"]} layout before choosing it.')
        if entry['layout'] not in BSPWM_LAYOUTS and not available:
            raise ValueError(f'Install bsp-layout to use the {entry["layout"]} layout.')
    warnings = write_settings(settings) if settings else []
    restart = []
    if floating != tiling['floating_default']:
        errors, needs_restart = set_floating(floating)
        warnings += errors
        restart += ['floating_default'] if needs_restart else []
    for name, entry in desktops.items():
        try:
            warnings.append(set_layout(name, ids[name][0], entry, available))
            tiling['desktops'][name] = entry
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            warnings.append(f'{name}: {error}')
    tiling.update(enabled_layouts=enabled, floating_default=floating)
    write_tiling(directory, tiling)
    return tiling_response(directory, warnings, restart)


def reset_tiling(directory, keys):
    """Reset bspwm setting keys, `desktop:<name>` (back to tiled), enabled_layouts and floating_default."""
    desktops = [key[len(DESKTOP_KEY):] for key in keys if key.startswith(DESKTOP_KEY)]
    settings = [key for key in keys if key in SETTINGS]
    if not keys or len(desktops) + len(settings) + sum(key in TILING_KEYS for key in keys) != len(keys):
        raise ValueError('Unknown tiling setting.')
    tiling = read_tiling(directory)
    warnings, restart = unset_settings(settings) if settings else ([], [])
    if 'floating_default' in keys and tiling['floating_default']:
        errors, needs_restart = set_floating(False)
        warnings += errors
        restart += ['floating_default'] if needs_restart else []
        tiling['floating_default'] = False
    if 'enabled_layouts' in keys:
        tiling['enabled_layouts'] = list(LAYOUTS)
    ids = desktop_ids() if desktops else {}
    available = bsp_layout_available()
    for name in desktops:
        if tiling['desktops'].pop(name, None) is None or name not in ids:
            continue
        try:
            warnings.append(set_layout(name, ids[name][0], {'layout': 'tiled'}, available))
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            warnings.append(f'{name}: {error}')
    write_tiling(directory, tiling)
    return tiling_response(directory, warnings, restart)


def cycle_layout(directory, direction):
    """Step the focused workspace to the next or previous enabled layout, in canonical order."""
    if direction not in ('next', 'previous'):
        raise ValueError('Expected next or previous.')
    tiling = read_tiling(directory)
    available = bsp_layout_available()
    order = [layout for layout in tiling['enabled_layouts'] if available or layout in BSPWM_LAYOUTS]
    if not order:
        raise ValueError('No enabled layout is usable without bsp-layout.')
    name = bspc('query', '-D', '-d', 'focused', '--names')
    ids = desktop_ids()
    if name not in ids:
        raise ValueError(f'Workspace {name} is missing or its name is used twice.')
    saved = tiling['desktops'].get(name, {})
    position = LAYOUTS.index(saved.get('layout', ids[name][1]))
    if direction == 'next':
        layout = next((layout for layout in order if LAYOUTS.index(layout) > position), order[0])
    else:
        layout = next((layout for layout in reversed(order) if LAYOUTS.index(layout) < position), order[-1])
    entry = {'layout': layout}
    if layout in MASTER_LAYOUTS and 'master_size' in saved:
        entry['master_size'] = saved['master_size']
    warning = set_layout(name, ids[name][0], entry, available)
    tiling['desktops'][name] = entry
    write_tiling(directory, tiling)
    return {'workspace': name, 'layout': layout, 'warning': warning}


def restore_tiling(directory):
    """Apply saved layouts to the workspaces that exist and the floating rule; returns warnings."""
    tiling = read_tiling(directory)
    if not tiling['desktops'] and not tiling['floating_default']:
        return []
    warnings = []
    available = bsp_layout_available()
    ids = desktop_ids() if tiling['desktops'] else {}
    for name, entry in tiling['desktops'].items():
        if name not in ids:
            continue
        if entry['layout'] not in BSPWM_LAYOUTS and not available:
            warnings.append(f'bsp-layout is not installed, so workspace {name} keeps its bspwm layout '
                            f'instead of {entry["layout"]}.')
            continue
        try:
            warnings.append(set_layout(name, ids[name][0], entry, available))
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            warnings.append(f'{name}: {error}')
    if tiling['floating_default']:
        try:
            # bspwmrc already added it when it sources the generated file.
            if FLOATING_LISTED not in listed_rules():
                bspc(*FLOATING_ARGS)
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            warnings.append(str(error))
    return warnings


def tiling_main(operation, directory, values):
    if operation == 'tiling' and not values:
        return tiling_response(directory)
    if operation == 'tiling-apply' and len(values) == 1:
        return apply_tiling(directory, json.loads(values[0]))
    if operation == 'tiling-reset' and values:
        return reset_tiling(directory, values)
    if operation == 'layout-cycle' and len(values) == 1:
        return cycle_layout(directory, values[0])
    raise ValueError('Expected a tiling action.')


TILING_ACTIONS = ('tiling', 'tiling-apply', 'tiling-reset', 'layout-cycle')


def settings_main(args):
    operation, *values = args
    if operation == 'settings' and not values:
        return settings_state()
    if operation == 'settings-apply' and len(values) == 1:
        return apply_settings(json.loads(values[0]))
    if operation == 'settings-reset' and values:
        return reset_settings(values)
    if operation == 'rules-apply' and len(values) == 1:
        return apply_rules(json.loads(values[0]))
    if operation == 'install' and not values:
        install_bspwmrc(bspwmrc_path())
        return settings_state()
    if operation == 'detect' and not values:
        return detect()
    if operation == 'restart' and not values:
        bspc('wm', '-r')
        return {}
    raise ValueError('Expected a bspwm settings action.')


SETTINGS_ACTIONS = ('settings', 'settings-apply', 'settings-reset', 'rules-apply', 'install', 'detect', 'restart')


def main(args):
    operation, directory, *values = args
    path = Path(directory) / 'settings.json'
    # System Settings can save layouts before the plugin has run and made its data directory.
    path.parent.mkdir(parents=True, exist_ok=True)
    with (path.parent / 'settings.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if operation in TILING_ACTIONS:
            return tiling_main(operation, path.parent, values)
        state = json.loads(path.read_text()) if path.exists() else {}
        placement = state.setdefault('placement', [])
        removed = state.setdefault('removed', [])
        if operation == 'restore':
            warnings = []
            if 'blanking' in state:
                try:
                    update_blanking(state, True)
                except (ValueError, OSError, subprocess.SubprocessError) as error:
                    warnings.append(str(error))
            if placement or removed:
                warnings.append(apply_placement(placement, restoring=True, removed=removed)['warning'])
            try:
                warnings += restore_tiling(path.parent)
            except (ValueError, OSError, subprocess.SubprocessError) as error:
                warnings.append(str(error))
            return {'warning': '\n'.join(filter(None, warnings))}
        warning = ''
        previous_blanking = None
        if operation == 'blanking':
            prevent = json.loads(values[0])
            if type(prevent) is not bool:
                raise ValueError('Invalid value for prevent_blanking.')
            try:
                previous_blanking = update_blanking(state, prevent)
            except (ValueError, OSError, subprocess.SubprocessError) as error:
                warning = str(error)
        elif operation in ('place', 'add'):
            changes = json.loads(values[0])
            result = add_workspace(changes) if operation == 'add' else apply_placement(changes)
            warning = result['warning']
            for row in result['applied']:
                saved = next((p for p in placement if p['workspace'] == row['workspace']), None)
                if saved:
                    saved.update(row)
                else:
                    placement.append(row)
                if row['workspace'] in removed:
                    removed.remove(row['workspace'])
        elif operation == 'edit':
            result = edit_workspace(json.loads(values[0]))
            old, new = result['workspace'], result['name']
            if result['lastWithName']:
                previous = next((p for p in placement if p['workspace'] == old), {})
                placement[:] = [p for p in placement if p['workspace'] != old]
                if not previous.get('created') and old not in removed:
                    removed.append(old)
                if new:
                    if new in removed:
                        removed.remove(new)
                    placement.append(dict(workspace=new, output=result['output'], created=True,
                                          renamedFrom=previous.get('renamedFrom', old)))
        elif operation == 'forget':
            placement.clear()
            removed.clear()
        elif operation != 'list':
            raise ValueError('Unknown bspwm action.')
        if operation != 'list':
            try:
                with tempfile.NamedTemporaryFile('w', dir=path.parent, delete=False) as staged:
                    json.dump(state, staged)
                os.replace(staged.name, path)
            except OSError:
                if previous_blanking is not None:
                    set_blanking(previous_blanking)
                raise
        monitors = read_monitors()
        desks = [dict(id=d['id'], workspace=d['name'], output=m['name'], empty=d['root'] is None)
                 for m in monitors for d in m['desktops']]
        return dict(values=dict(prevent_blanking='blanking' in state),
                    outputs=[m['name'] for m in monitors],
                    desktops=desks, warning=warning, saved=bool(placement or removed))


if __name__ == '__main__':
    try:
        if len(sys.argv) == 2 and sys.argv[1] in ('colors-apply', 'colors-restore', 'colors-undo'):
            update_colors(sys.argv[1])
            sys.exit(0)
        if len(sys.argv) > 1 and sys.argv[1] in SETTINGS_ACTIONS:
            print(json.dumps(settings_main(sys.argv[1:])))
            sys.exit(0)
        print(json.dumps(main(sys.argv[1:])))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        if len(sys.argv) > 1 and sys.argv[1].startswith('colors-'):
            sys.exit(str(error))
        print(json.dumps({'error': str(error)}))
