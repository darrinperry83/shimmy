#!/usr/bin/env python3
"""Target isolation and pinned-baseline checks for personality compilation."""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_vm_baseline as personality
import startup_archive


class PersonalityTargetTests(unittest.TestCase):
    def test_machine_paths_preserve_legacy_outputs_and_isolate_other_chips(self):
        self.assertEqual(personality.target_paths('VMAPPLE'),
                         (personality.OUT / 'vmapple/baseline',
                          personality.OUT / 'vmapple/kernel-build-result.json'))
        self.assertEqual(personality.target_paths('T6020'),
                         (personality.OUT / 't6020/baseline',
                          personality.OUT / 'kernel-build-result.json'))
        self.assertEqual(personality.target_paths('T6030'),
                         (personality.OUT / 't6030/baseline',
                          personality.OUT / 't6030/kernel-build-result.json'))

    def recipe(self, path, *, machine='T6030', build='25F80'):
        record = {'state': 'built', 'returncode': 0, 'machine': machine,
                  'pinned_build': build,
                  'command': ['make', f'MACHINE_CONFIGS={machine}',
                              'KERNEL_CONFIGS=DEVELOPMENT', 'KDKROOT=/Pinned.kdk']}
        path.write_text(json.dumps(record))
        return record['command']

    def test_physical_recipe_requires_matching_compiled_baseline_and_kdk(self):
        with tempfile.TemporaryDirectory() as temp:
            recipe = Path(temp) / 'kernel-build-result.json'
            command = self.recipe(recipe)
            with (mock.patch.object(personality.build_kernel, 'machine_configs',
                                    return_value=('T6020', 'T6030')),
                  mock.patch.object(personality.build_kernel, 'pinned_build',
                                    return_value='25F80'),
                  mock.patch.object(personality.build_kernel,
                                    'validate_machine_assets') as validate,
                  mock.patch.object(startup_archive, 'SUPPORT', {'T6030': ()})):
                self.assertEqual(personality.target_recipe(
                    'T6030', recipe, physical_boot=True, linux_startup=True,
                    startup_entry_mode='kdk-bridge'), command)
            validate.assert_called_once_with(Path('/Pinned.kdk'), 'T6030',
                                             personality.XNU)

    def test_physical_recipe_rejects_unknown_bridge_and_stock_entry(self):
        with tempfile.TemporaryDirectory() as temp:
            recipe = Path(temp) / 'kernel-build-result.json'
            self.recipe(recipe)
            with (mock.patch.object(personality.build_kernel, 'machine_configs',
                                    return_value=('T6030',)),
                  mock.patch.object(startup_archive, 'SUPPORT', {})):
                with self.assertRaisesRegex(ValueError, 'no pinned KDK entry bridge'):
                    personality.target_recipe('T6030', recipe, physical_boot=True,
                                              linux_startup=True,
                                              startup_entry_mode='kdk-bridge')
                with self.assertRaisesRegex(ValueError, 'requires the audited KDK'):
                    personality.target_recipe('T6030', recipe, physical_boot=True,
                                              linux_startup=True,
                                              startup_entry_mode='stock')

    def test_physical_recipe_rejects_other_machine_or_build_receipt(self):
        with tempfile.TemporaryDirectory() as temp:
            recipe = Path(temp) / 'kernel-build-result.json'
            self.recipe(recipe, machine='T6020')
            with (mock.patch.object(personality.build_kernel, 'machine_configs',
                                    return_value=('T6020', 'T6030')),
                  mock.patch.object(personality.build_kernel, 'pinned_build',
                                    return_value='25F80'),
                  mock.patch.object(startup_archive, 'SUPPORT', {'T6030': ()})):
                with self.assertRaisesRegex(ValueError, 'completed T6030'):
                    personality.target_recipe('T6030', recipe, physical_boot=True,
                                              linux_startup=True,
                                              startup_entry_mode='kdk-bridge')
                self.recipe(recipe, build='25F81')
                with self.assertRaisesRegex(ValueError, 'not bound'):
                    personality.target_recipe('T6030', recipe, physical_boot=True,
                                              linux_startup=True,
                                              startup_entry_mode='kdk-bridge')


if __name__ == '__main__':
    unittest.main()
