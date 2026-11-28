#!/usr/bin/env python3
"""Stage a reviewable kernel/firmware reference bundle locally, without installing."""
import argparse
import json
from pathlib import Path
import shutil
import hashlib
from driver_gate import OUT, digest
from stock_inventory import im4p_object


def main(candidate=None):
    reports = OUT / "driver-check"
    gate = json.loads((reports / "preboot-report.json").read_text())
    if not gate["driver_preboot_gate_passed"]:
        raise ValueError("driver pre-boot gate has not passed")
    if candidate:
        from audit_personality import audit
        audit(candidate)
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
    destination = OUT / "boot-candidates" / link["sha256"][:16]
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
        manifest["bti_enforcement_disabled"] = False
        manifest["required_smoke_boot_arguments"] = ["rdxnu_linux_probe=1", "rdxnu_linux_elf=1"]
    (destination / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    (destination / "README.txt").write_text(
        "LOCAL PREFLIGHT BUNDLE: NOT AN INSTALLED OR PERSONALIZED BOOT OBJECT\n\n"
        "Contains the custom full-stock kernel collection and unchanged stock firmware references.\n"
        "The firmware containers retain their original stock personalization; they have not been\n"
        "prepared for a new boot identity. No trust policy, boot ticket, or startup disk was changed.\n"
        "Keep the matching stock Darwin root, services, DriverKit and runtime firmware trees.\n"
        "Boot encoding/personalization, the alternate boot target and loader handoff remain work.\n"
        "No runtime hardware or Linux syscall execution is established by this bundle.\n")
    if candidate:
        (destination / "SMOKE.txt").write_text(
            f"After booting the isolated {manifest['build']} system, record uname -v, sw_vers, and "
            "sysctl kern.uuid kern.hv_vmm_present.\n"
            f"Require {manifest['configuration']}, kernel UUID {manifest['kernel_uuid']}, and hypervisor value 0.\n"
            "From this bundle, run smoke/probe --expect-kernel, then "
            'smoke/run-arch "$PWD/smoke/ld-linux-aarch64.so.1" --help.\n'
            "Require KERNEL_LINUX_ABI_P0_PASS and ARCH_ELF_COMMAND_PASS in the captured log.\n"
            "This checks native boot and original Arch ELF entry. Display, HID and full init need separate tests.\n")
    print(f"CANDIDATE_STAGED: {destination}; {len(files)} copied files verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", type=Path, help="linked T6020 personality build directory")
    args = parser.parse_args()
    main(args.candidate.resolve() if args.candidate else None)
