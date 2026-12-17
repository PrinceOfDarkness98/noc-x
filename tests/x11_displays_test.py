from pathlib import Path
import runpy
import tempfile
import unittest

helper = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'assets/plugins/displays/display.py'))
parse = helper['parse']
layout_args = helper['layout_args']
profile_key = helper['profile_key']
store_profile = helper['store_profile']
validate_state = helper['validate_state']
read_state = helper['read_state']
write_state = helper['write_state']
empty_state = helper['empty_state']
should_apply_hotplug = helper['should_apply_hotplug']
dpi_resource = helper['dpi_resource']
GUARD = helper['HOTPLUG_GUARD_SECONDS']


class DisplaysTest(unittest.TestCase):
    def setUp(self):
        self.outputs = parse("""Screen 0: minimum 8 x 8, current 4520 x 1920, maximum 16384 x 16384
DisplayPort-0 connected primary 3440x1440+0+0 (normal left inverted right x axis y axis) 797mm x 333mm
   3440x1440    165.00*+  100.00   60.00
DP-1 connected 1080x1920+3440+0 left (normal left inverted right x axis y axis)
   1920x1080     60.00*+
HDMI-1 disconnected (normal left inverted right x axis y axis)
DP-2 connected (normal left inverted right x axis y axis)
   1280x720      60.00+
""")

    def test_round_trip(self):
        self.assertEqual(layout_args(self.outputs, self.outputs), [
            '--output', 'DisplayPort-0', '--mode', '3440x1440', '--rate', '165.00',
            '--pos', '0x0', '--rotate', 'normal', '--primary',
            '--output', 'DP-1', '--mode', '1920x1080', '--rate', '60.00',
            '--pos', '3440x0', '--rotate', 'left', '--output', 'DP-2', '--off'])
        self.assertEqual(self.outputs[2]['mode'], '1280x720')

    def test_refuses_invalid_or_stale_layout(self):
        for change in [{'x': -10}, {'y': 2.5}, {'rotation': 'unknown'}, {'rate': '1234'}, {'name': 'DP-3'},
                       {'scale': 0}, {'scale': 8}, {'scale': True}, {'scale': '1.5'}]:
            layout = [dict(self.outputs[0], **change), *self.outputs[1:]]
            with self.subTest(change=change), self.assertRaises(ValueError):
                layout_args(self.outputs, layout)
        with self.assertRaises(ValueError):
            layout_args(self.outputs, [dict(row, enabled=False) for row in self.outputs])
        with self.assertRaises(ValueError):
            layout_args(self.outputs, [dict(row, primary=True) for row in self.outputs])

    def test_restore_matches_connectors_even_if_order_changes(self):
        saved = [{k: v for k, v in row.items() if k != 'modes'} for row in self.outputs]
        current = list(reversed(self.outputs))
        self.assertEqual(layout_args(current, saved), layout_args(current, current))
        for stale in (saved[:-1], [saved[0], saved[0], saved[2]], [None, *saved[1:]]):
            with self.assertRaises(ValueError):
                layout_args(current, stale)

    def test_unrotated_virtual_output(self):
        outputs = parse("screen connected 1280x800+0+0 0mm x 0mm\n   1280x800      0.00*")
        self.assertEqual(outputs[0]['rotation'], 'normal')
        self.assertIn('--noprimary', layout_args(outputs, outputs))


    def test_scale_is_read_from_geometry_and_emitted(self):
        outputs = parse("""Screen 0: minimum 8 x 8, current 5760 x 2160, maximum 16384 x 16384
DP-1 connected primary 5760x3240+0+0 (normal left inverted right x axis y axis) 600mm x 340mm
   3840x2160     60.00*+
HDMI-1 connected 1620x2880+5760+0 left (normal left inverted right x axis y axis)
   1920x1080     60.00*+
""")
        self.assertEqual([o['scale'] for o in outputs], [1.5, 1.5])
        args = layout_args(outputs, outputs)
        self.assertEqual(args[10:12], ['--scale', '1.5x1.5'])
        changed = [dict(outputs[0], scale=1.25), outputs[1]]
        self.assertIn('1.25x1.25', layout_args(outputs, changed))

    def test_scale_only_emitted_when_target_or_current_is_scaled(self):
        unscaled = parse("screen connected primary 1280x800+0+0 0mm x 0mm\n   1280x800      60.00*")
        scaled = parse("screen connected primary 2560x1600+0+0 0mm x 0mm\n   1280x800      60.00*")
        self.assertEqual([unscaled[0]['scale'], scaled[0]['scale']], [1.0, 2.0])
        self.assertNotIn('--scale', layout_args(unscaled, unscaled))
        args = layout_args(unscaled, [dict(unscaled[0], scale=2.0)])
        self.assertEqual(args[args.index('--scale') + 1], '2x2')
        args = layout_args(scaled, [dict(scaled[0], scale=1.0)])
        self.assertEqual(args[args.index('--scale') + 1], '1x1')
        without_unit_scale = helper['without_unit_scale']
        self.assertEqual(without_unit_scale(args), layout_args(unscaled, unscaled))

    def test_dpi_resource(self):
        self.assertEqual(dpi_resource(144), 'Xft.dpi: 144\n')
        for bad in (0, 47, 481, 96.0, True, '96'):
            with self.subTest(dpi=bad), self.assertRaises(ValueError):
                dpi_resource(bad)

    def test_profile_key_ignores_connection_order(self):
        self.assertEqual(profile_key(self.outputs), 'DP-1,DP-2,DisplayPort-0')
        self.assertEqual(profile_key(list(reversed(self.outputs))), profile_key(self.outputs))
        self.assertNotEqual(profile_key(self.outputs[:2]), profile_key(self.outputs))

    def test_state_round_trip_keeps_profiles_dpi_and_names(self):
        state = empty_state()
        key = store_profile(state, self.outputs, ' Desk ')
        state['dpi'] = 120
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'profiles.json'
            self.assertEqual(read_state(path), empty_state())
            write_state(path, state)
            loaded = read_state(path)
        self.assertEqual(loaded, state)
        self.assertEqual(loaded['profiles'][key]['name'], 'Desk')
        self.assertNotIn('modes', loaded['profiles'][key]['outputs'][0])
        saved = loaded['profiles'][key]['outputs']
        self.assertEqual(layout_args(self.outputs, saved), layout_args(self.outputs, self.outputs))
        store_profile(loaded, self.outputs)
        self.assertEqual(loaded['profiles'][key]['name'], 'Desk')

    def test_profile_matching_selects_the_connected_set(self):
        state = empty_state()
        full = store_profile(state, self.outputs, 'All')
        laptop = store_profile(state, self.outputs[:1], 'Single')
        self.assertEqual(state['profiles'][profile_key(list(reversed(self.outputs)))]['name'], 'All')
        self.assertEqual(state['profiles'][profile_key(self.outputs[:1])]['name'], 'Single')
        self.assertNotIn(profile_key(self.outputs[1:]), state['profiles'])
        self.assertNotEqual(full, laptop)

    def test_invalid_state_is_rejected(self):
        good = empty_state()
        store_profile(good, self.outputs, 'Desk')
        key = profile_key(self.outputs)
        bad = [
            [], {'profiles': {}}, {'dpi': 10, 'profiles': {}}, {'dpi': None, 'profiles': [], 'x': 1},
            {'dpi': None, 'profiles': {'wrong-key': good['profiles'][key]}},
            {'dpi': None, 'profiles': {key: {'name': '', 'outputs': good['profiles'][key]['outputs']}}},
        ]
        for state in bad:
            with self.subTest(state=state), self.assertRaises(ValueError):
                validate_state(state)
        self.assertIs(validate_state(good), good)

    def test_hotplug_guard(self):
        args = layout_args(self.outputs, self.outputs)
        self.assertTrue(should_apply_hotplug(None, 'a', args, 100.0))
        last = {'key': 'a', 'args': args, 'time': 100.0}
        self.assertFalse(should_apply_hotplug(last, 'a', args, 100.5))
        self.assertFalse(should_apply_hotplug(last, 'a', args, 100.0 + GUARD - 0.1))
        self.assertTrue(should_apply_hotplug(last, 'a', args, 100.0 + GUARD))
        self.assertTrue(should_apply_hotplug(last, 'b', args, 100.5))
        self.assertTrue(should_apply_hotplug(last, 'a', args[:-1], 100.5))
        self.assertTrue(should_apply_hotplug(last, 'a', args, 99.0))


if __name__ == '__main__':
    unittest.main()
