import os
from pathlib import Path
import runpy
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, call, patch


helper = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'assets/plugins/bspwm/bspwm_config.py'))


class BspwmConfigTest(unittest.TestCase):
    def test_blanking_restores_original_dpms_after_restart(self):
        main = helper['main']
        original = 'timeout:  600    cycle:  60\n  DPMS is Enabled'
        disabled = 'timeout:  0    cycle:  60\n  DPMS is Disabled'
        xset = Mock(side_effect=[original, '', disabled, disabled, disabled, '', original])
        with TemporaryDirectory() as directory, patch.dict(main.__globals__, xset=xset, read_monitors=list):
            self.assertFalse(main(['list', directory])['values']['prevent_blanking'])
            main(['restore', directory])
            xset.assert_not_called()
            self.assertTrue(main(['blanking', directory, 'true'])['values']['prevent_blanking'])
            self.assertEqual(main(['restore', directory])['warning'], '')
            self.assertFalse(main(['blanking', directory, 'false'])['values']['prevent_blanking'])
            main(['restore', directory])
        self.assertEqual(xset.call_args_list, [
            call('q'), call('s', 'off', '-dpms'), call('q'), call('q'),
            call('q'), call('s', '600', '+dpms'), call('q')])

    def test_blanking_rejection_rolls_back_and_leaves_option_off(self):
        main = helper['main']
        original = 'timeout:  300    cycle:  60\n  DPMS is Disabled'
        xset = Mock(side_effect=[original, '', original, ''])
        with TemporaryDirectory() as directory, patch.dict(main.__globals__, xset=xset, read_monitors=list):
            with self.assertRaises(ValueError):
                main(['blanking', directory, '1'])
            xset.assert_not_called()
            result = main(['blanking', directory, 'true'])
            self.assertIn('did not apply', result['warning'])
            self.assertFalse(result['values']['prevent_blanking'])
            xset.assert_called_with('s', '300', '-dpms')

    def test_restore_ignores_saved_options_and_sends_no_config(self):
        restore = helper['main']
        placement = Mock(return_value={'warning': ''})
        with TemporaryDirectory() as directory, patch.dict(restore.__globals__, apply_placement=placement, bspc=Mock(
                side_effect=AssertionError('Unexpected WM command'))):
            (Path(directory) / 'settings.json').write_text(
                '{"options":{"window_gap":42},"placement":[{"workspace":"1","output":"main"}]}')
            result = restore(['restore', directory])
        placement.assert_called_once_with([{'workspace': '1', 'output': 'main'}], restoring=True, removed=[])
        self.assertEqual(result['warning'], '')

    def test_workspace_add_rejects_duplicate_and_invalid_names(self):
        add = helper['add_workspace']
        state = ({'main': 100}, {'taken': None}, {})
        with patch.dict(add.__globals__, {'bspc': lambda *_: self.fail('Unexpected WM command'),
                                         'placement_state': lambda: state}):
            for name in ('taken', '  ', 'bad"quote', 'line\nbreak', 'é' * 16):
                with self.subTest(name=name), self.assertRaises(ValueError):
                    add({'workspace': name, 'output': 'main'})

    def test_restore_creates_only_saved_additions_for_available_monitors(self):
        apply = helper['apply_placement']
        outputs = {'main': 100}
        before = (outputs, {'1': 1}, {1: 100})
        after = (outputs, {'1': 1, 'Chat notes': 10}, {1: 100, 10: 100})
        added = {'workspace': 'Chat notes', 'output': 'main', 'created': True}
        commands = []
        with patch.dict(apply.__globals__, {'bspc': lambda *args: commands.append(args),
                                           'placement_state': iter([before, after]).__next__}):
            result = apply([added, {'workspace': 'old', 'output': 'main'},
                            {'workspace': '10', 'output': 'unplugged', 'created': True}], restoring=True)
        self.assertEqual(commands, [('monitor', '0x64', '--add-desktops', 'Chat notes')])
        self.assertEqual(result, {'applied': [added], 'warning': ''})

    def test_edit_checks_the_exact_workspace_and_protects_its_monitor(self):
        edit = helper['edit_workspace']
        edit_request = {'id': 1, 'workspace': '1'}
        monitors = [{'id': 100, 'name': 'main', 'desktops': [{'id': 1, 'name': '1'}]}]
        no_command = lambda *_: self.fail('Unexpected WM command')
        with patch.dict(edit.__globals__, {'read_monitors': lambda: monitors, 'bspc': no_command}):
            with self.assertRaisesRegex(ValueError, 'at least one'):
                edit(edit_request)
            with self.assertRaisesRegex(ValueError, 'has changed'):
                edit(dict(edit_request, workspace='stale'))
        commands = []
        after = ({'main': 100}, {'Inbox': 1}, {1: 100})
        with patch.dict(edit.__globals__, {'read_monitors': lambda: monitors, 'placement_state': lambda: after,
                                           'bspc': lambda *args: commands.append(args)}):
            self.assertEqual(edit(dict(edit_request, name='Inbox')),
                             {'workspace': '1', 'name': 'Inbox', 'lastWithName': True, 'output': 'main'})
        self.assertEqual(commands, [('desktop', '0x1', '--rename', 'Inbox')])

    def test_restore_keeps_a_rename_origin_if_its_target_monitor_is_missing(self):
        apply = helper['apply_placement']
        state = ({'main': 100}, {'1': 1, '2': 2, '3': 3}, {1: 100, 2: 100, 3: 100})
        moved = {'workspace': 'Inbox', 'output': 'unplugged', 'created': True, 'renamedFrom': '1'}
        reused = {'workspace': '2', 'output': 'main', 'created': True}
        commands = []
        with patch.dict(apply.__globals__, {'placement_state': lambda: state,
                                           'bspc': lambda *args: commands.append(args)}):
            apply([moved, reused], restoring=True, removed=['1', '2', '3'])
        self.assertEqual(commands, [('desktop', '0x3', '--remove')])

    def test_placement_keeps_a_workspace_on_every_monitor(self):
        plan = helper['plan_placement']
        with self.assertRaisesRegex(ValueError, 'at least one workspace'):
            plan({1: 10, 2: 20}, {1: 20})
        self.assertEqual(plan({1: 10, 2: 20}, {1: 20, 2: 10}),
                         [('desktop', '0x1', '--swap', '0x2', '--follow')])
        self.assertEqual(plan({1: 10, 2: 20, 3: 30}, {1: 20, 2: 30, 3: 10}), [
            ('desktop', '0x1', '--swap', '0x2', '--follow'),
            ('desktop', '0x2', '--swap', '0x3', '--follow')])

    def test_placement_reports_only_assignments_confirmed_by_readback(self):
        apply = helper['apply_placement']
        outputs = {'main': 10, 'side': 20}
        names = {'1': 1, '2': 2, '3': 3, '4': 4}
        before = (outputs, names, {1: 10, 2: 10, 3: 10, 4: 20})
        after = (outputs, names, {1: 10, 2: 20, 3: 10, 4: 20})
        requested = [{'workspace': '2', 'output': 'side'}, {'workspace': '3', 'output': 'side'}]

        def command(*args):
            if args[1] == '0x3':
                raise ValueError('Monitor disappeared.')

        with patch.dict(apply.__globals__, {'bspc': command, 'placement_state': iter([before, after]).__next__}):
            result = apply(requested)
        self.assertEqual(result, {'applied': requested[:1], 'warning': 'Monitor disappeared.'})


class GeneratedSettingsTest(unittest.TestCase):
    def setUp(self):
        self.home = Path(self.enterContext(TemporaryDirectory()))
        self.enterContext(patch.dict(os.environ, {'XDG_CONFIG_HOME': str(self.home)}))
        self.commands = []

        def bspc(*args):
            self.commands.append(args)
            if args[0] == 'config' and len(args) == 2:
                raise ValueError('not running')
            return ''

        self.enterContext(patch.dict(helper['settings_main'].__globals__, bspc=bspc))
        self.rc = self.home / 'bspwm/bspwmrc'
        self.rc.parent.mkdir()

    def test_generated_file_is_deterministic_and_round_trips(self):
        render, read = helper['render_generated'], helper['read_generated']
        check = helper['check_rule']
        rules = [check({'class': 'Gimp', 'effects': {'state': 'floating', 'desktop': '^2'}}),
                 check({'class': 'kitty', 'instance': 'scratch', 'oneShot': True, 'effects': {'sticky': 'on'}})]
        first = render({'split_ratio': 0.5, 'window_gap': 8, 'focus_follows_pointer': True}, rules)
        second = render({'focus_follows_pointer': True, 'window_gap': 8, 'split_ratio': 0.5}, rules)
        self.assertEqual(first, second)
        self.assertEqual(first.splitlines()[2:], [
            'bspc config window_gap 8', 'bspc config split_ratio 0.5', 'bspc config focus_follows_pointer true',
            "bspc rule -a 'Gimp:*:*' 'desktop=^2' state=floating", "bspc rule -a 'kitty:scratch:*' -o sticky=on"])
        path = self.home / 'generated.sh'
        path.write_text(first)
        self.assertEqual(read(path), ({'window_gap': 8, 'split_ratio': 0.5, 'focus_follows_pointer': True}, rules, []))

    def test_unreadable_generated_lines_are_reported_and_block_writes(self):
        path = self.home / 'noc-x/bspwm/bspwmrc.sh'
        path.parent.mkdir(parents=True)
        damaged = 'bspc config window_gap 8\nbspc config window_gap lots\necho hand edit\n'
        path.write_text(damaged)
        self.assertEqual(helper['read_generated'](path)[2], ['2: bspc config window_gap lots', '3: echo hand edit'])
        state = helper['settings_main'](['settings'])
        self.assertIn('3: echo hand edit', state['warning'])
        for action in (['settings-apply', '{"border_width": 3}'], ['settings-reset', 'window_gap'], ['rules-apply', '[]']):
            with self.subTest(action=action[0]), self.assertRaisesRegex(ValueError, '2: bspc config window_gap lots'):
                helper['settings_main'](action)
        self.assertEqual(path.read_text(), damaged)
        self.assertEqual(self.commands, [('config', key) for key in helper['SETTINGS']])

    def test_ownership_follows_literals_scope_and_the_install_line(self):
        scan, ownership = helper['scan_bspwmrc'], helper['ownership']
        text = '\n'.join(['bspc config window_gap 10', 'bspc config -m HDMI-1 top_padding 30',
                          '  bspc config border_width 2', 'bspc config split_ratio "0.6"  # comment',
                          'bspc config focus_follows_pointer $FFP', helper['INSTALL_LINE'],
                          'bspc config split_ratio 0.4'])
        source, found = scan(text)
        self.assertEqual(source, 5)
        generated = {'window_gap': 4, 'split_ratio': 0.5}
        owners = {key: ownership(key, generated, source, found) for key in
                  ('window_gap', 'top_padding', 'border_width', 'split_ratio', 'focus_follows_pointer', 'left_padding')}
        self.assertEqual(owners['window_gap'], {'owner': 'noc-x', 'value': 4, 'userValue': 10, 'userKnown': True})
        self.assertEqual(owners['split_ratio'], {'owner': 'shadowed', 'value': 0.5, 'userValue': 0.4, 'userKnown': True})
        for key in ('top_padding', 'border_width', 'focus_follows_pointer'):
            self.assertEqual(owners[key], {'owner': 'user', 'value': None, 'userValue': None, 'userKnown': False})
        self.assertEqual(owners['left_padding']['owner'], 'unset')

    def test_apply_writes_then_sets_and_reset_restores_the_bspwmrc_literal(self):
        self.rc.write_text('bspc config window_gap 10\n')
        state = helper['settings_main'](['settings-apply', '{"window_gap": 4, "border_width": 3}'])
        self.assertIn(('config', 'window_gap', '4'), self.commands)
        self.assertEqual(state['settings']['window_gap']['owner'], 'noc-x')
        with self.assertRaises(ValueError):
            helper['settings_main'](['settings-apply', '{"window_gap": "4"}'])
        self.commands.clear()
        state = helper['settings_main'](['settings-reset', 'window_gap', 'border_width'])
        self.assertIn(('config', 'window_gap', '10'), self.commands)
        self.assertEqual(state['restartNeeded'], ['border_width'])
        self.assertNotIn('bspc config', (self.home / 'noc-x/bspwm/bspwmrc.sh').read_text())

    def test_pointer_actions_accept_only_bspwm_actions(self):
        check = helper['check_setting']
        for value in ('move', 'none'):
            with self.subTest(value=value):
                self.assertEqual(check('pointer_action1', value), value)
        with self.assertRaises(ValueError):
            check('pointer_action1', 'drag')
        with self.assertRaises(ValueError):
            helper['settings_main'](['settings-apply', '{"pointer_action1": "drag"}'])
        self.assertEqual(self.commands, [])

    def test_pointer_action_literal_with_digits_is_a_user_value(self):
        scan, ownership = helper['scan_bspwmrc'], helper['ownership']
        source, found = scan('bspc config pointer_action1 move\n')
        self.assertEqual(ownership('pointer_action1', {}, source, found),
                         {'owner': 'user', 'value': None, 'userValue': 'move', 'userKnown': True})

    def test_pointer_actions_reset_together(self):
        keys = ['pointer_action1', 'pointer_action2', 'pointer_action3']
        apply = ['settings-apply', '{"pointer_action1": "none", "pointer_action2": "none", "pointer_action3": "none"}']
        self.rc.write_text('bspc config pointer_action1 move\nbspc config pointer_action2 resize_side\n'
                           'bspc config pointer_action3 resize_corner\n')
        helper['settings_main'](apply)
        self.commands.clear()
        state = helper['settings_main'](['settings-reset', *keys])
        self.assertEqual(self.commands[:3], [('config', 'pointer_action1', 'move'),
                                             ('config', 'pointer_action2', 'resize_side'),
                                             ('config', 'pointer_action3', 'resize_corner')])
        self.assertEqual(state['restartNeeded'], [])
        self.assertEqual({key: state['settings'][key]['owner'] for key in keys}, dict.fromkeys(keys, 'user'))
        self.rc.write_text('')
        helper['settings_main'](apply)
        self.commands.clear()
        state = helper['settings_main'](['settings-reset', *keys])
        self.assertEqual(state['restartNeeded'], keys)
        self.assertNotIn(('config', 'pointer_action1', 'move'), self.commands)
        self.assertNotIn('bspc config', (self.home / 'noc-x/bspwm/bspwmrc.sh').read_text())

    def test_install_is_idempotent_keeps_the_mode_and_refuses_unsafe_files(self):
        install = helper['install_bspwmrc']
        self.rc.write_text('#!/bin/sh\nbspc config window_gap 10')
        self.rc.chmod(0o750)
        install(self.rc)
        installed = self.rc.read_text()
        self.assertEqual(installed, '#!/bin/sh\nbspc config window_gap 10\n\n'
                         f'{helper["INSTALL_MARKER"]}\n{helper["INSTALL_LINE"]}\n')
        install(self.rc)
        self.assertEqual(self.rc.read_text(), installed)
        self.assertEqual(self.rc.stat().st_mode & 0o777, 0o750)
        target = self.home / 'dotfiles-bspwmrc'
        target.write_text('#!/bin/sh\n')
        self.rc.unlink()
        self.rc.symlink_to(target)
        with self.assertRaisesRegex(ValueError, 'symbolic link'):
            install(self.rc)
        self.rc.unlink()
        with self.assertRaisesRegex(ValueError, 'No bspwmrc'):
            install(self.rc)
        self.rc.write_text('#!/bin/sh\n')
        os.link(self.rc, self.home / 'second-link')
        with self.assertRaisesRegex(ValueError, 'single link'):
            install(self.rc)
        self.assertEqual(target.read_text(), '#!/bin/sh\n')
        self.assertEqual(self.rc.read_text(), '#!/bin/sh\n')

    def test_rules_escape_colons_remove_only_own_triples_and_cap_effects(self):
        check, triple, commands = helper['check_rule'], helper['rule_triple'], helper['rule_commands']
        rule = check({'class': 'Odd:App', 'name': "it's", 'effects': {'state': 'floating'}})
        self.assertEqual(triple(rule), 'Odd\\:App:*:it\'s')
        path = self.home / 'generated.sh'
        path.write_text(helper['render_generated']({}, [rule]))
        self.assertEqual(helper['read_generated'](path)[1], [rule])
        old = [rule, rule, check({'effects': {'state': 'tiled'}})]
        new = [check({'class': 'Gimp', 'effects': {'state': 'floating'}})]
        removals, _, additions, _ = commands(old, new)
        self.assertEqual(removals, [('rule', '-r', 'Odd\\:App:*:it\'s'), ('rule', '-r', '*:*:*')])
        self.assertNotIn(('rule', '-r', '*'), removals)
        self.assertEqual(additions, [('rule', '-a', 'Gimp:*:*', 'state=floating')])
        with self.assertRaisesRegex(ValueError, '255 bytes'):
            check({'effects': {'monitor': 'm' * 64, 'desktop': 'd' * 64, 'node': 'n' * 64, 'rectangle':
                               '10000x10000+10000+10000', 'state': 'pseudo_tiled', 'layer': 'normal'}})
        for bad in ({'effects': {}}, {'effects': {'state': 'bogus'}}, {'class': 'a\\', 'effects': {'state': 'tiled'}},
                    {'effects': {'desktop': 'two words'}}):
            with self.subTest(rule=bad), self.assertRaises(ValueError):
                check(bad)

    def test_apply_adds_back_bspwmrc_rules_with_a_removed_triple_first_and_in_order(self):
        check = helper['check_rule']
        self.rc.write_text('\n'.join([
            "bspc rule -a Gimp state=tiled", "bspc rule -a Firefox desktop=^2", "bspc rule -a 'Gimp:*:*' layer=above",
            '  bspc rule -a Gimp sticky=on', 'bspc rule -a "$TERMINAL" state=floating', helper['INSTALL_LINE']]) + '\n')
        path = self.home / 'noc-x/bspwm/bspwmrc.sh'
        path.parent.mkdir(parents=True)
        path.write_text(helper['render_generated']({}, [check({'class': 'Gimp', 'effects': {'state': 'floating'}})]))
        state = helper['settings_main'](['rules-apply', '[{"class": "Gimp", "effects": {"state": "pseudo_tiled"}}]'])
        rules = [command for command in self.commands if command[0] == 'rule']
        self.assertEqual(rules, [
            ('rule', '-r', 'Gimp:*:*'),
            ('rule', '-a', 'Gimp', 'state=tiled'), ('rule', '-a', 'Gimp:*:*', 'layer=above'),
            ('rule', '-a', 'Gimp:*:*', 'state=pseudo_tiled')])
        self.assertIn('Gimp:*:*', state['warning'])
        self.assertIn('next bspwm restart', state['warning'])

    def test_unchanged_one_shot_rules_are_not_added_again(self):
        check, commands = helper['check_rule'], helper['rule_commands']
        once = check({'class': 'kitty', 'oneShot': True, 'effects': {'state': 'floating'}})
        tiled = check({'class': 'Gimp', 'effects': {'state': 'tiled'}})
        removals, _, additions, _ = commands([once, tiled], [once, tiled])
        self.assertEqual(removals, [('rule', '-r', 'Gimp:*:*')])
        self.assertEqual(additions, [('rule', '-a', 'Gimp:*:*', 'state=tiled')])
        edited = check({'class': 'kitty', 'oneShot': True, 'effects': {'state': 'tiled'}})
        removals, _, additions, _ = commands([once, tiled], [edited, tiled])
        self.assertEqual(removals, [('rule', '-r', 'kitty:*:*'), ('rule', '-r', 'Gimp:*:*')])
        self.assertEqual(additions, [('rule', '-a', 'kitty:*:*', '-o', 'state=tiled'),
                                     ('rule', '-a', 'Gimp:*:*', 'state=tiled')])


if __name__ == "__main__":
    unittest.main()
