#!/usr/bin/env python3
"""Target selection for the pinned XNU/KDK compile path."""

from pathlib import Path
import hashlib
import plistlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_kernel as build


class MachineTargetTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        self.xnu = root / "xnu"
        definitions = self.xnu / "makedefs/MakeInc.def"
        definitions.parent.mkdir(parents=True)
        definitions.write_text(
            "SUPPORTED_ARM64_MACHINE_CONFIGS = NONE\n"
            "SUPPORTED_ARM64_MACHINE_CONFIGS = T6020 T6030 VMAPPLE\n")
        self.kdk = root / "KDK.kdk"
        version = self.kdk / "System/Library/CoreServices/SystemVersion.plist"
        version.parent.mkdir(parents=True)
        version.write_bytes(plistlib.dumps({"ProductBuildVersion": build.pinned_build()}))
        self.kernels = self.kdk / "System/Library/Kernels"
        self.support = self.kdk / "System/Library/KernelSupport"
        self.kernels.mkdir()
        self.support.mkdir()

    def add_assets(self, machine):
        (self.kernels / f"kernel.development.{machine.lower()}").touch()
        (self.support / f"lib{machine}.os.DEVELOPMENT.a").touch()

    def test_accepts_other_machine_only_with_matching_xnu_and_kdk(self):
        self.add_assets("T6030")
        kernel, archive = build.validate_machine_assets(self.kdk, "T6030", self.xnu)
        self.assertEqual(kernel.name, "kernel.development.t6030")
        self.assertEqual(archive.name, "libT6030.os.DEVELOPMENT.a")

    def test_rejects_machine_absent_from_pinned_xnu(self):
        self.add_assets("T8142")
        with self.assertRaisesRegex(ValueError, "not an ARM64 machine"):
            build.validate_machine_assets(self.kdk, "T8142", self.xnu)

    def test_rejects_missing_kdk_support_archive(self):
        (self.kernels / "kernel.development.t6030").touch()
        with self.assertRaisesRegex(ValueError, "lacks T6030 DEVELOPMENT assets"):
            build.validate_machine_assets(self.kdk, "T6030", self.xnu)

    def test_rejects_wrong_kdk_build(self):
        self.add_assets("T6030")
        version = self.kdk / "System/Library/CoreServices/SystemVersion.plist"
        version.write_bytes(plistlib.dumps({"ProductBuildVersion": "wrong"}))
        with self.assertRaisesRegex(ValueError, "does not match pinned macOS build"):
            build.validate_machine_assets(self.kdk, "T6030", self.xnu)

    def test_isolates_new_machine_outputs_without_moving_legacy_receipts(self):
        with mock.patch.object(build, "OUT", Path("/tmp/pinned-xnu-test-out")):
            self.assertEqual(build.artifact_root("T6020"), build.OUT)
            self.assertEqual(build.artifact_root("VMAPPLE"), build.OUT / "vmapple")
            self.assertEqual(build.artifact_root("T6030"), build.OUT / "t6030")

    def test_kdk_digest_works_with_system_python(self):
        sample = Path(self.temp.name) / "large-enough-digest-input"
        sample.write_bytes(b"KDK" * 1024)
        self.assertEqual(build.sha256_file(sample),
                         hashlib.sha256(sample.read_bytes()).hexdigest())


if __name__ == "__main__":
    unittest.main()
