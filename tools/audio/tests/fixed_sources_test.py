"""fixed_sources.py: the DLTX section rules, the load order from system.ltx and the zone up vector."""
import math
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fixed_sources as fs


class FixedSourcesTest(unittest.TestCase):
    def test_section_rules(self):
        base = '[base]\nidle_sound = a\n[zone]:base\n[quiet]:base\n[gone]:base\n[child]:gone\n'
        mods = ('![quiet]:!base\n![missing]:base\n@[made]:zone\n!![gone]\n[k]\n! idle_sound\n![k]\n'
                'idle_sound = x ; comment\n')
        # an override of a missing section is dropped; a deleted section's child keeps what it inherited
        self.assertEqual(fs.sections_with([base, mods], 'idle_sound'), {'base', 'zone', 'made', 'k', 'child'})
        for refused in (['![zone]\n<idle_sound = a\n'], ['![zone]\nidle_sound = a\n', '![zone]\n!idle_sound\n']):
            with self.assertRaises(ValueError):
                fs.sections_with([base] + refused, 'idle_sound')

    def test_load_order(self):
        files = {n: t.encode() for n, t in {
            'configs\\system.ltx': '#include "items\\base.ltx"\n#include "zones\\*.ltx"\n',  # the mask is matched below zones\\
            'configs\\items\\base.ltx': '#include "w_*.ltx"\n', 'configs\\mod_base_x.ltx': '',
            'configs\\items\\w_b.ltx': '', 'configs\\items\\w_a\\deep.ltx': '',  # '*' spans folders
            'configs\\zones\\a.ltx': '',
            'configs\\mod_system_z.ltx': '#include "extra.ltx"\n', 'configs\\extra.ltx': '',
            'configs\\system_more.ltx': '', 'configs\\mod_system_more_y.ltx': '',  # meant for system_more.ltx
            'configs\\mod_system_more_.ltx': ''}.items()}  # too short for system_more.ltx: the root's
        self.assertEqual(fs.loaded_ltx(files), ['configs\\system.ltx', 'configs\\items\\base.ltx',
                                               'configs\\items\\w_a\\deep.ltx', 'configs\\items\\w_b.ltx',
                                               'configs\\mod_system_more_.ltx', 'configs\\mod_system_z.ltx',
                                               'configs\\extra.ltx'])

    def test_zone_up(self):
        self.assertEqual(fs.zone_up((0, 0, 0)), (0, 1, 0))
        x, y, z = fs.zone_up((math.pi / 2, 0, 0))  # pitched 90 degrees: Fmatrix::setXYZ's j turns to -z
        self.assertAlmostEqual(y, 0)
        self.assertAlmostEqual(z, -1)


if __name__ == '__main__':
    unittest.main()
