import os
from pathlib import Path
import runpy
import tempfile
import unittest
from unittest.mock import patch


helper = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'assets/plugins/sxhkd/key_editor.py'))
main = helper['main']


class SxhkdConfig(unittest.TestCase):
    def setUp(self):
        work = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(patch.dict(os.environ, {'XDG_CONFIG_HOME': str(work), 'DISPLAY': ''}))
        self.work = work
        self.path = work / 'noc-x/sxhkd/noc-x.sxhkdrc'
        self.path.parent.mkdir(parents=True)
        self.target = work / 'main.conf'
        self.path.symlink_to(self.target)
        self.original = (
            '# Applications\r\nsuper + {b,c}\r\n\tlaunch {browser,chat}\r\n\r\n'
            '## ─── Windows ───\r\nsuper + \\\r\n{h,j}\r\n'
            '    move \\\r\n      {west,south}\r\n\r\n'
            '# Keep these notes.\r\n# Notes can span multiple lines.\r\n'
        ).encode()
        self.target.write_bytes(self.original)
        self.target.chmod(0o640)

    def change(self, operation, snapshot, *args):
        return main([operation, snapshot['path'], snapshot['revision'], *map(str, args)])

    def test_edit_preserves_layout_and_places_new_or_moved_bindings(self):
        config = main(['list'])
        self.assertEqual(config['sections'], ['General', 'Applications', 'Windows'])
        apps, windows = config['bindings']
        self.assertEqual((windows['keys'], windows['command']), ('super + {h,j}', 'move {west,south}'))
        edited = self.change('save', config, apps['line'], 'Applications', apps['keys'], 'launch {a,b}')
        self.assertEqual(self.target.read_bytes(), self.original.replace(b'launch {browser,chat}', b'launch {a,b}'))
        added = self.change('save', edited, -1, 'Applications', 'super + e', 'open-file-manager')
        self.assertEqual([bind['section'] for bind in added['bindings']], ['Applications', 'Applications', 'Windows'])
        moved = self.change('save', added, added['bindings'][2]['line'], 'Focus', windows['keys'], windows['command'])
        self.assertIn(b'## Focus\r\nsuper + \\\r\n{h,j}\r\n    move \\\r\n      {west,south}\r\n', self.target.read_bytes())
        self.assertIn(b'# Keep these notes.\r\n# Notes can span multiple lines.\r\n', self.target.read_bytes())
        self.assertTrue(self.path.is_symlink())
        self.assertEqual(self.target.stat().st_mode & 0o777, 0o640)
        removed = self.change('remove', moved, moved['bindings'][0]['line'])
        self.assertEqual([bind['keys'] for bind in removed['bindings']], ['super + e', windows['keys']])

    def test_stale_revisions_and_incomplete_bindings_leave_file_alone(self):
        config = main(['list'])
        for keys, command in [('# comment', 'test'), ('super + z', 'test \\'), ('super + z\nother', 'test')]:
            with self.assertRaises(ValueError):
                self.change('save', config, -1, 'Applications', keys, command)
        self.assertEqual(self.change('save', config, -1, 'Applications', 'super + {b,c}', 'test')['conflicts'][0]['keys'],
                         'super + {b,c}')
        self.assertEqual(self.target.read_bytes(), self.original)
        changed = self.original + b'# External edit\n'
        self.target.write_bytes(changed)
        with self.assertRaisesRegex(ValueError, 'changed on disk'):
            self.change('remove', config, config['bindings'][0]['line'])
        self.assertEqual(self.target.read_bytes(), changed)
        with self.assertRaisesRegex(ValueError, 'No sxhkd daemon'):
            main(['reload', config['path']])

    def test_unfinished_continuation_cannot_swallow_a_new_section(self):
        original = self.original + b'super + \\\n'
        self.target.write_bytes(original)
        with self.assertRaisesRegex(ValueError, 'surrounding lines'):
            self.change('save', main(['list']), -1, 'Workspaces', 'super + space', 'switch')
        self.assertEqual(self.target.read_bytes(), original)

    def test_action_labels_follow_bindings_and_leave_section_comments_intact(self):
        config = main(['list'])
        app = config['bindings'][0]
        saved = self.change('save', config, app['line'], app['section'], app['keys'], app['command'], 'Choose browser')
        self.assertEqual(saved['bindings'][0]['label'], 'Choose browser')
        self.assertIn(b'# Applications\r\n# Action: Choose browser\r\nsuper + {b,c}', self.target.read_bytes())
        moved = self.change('save', saved, saved['bindings'][0]['line'], 'Tools', app['keys'], app['command'], 'Launch browser')
        self.assertEqual(moved['bindings'][-1]['label'], 'Launch browser')
        self.assertIn(b'## Tools\r\n# Action: Launch browser\r\n', self.target.read_bytes())
        cleared = self.change('save', moved, moved['bindings'][-1]['line'], 'Tools', app['keys'], app['command'], '')
        self.assertEqual(cleared['bindings'][-1]['label'], '')
        self.assertNotIn(b'# Action:', self.target.read_bytes())
        named = self.change('save', cleared, cleared['bindings'][-1]['line'], 'Tools', app['keys'], app['command'], 'One more name')
        self.change('remove', named, named['bindings'][-1]['line'])
        self.assertNotIn(b'# Action:', self.target.read_bytes())
        self.assertIn(b'# Applications\r\n', self.target.read_bytes())

    def test_recorded_chord_conflicts_ignore_modifier_order_and_spacing(self):
        self.target.write_bytes(b'## Windows\ncontrol+super+q\n    close-window\n')
        config = main(['list'])
        self.assertEqual(self.change('save', config, -1, 'Windows', 'super + ctrl + q', 'other')['conflicts'],
                         [{'keys': 'control+super+q', 'command': 'close-window', 'label': '', 'source': 'noc-x'}])
        self.assertEqual(self.target.read_bytes(), b'## Windows\ncontrol+super+q\n    close-window\n')
        released = self.change('save', config, -1, 'Windows', 'super + ctrl + @q', 'other')
        self.assertEqual(len(released['bindings']), 2)

    def test_split_keeps_sxhkd_pairing_order_flags_and_section(self):
        self.target.write_bytes(b'# Windows\r\n# Action: Window action\r\n{_,shift + }super + @{1-2}\r\n'
                                b'\t; notify {plain,loud} {one,two}\r\n\r\n# Other\r\nsuper + z\r\n\tother\r\n')
        config = main(['list'])
        self.assertEqual(config['bindings'][0]['splitCount'], 4)
        split = self.change('split', config, config['bindings'][0]['line'])
        self.assertEqual([(bind['keys'], bind['command']) for bind in split['bindings'][:-1]], [
            ('super + @1', '; notify plain one'), ('shift + super + @1', '; notify loud one'),
            ('super + @2', '; notify plain two'), ('shift + super + @2', '; notify loud two'),
        ])
        self.assertTrue(all(bind['section'] == 'Windows' and bind['label'] == 'Window action' and not bind['splitCount']
                            for bind in split['bindings'][:-1]))
        self.assertTrue(self.target.read_bytes().endswith(b'# Other\r\nsuper + z\r\n\tother\r\n'))
        self.assertIn(b'\t; notify loud two\r\n', self.target.read_bytes())
        with self.assertRaisesRegex(ValueError, 'changed on disk'):
            self.change('split', config, config['bindings'][0]['line'])

    def test_split_repeats_a_shared_command_and_declines_cycles(self):
        self.target.write_bytes(b'## Windows\nsuper + @{a,b}\n    printf "\\{literal\\}"\n')
        config = main(['list'])
        split = self.change('split', config, config['bindings'][0]['line'])
        self.assertEqual([bind['command'] for bind in split['bindings']], ['printf "\\{literal\\}"'] * 2)
        for keys, command in [('super + {a,a}', 'run {a,b}'), ('super + a', 'run {a,b}'),
                              ('super + {a,b}', 'run {a,b,c}'), ('super + {{a,b},c}', 'run {a,b,c}')]:
            original = f'## Windows\n{keys}\n    {command}\n'.encode()
            self.target.write_bytes(original)
            config = main(['list'])
            self.assertEqual(config['bindings'][0]['splitCount'], 0)
            with self.assertRaisesRegex(ValueError, 'cannot be split'):
                self.change('split', config, config['bindings'][0]['line'])
            self.assertEqual(self.target.read_bytes(), original)

    def test_individual_group_rows_are_read_only_until_edited(self):
        original = b'# Audio\n# Action: Change volume\nsuper + {F10,F11,F12}\n    sound {mute,less,more}\n'
        self.target.write_bytes(original)
        config = main(['list'])
        group = config['bindings'][0]
        self.assertFalse(group['directional'])
        self.assertEqual([member['keys'] for member in group['members']], ['super + F10', 'super + F11', 'super + F12'])
        self.assertEqual(self.target.read_bytes(), original)
        edited = self.change('save', config, f'{group["line"]}:1', 'Audio', 'alt + F11', 'custom', 'Turn down')
        self.assertEqual([(row['keys'], row['command'], row['label']) for row in edited['bindings']], [
            ('super + F10', 'sound mute', 'Change volume'), ('alt + F11', 'custom', 'Turn down'),
            ('super + F12', 'sound more', 'Change volume'),
        ])
        self.target.write_bytes(original)
        removed = self.change('remove', config, f'{group["line"]}:1')
        self.assertEqual([row['keys'] for row in removed['bindings']], ['super + F10', 'super + F12'])

    def test_directional_layouts_keep_flags_and_direction_order(self):
        keys = 'alt + shift + ~@{k,h,l,j}'
        cmd = 'bspc node --swap {north,west,east,south} --follow'
        self.target.write_text(f'## Windows\n{keys}\n    {cmd}\n')
        config = main(['list'])
        group = config['bindings'][0]
        self.assertTrue(group['directional'])
        self.assertEqual(group['layout'], 'Vim keys')
        self.assertNotIn('members', group)
        arrows = main(['direction', keys, cmd, 'Arrow keys'])['chord']
        self.assertEqual(arrows, 'alt + shift + ~@{Up,Left,Right,Down}')
        saved = self.change('save', config, group['line'], group['section'], arrows, cmd)
        self.assertEqual(saved['bindings'][0]['layout'], 'Arrow keys')
        self.assertEqual(main(['direction', arrows, cmd, 'Vim keys'])['chord'], keys)
        self.assertIn('conflicts', self.change('save', saved, -1, 'Windows', 'shift + alt + ~@Left', 'other'))
        with self.assertRaisesRegex(ValueError, 'shortcut has changed'):
            self.change('remove', saved, f'{group["line"]}:1')

    def test_new_brace_shortcuts_follow_the_default_grouping(self):
        self.target.write_text('')
        added = self.change('save', main(['list']), -1, 'Audio', 'super + {F11,F12}', 'sound {less,more}', '')
        self.assertEqual([row['keys'] for row in added['bindings']], ['super + F11', 'super + F12'])
        focus = self.change('save', added, -1, 'Windows', 'super + {Left,Down,Up,Right}',
                            'bspc node -f {west,south,north,east}', '')
        self.assertEqual(len(focus['bindings']), 3)
        self.assertEqual(focus['bindings'][2]['layout'], 'Arrow keys')


class SxhkdOverrides(unittest.TestCase):
    def setUp(self):
        work = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(patch.dict(os.environ, {'XDG_CONFIG_HOME': str(work), 'DISPLAY': ''}))
        self.generated = work / 'noc-x/sxhkd/noc-x.sxhkdrc'
        self.user = work / 'sxhkd/sxhkdrc'
        self.user.parent.mkdir()
        self.original = b'# Apps\nsuper + Return\n\tkitty\n\nsuper + a ; b\n\tchain\n'
        self.user.write_bytes(self.original)

    def change(self, operation, snapshot, *args):
        return main([operation, snapshot['path'], snapshot['revision'], *map(str, args)])

    def rows(self, snapshot):
        return [(row['source'], row['keys'], row['command'], row['shadowed']) for row in snapshot['bindings']]

    def test_overrides_and_unbinds_go_to_the_generated_file_and_win(self):
        config = main(['list'])
        self.assertEqual(config['path'], str(self.generated))
        self.assertTrue(config['first'])
        self.assertEqual(self.rows(config), [('user', 'super + Return', 'kitty', False),
                                             ('user', 'super + a ; b', 'chain', False)])
        asked = self.change('save', config, -1, 'Apps', 'super + Return', 'alacritty')
        self.assertEqual(asked['conflicts'][0]['source'], 'user')
        self.assertFalse(self.generated.exists())
        replaced = self.change('replace', config, -1, 'Apps', 'super + Return', 'alacritty')
        unbound = self.change('replace', replaced, -1, 'Unbound', 'super + a', 'true')
        self.assertEqual(self.rows(unbound), [
            ('noc-x', 'super + Return', 'alacritty', False), ('noc-x', 'super + a', 'true', False),
            ('user', 'super + Return', 'kitty', True), ('user', 'super + a ; b', 'chain', True)])
        self.assertEqual(self.user.read_bytes(), self.original)
        self.assertEqual(self.generated.stat().st_mode & 0o777, 0o644)
        restored = self.change('remove', unbound, unbound['bindings'][1]['line'])
        self.assertEqual(self.rows(restored)[-1], ('user', 'super + a ; b', 'chain', False))

    def test_generated_file_loses_when_sxhkd_loads_it_after_the_user_file(self):
        listing = helper['listing']
        self.generated.parent.mkdir(parents=True)
        source = b'super + Return\n\talacritty\n'
        snapshot = listing(self.generated, [self.user, self.generated], source, True)
        self.assertFalse(snapshot['first'])
        self.assertEqual(self.rows(snapshot)[0], ('noc-x', 'super + Return', 'alacritty', True))
        missing = listing(self.generated, [self.user], source, True)
        self.assertFalse(missing['loaded'])

    def test_replace_drops_generated_duplicates_of_the_new_hotkey(self):
        self.generated.parent.mkdir(parents=True)
        self.generated.write_bytes(b'## Apps\nctrl + super + e\n\tfiles\n\nsuper + t\n\tterm\n')
        config = main(['list'])
        moved = self.change('replace', config, config['bindings'][1]['line'], 'Apps', 'super + control + e', 'term')
        self.assertEqual([(row['keys'], row['command']) for row in moved['bindings'] if row['source'] == 'noc-x'],
                         [('super + control + e', 'term')])


if __name__ == "__main__":
    unittest.main()
