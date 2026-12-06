#!/usr/bin/env python3
"""Target-binding checks for the read-only Mac kernel build entry point."""

import hashlib
import json
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_for_mac as build


UUID = '24CFFB64-4032-38AF-AD6A-48C74B5137BD'
VERSION = ('Darwin Kernel Version 25.5.0: test; '
           'root:xnu-12377.121.6~2/RELEASE_ARM64_T6020')


def host():
    return dict(model='Mac14,5', board='j414cap', build='25F80',
                machine='T6020', stock_kernel_uuid=UUID,
                xnu_version='xnu-12377.121.6', kernel_version=VERSION)


class HostTargetTests(unittest.TestCase):
    def test_detect_host_requires_kernel_and_device_tree_to_agree(self):
        answers = {
            ('/usr/bin/uname', '-m'): 'arm64',
            ('/usr/sbin/sysctl', '-n', 'kern.hv_vmm_present'): '0',
            ('/usr/sbin/sysctl', '-n', 'hw.model'): 'Mac14,5',
            ('/usr/bin/sw_vers', '-buildVersion'): '25F80',
            ('/usr/bin/uname', '-v'): VERSION,
            ('/usr/sbin/sysctl', '-n', 'kern.uuid'): UUID,
        }

        def entry(*args):
            if 'arm-io' in args:
                return {'compatible': b'arm-io,t6020\0'}
            return {'compatible': b'J414cAP\0Mac14,5\0AppleARM\0'}

        with (mock.patch.object(build, 'command', side_effect=lambda *args: answers[args]),
              mock.patch.object(build, 'one_property_entry', side_effect=entry)):
            self.assertEqual(build.detect_host(), host())
            older_answers = answers.copy()
            older_answers[('/usr/sbin/sysctl', '-n', 'hw.model')] = 'MacBookPro17,1'
            with (mock.patch.object(build, 'command',
                                    side_effect=lambda *args: older_answers[args]),
                  mock.patch.object(build, 'one_property_entry',
                                    side_effect=lambda *args: (
                                        {'compatible': b'arm-io,t6020\0'} if 'arm-io' in args
                                        else {'compatible': b'J414cAP\0MacBookPro17,1\0'}))):
                self.assertEqual(build.detect_host()['model'], 'MacBookPro17,1')
            with mock.patch.object(build, 'one_property_entry',
                                   side_effect=lambda *args: (
                                       {'compatible': b'arm-io,t6030\0'} if 'arm-io' in args
                                       else entry(*args))):
                with self.assertRaisesRegex(ValueError, 'disagree'):
                    build.detect_host()

    def test_pinned_host_rejects_different_macos_build(self):
        config, pinned_build, sdk, _ = build.pinned_inputs()
        altered = dict(host(), build='25F81')
        with mock.patch.object(build, 'command') as command:
            with self.assertRaisesRegex(ValueError, 'differs from pinned'):
                build.pinned_host(altered, config, pinned_build, sdk)
            command.assert_not_called()

    def test_source_machine_uses_physical_xnu_config_declaration(self):
        config, _, _, _ = build.pinned_inputs()
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / 'xnu'
            (source / 'makedefs').mkdir(parents=True)
            (source / 'makedefs/MakeInc.def').write_text(
                'SUPPORTED_ARM64_MACHINE_CONFIGS = NONE\n'
                'SUPPORTED_ARM64_MACHINE_CONFIGS = T6000 T6020 T6030 VMAPPLE\n')
            with (mock.patch.object(build, 'SOURCE', source),
                  mock.patch.object(build, 'command',
                                    return_value=config['sources']['xnu'][1])):
                self.assertEqual(build.source_status('T6030', config)['state'], 'verified')
                with self.assertRaisesRegex(ValueError, 'does not support'):
                    build.source_status('T8142', config)

    def test_kdk_requires_running_stock_kernel_uuid(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            kdk = out / 'Pinned.kdk'
            (kdk / 'System/Library/CoreServices').mkdir(parents=True)
            (kdk / 'System/Library/Kernels').mkdir(parents=True)
            (kdk / 'System/Library/KernelSupport').mkdir(parents=True)
            (kdk / 'System/Library/CoreServices/SystemVersion.plist').write_bytes(
                plistlib.dumps({'ProductBuildVersion': '25F80'}))
            for name in ('kernel.release.t6020', 'kernel.development.t6020'):
                (kdk / 'System/Library/Kernels' / name).write_bytes(name.encode())
            (kdk / 'System/Library/KernelSupport/libT6020.os.DEVELOPMENT.a').write_bytes(b'archive')
            with (mock.patch.object(build, 'OUT', out),
                  mock.patch.object(build, 'command',
                                    return_value='UUID: ' + UUID + ' (arm64e) /Pinned.kdk')):
                result = build.kdk_status(host(), '25F80', 'Pinned.kdk', require_local=True)
                self.assertEqual(result['state'], 'verified')
                self.assertEqual(result['stock_kernel_uuid'], UUID)
            with (mock.patch.object(build, 'OUT', out),
                  mock.patch.object(build, 'command',
                                    return_value='UUID: 00000000-0000-0000-0000-000000000000 (arm64e)')):
                with self.assertRaisesRegex(ValueError, 'UUID differs'):
                    build.kdk_status(host(), '25F80', 'Pinned.kdk', require_local=True)

    def test_build_writes_target_bound_receipt_without_install_action(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            machine = 'T6030'
            target = dict(host(), machine=machine)
            source = {'state': 'verified', 'commit': 'abc', 'path': str(out / 'xnu')}
            kdk = {'state': 'verified', 'path': str(out / 'Pinned.kdk')}
            plan = {'target': target, 'pinned_release': 'macOS 26.5.1 (25F80)',
                    'sdk_version': '26.5', 'source': source, 'kdk': kdk,
                    'prepare_required': False}
            artifact = (out / 'xnu/BUILD/obj/DEVELOPMENT_ARM64_T6030/'
                        'kernel.development.t6030')
            artifact.parent.mkdir(parents=True)
            artifact.write_bytes(b'compiled kernel')
            sha = hashlib.sha256(artifact.read_bytes()).hexdigest()
            report = out / 't6030/kernel-build-result.json'
            report.parent.mkdir(parents=True)
            report.write_text(json.dumps({'state': 'built', 'returncode': 0,
                'machine': machine, 'pinned_build': '25F80',
                'artifact': {'kernel': str(artifact), 'sha256': sha,
                             'uuid': 'AABBCCDD-0000-0000-0000-000000000000',
                             'architecture': 'arm64e'}}))
            with (mock.patch.object(build, 'OUT', out),
                  mock.patch.object(build, 'inspect', side_effect=[plan, plan, plan]),
                  mock.patch.object(build.subprocess, 'run') as run):
                result = build.build()
            self.assertEqual(result['target']['model'], 'Mac14,5')
            self.assertEqual(result['target']['machine'], 'T6030')
            self.assertFalse(result['kernel_collection_linked'])
            self.assertFalse(result['boot_qualified'])
            self.assertEqual(result['kernel']['sha256'], sha)
            self.assertEqual(run.call_count, 2)
            self.assertEqual([call.args[0][2:4] for call in run.call_args_list],
                             [['--prepare', '--machine'], ['--build', '--machine']])
            self.assertIn('T6030', run.call_args_list[0].args[0])
            saved = json.loads(Path(result['receipt']).read_text())
            self.assertEqual(saved['kernel']['sha256'], sha)

    def test_linux_personality_receipt_requires_verified_machine_artifact(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            target = dict(host(), machine='T6030')
            plan = dict(target=target, pinned_release='macOS 26.5.1 (25F80)',
                        sdk_version='26.5', source={'state': 'verified'},
                        kdk={'state': 'verified'})
            kernel = (out / 't6030/baseline-physical-boot/obj/DEVELOPMENT_ARM64_T6030/'
                      'kernel.development.t6030')
            kernel.parent.mkdir(parents=True)
            kernel.write_bytes(b'full personality')
            sha = hashlib.sha256(kernel.read_bytes()).hexdigest()
            uid = 'AABBCCDD-0000-0000-0000-000000000000'
            report = dict(state='built', returncode=0, machine='T6030',
                          source_restored=True, physical_boot_experiment=True,
                          linux_mounts_experiment=True, bti_enforcement_disabled=True,
                          kernel=str(kernel), kernel_sha256=sha,
                          uuid_output='UUID: ' + uid + ' (arm64e) ' + str(kernel))
            (kernel.parents[2] / 'build-result.json').write_text(json.dumps(report))
            completed = subprocess.CompletedProcess([], 0, stdout=json.dumps(report))
            with (mock.patch.object(build, 'OUT', out),
                  mock.patch.object(build, 'inspect_linux_personality',
                                    side_effect=[plan, plan]),
                  mock.patch.object(build, 'build', return_value={'target': target}),
                  mock.patch.object(build.subprocess, 'run', return_value=completed) as run):
                result = build.build_linux_personality()
            self.assertEqual(result['profile'], 'linux-personality')
            self.assertEqual(result['kernel']['sha256'], sha)
            self.assertFalse(result['boot_qualified'])
            self.assertFalse(result['kernel_collection_linked'])
            self.assertEqual(result['target'], target)
            self.assertEqual(run.call_count, 1)
            self.assertEqual(json.loads(Path(result['receipt']).read_text())['kernel']['uuid'], uid)


if __name__ == '__main__':
    unittest.main()
