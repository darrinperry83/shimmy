#!/usr/bin/env python3
"""Stage a reviewable kernel/firmware reference bundle locally, without installing."""
import argparse
import json
from pathlib import Path
import shutil
import hashlib
from driver_gate import OUT, digest
from stock_inventory import im4p_object


def main(candidate=None, *, allow_no_bti=False):
    reports = OUT / "driver-check"
    gate = json.loads((reports / "preboot-report.json").read_text())
    if not gate["driver_preboot_gate_passed"]:
        raise ValueError("driver pre-boot gate has not passed")
    if candidate:
        from audit_personality import audit
        audit(candidate)
        build = json.loads((candidate / "build-result.json").read_text())
        if build["bti_enforcement_disabled"] and not allow_no_bti:
            raise ValueError("BTI-disabled physical candidate requires --allow-no-bti")
        link = json.loads((candidate / "collection-result.json").read_text())
        if (link["driver_variant"] != "release" or link["different_stock_driver_uuids"] or
                not link["startup_linked_entry"]["original_apple_helpers_retained"]):
            raise ValueError("physical candidate must retain the stock release drivers and entry helpers")
    else:
        link = gate["collection"]
    kc = Path(link["collection"])
    if digest(kc) != link["sha256"]:
        raise ValueError("linked kernel collection changed after inspection")
    stock = json.loads((reports / "stock-inventory.json").read_text())
    if digest(Path(stock["shared_sep"]["path"])) != stock["shared_sep"]["sha256"]:
        raise ValueError("shared SEP reference changed after inventory")
    for component in stock["active_fud_components"]:
        path = Path(component["active_file"])
        if (digest(path) != component["container_sha256"] or
            hashlib.sha384(im4p_object(path.read_bytes())).hexdigest() != component["manifest_sha384"]):
            raise ValueError(f"firmware changed: {component['component']}")
    boot = Path(stock["boot_objects"])
    sources = [(kc, "kernel.development.t6020.kc")]
    for path in sorted((boot / "usr/standalone/firmware/FUD").glob("*.img4")):
        sources.append((path, f"firmware/FUD/{path.name}"))
    sources += [(boot / "usr/standalone/firmware/devicetree.img4", "firmware/devicetree.img4"),
                (Path(stock["shared_sep"]["path"]), "firmware/shared-sep-firmware.img4")]
    if candidate:
        sources += [(candidate / "build-result.json", "evidence/build-result.json"),
                    (candidate / "collection-result.json", "evidence/collection-result.json"),
                    (OUT / "probe", "smoke/probe"),
                    (OUT / "arch-loader/run-arch", "smoke/run-arch"),
                    (OUT / "arch-loader/ld-linux-aarch64.so.1", "smoke/ld-linux-aarch64.so.1")]
        reference = json.loads((OUT / "arch-loader/package-manifest.json").read_text())
        if digest(sources[-1][0]) != reference["files"]["ld-linux-aarch64.so.1"]:
            raise ValueError("Arch loader changed after reference preparation")
        if build.get("physical_boot_experiment", False):
            bootstrap_path = OUT / "physical-bootstrap/rdxnu-init"
            bootstrap_receipt_path = OUT / "physical-bootstrap/receipt.json"
            bootstrap_receipt = json.loads(bootstrap_receipt_path.read_text())
            if (bootstrap_receipt.get("schema") != 1 or
                    bootstrap_receipt.get("destination") != "/sbin/rdxnu-init" or
                    bootstrap_receipt.get("architecture") != "arm64" or
                    digest(bootstrap_path) != bootstrap_receipt.get("sha256")):
                raise ValueError("physical native init does not match its build receipt")
            sources += [(bootstrap_path, "bootstrap/sbin/rdxnu-init"),
                        (bootstrap_receipt_path, "evidence/physical-bootstrap-receipt.json")]
    bundle_name = link["sha256"][:16]
    if candidate and build.get("physical_boot_experiment", False):
        # A native init or receipt revision changes the boot candidate even
        # when the kernel collection itself has not changed.
        bundle_name += "-boot-" + digest(bootstrap_receipt_path)[:12]
    destination = OUT / "boot-candidates" / bundle_name
    files = []
    # Verify every source before creating the bundle. No policy/ticket files are copied.
    for source, relative in sources:
        if not source.is_file():
            raise ValueError(f"missing candidate input: {source}")
        files.append({"source": str(source), "path": relative,
                      "sha256": digest(source), "size": source.stat().st_size})
    for item in files:
        target = destination / item["path"]
        target.parent.mkdir(parents=True, exist_ok=True)
        if target.exists():
            if digest(target) != item["sha256"]:
                raise ValueError(f"refusing changed candidate file: {target}")
        else:
            shutil.copy2(item["source"], target)
        if digest(target) != item["sha256"]:
            raise ValueError(f"candidate copy verification failed: {target}")
    manifest = {"model": stock["model"], "board": stock["board"], "build": stock["product_build"],
        "kernel_uuid": link["kernel_uuid"], "collection_sha256": link["sha256"],
        "stock_collection_entry_count": link["custom_entry_count"], "files": files,
        "required_probe_boot_argument": "rdxnu_linux_probe=1",
        "retain_stock_runtime_firmware_root": stock["on_demand_firmware_root"],
        "retain_stock_driverkit_and_darwin_services": True,
        "on_demand_firmware_file_count": len(stock["on_demand_firmware_files"]),
        "driverkit_extension_count": len(stock["installed_driverkit_extensions"]),
        "firmware_containers_are_unchanged_stock_references": True,
        "encoded_or_personalized_for_custom_boot": False,
        "bootloader_handoff_proven": False, "installed": False, "booted": False}
    if candidate:
        manifest["configuration"] = "DEVELOPMENT_ARM64_T6020"
        manifest["bti_enforcement_disabled"] = build["bti_enforcement_disabled"]
        manifest["physical_boot_init"] = build.get("physical_boot_experiment", False)
        if manifest["physical_boot_init"]:
            manifest["native_init_sha256"] = bootstrap_receipt["sha256"]
            manifest["native_runtime_closure_verified"] = bootstrap_receipt["runtime_closure_verified"]
        manifest["required_smoke_boot_arguments"] = (["rdxnu_linux_probe=1"]
            if manifest["physical_boot_init"] else
            ["rdxnu_linux_probe=1", "rdxnu_linux_elf=1"])
        if manifest["physical_boot_init"]:
            manifest["physical_arch_boot_ready"] = False
            manifest["physical_arch_boot_blockers"] = [
                "native init and its dynamic runtime are not staged on the test System volume",
                "the case-sensitive Arch root is not created or deployed",
                "the physical kernel handoff and Arch userspace have not been observed",
                "physical console input and full original systemd boot are unqualified",
            ]
    (destination / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    readme = (
        "LOCAL PREFLIGHT BUNDLE: NOT AN INSTALLED OR PERSONALIZED BOOT OBJECT\n\n"
        "Contains the custom full-stock kernel collection and unchanged stock firmware references.\n"
        "The firmware containers retain their original stock personalization; they have not been\n"
        "prepared for a new boot identity. No trust policy, boot ticket, or startup disk was changed.\n"
        "Boot encoding/personalization, the alternate boot target and loader handoff remain work.\n"
        "No runtime hardware or Linux syscall execution is established by this bundle.\n")
    if candidate and manifest["physical_boot_init"]:
        readme += (
            "This kernel selects /sbin/rdxnu-init. Its native program and build receipt are\n"
            "included as offline artifacts; its dynamic runtime is not. The physical Arch root\n"
            "and handoff are also absent. Do not install this as an Arch boot candidate yet.\n")
    else:
        readme += "Keep the matching stock Darwin root, services, DriverKit and runtime firmware trees.\n"
    (destination / "README.txt").write_text(readme)
    if candidate:
        if manifest["physical_boot_init"]:
            smoke = (
                "This collection cannot boot Arch until its native init, runtime, root and handoff are staged.\n"
                f"After an authorized physical boot, require kernel UUID {manifest['kernel_uuid']} "
                "and kern.hv_vmm_present=0 in captured evidence.\n"
                "Capture RDXNU_INIT ENTRY, HANDOFF_OK, APFS_UUID_OK, APFS_MOUNTED, "
                "ARCH_ROOT_VERIFIED, ARCH_ELF_COMMAND_PASS and SYSTEMD_SPAWNED, then "
                "verify a real Arch login and command.\n"
                "A spawn log alone does not prove a usable Arch boot or full init.\n")
        else:
            smoke = (
                f"After booting the isolated {manifest['build']} system, record uname -v, sw_vers, and "
                "sysctl kern.uuid kern.hv_vmm_present.\n"
                f"Require {manifest['configuration']}, kernel UUID {manifest['kernel_uuid']}, and hypervisor value 0.\n"
                "From this bundle, run smoke/probe --expect-kernel, then "
                'smoke/run-arch "$PWD/smoke/ld-linux-aarch64.so.1" --help.\n'
                "Require KERNEL_LINUX_ABI_P0_PASS and ARCH_ELF_COMMAND_PASS in the captured log.\n"
                "This checks native boot and original Arch ELF entry. Display, HID and full init need separate tests.\n")
        (destination / "SMOKE.txt").write_text(smoke)
    print(f"CANDIDATE_STAGED: {destination}; {len(files)} copied files verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", type=Path, help="linked T6020 personality build directory")
    parser.add_argument("--allow-no-bti", action="store_true",
                        help="stage an isolated BTI-disabled physical diagnostic candidate")
    args = parser.parse_args()
    if args.allow_no_bti and not args.candidate:
        parser.error("--allow-no-bti requires --candidate")
    main(args.candidate.resolve() if args.candidate else None, allow_no_bti=args.allow_no_bti)
