"""Compare native-backed network sysfs entries with stock Arch tools."""

import argparse
import json
from pathlib import Path
import socket
import subprocess
import time
import uuid


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("interface")
    parser.add_argument("--coldplug", action="store_true")
    args = parser.parse_args()
    interfaces = Path("/sys/class/net")
    entry = interfaces / args.interface
    assert entry.is_symlink() and entry.name in {item.name for item in interfaces.iterdir()}
    device = entry.resolve(strict=True)
    assert device.name == args.interface and device.is_relative_to("/sys/devices")
    assert (device / "subsystem").resolve(strict=True) == interfaces
    links = json.loads(subprocess.check_output(["ip", "-j", "link", "show"]))
    link, = (link for link in links if link["ifname"] == args.interface)
    index = str(socket.if_nametoindex(args.interface))
    assert (device / "ifindex").read_text().strip() == index == str(link["ifindex"])
    assert (device / "mtu").read_text().strip() == str(link["mtu"])
    assert (device / "address").read_text().strip() == link["address"]
    assert (device / "type").read_text().strip() == "1" and link["link_type"] == "ether"
    assert (device / "operstate").read_text().strip() == link["operstate"].lower()
    assert (device / "carrier").read_text().strip() == str(int("LOWER_UP" in link["flags"]))
    flags = int((device / "flags").read_text(), 16)
    assert bool(flags & 1) == ("UP" in link["flags"])
    path = str(device.relative_to("/sys"))
    expected = {"DEVPATH": "/" + path, "SUBSYSTEM": "net", "INTERFACE": args.interface, "IFINDEX": index}
    properties = dict(line.split("=", 1) for line in subprocess.check_output(
        ["udevadm", "info", "--query=property", f"--path={entry}"], text=True
    ).splitlines())
    assert expected.items() <= properties.items(), properties
    print("RDXNU_NETWORK_SYSFS_PASS", flush=True)

    if not args.coldplug:
        return
    with socket.socket(socket.AF_NETLINK, socket.SOCK_DGRAM, 15) as monitor:
        monitor.bind((0, 1))
        output = subprocess.check_output(
            ["udevadm", "trigger", "--action=add", "--verbose", "--uuid", str(entry)], text=True)
        triggered_device, trigger_id = output.splitlines()
        assert triggered_device == str(device) and str(uuid.UUID(trigger_id)) == trigger_id
        deadline = time.monotonic() + 5
        while True:
            remaining = deadline - time.monotonic()
            assert remaining > 0
            monitor.settimeout(remaining)
            payload, sender = monitor.recvfrom(4096)
            event, *properties = payload.rstrip(b"\0").decode().split("\0")
            if event != f"add@/{path}":
                continue
            assert sender == (0, 1)
            environment = dict(field.split("=", 1) for field in properties)
            assert (expected | {"ACTION": "add"}).items() <= environment.items(), environment
            assert int(environment["SEQNUM"]) > 0
            assert environment["SYNTH_UUID"] == trigger_id
            break
    print("RDXNU_NETWORK_COLDPLUG_PASS", flush=True)


if __name__ == "__main__":
    main()
