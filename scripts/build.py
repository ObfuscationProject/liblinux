#!/usr/bin/env python3
"""Fetch the pinned Linux release, build its drivers with the runtime, and test the pairs.

The Linux files stay below the build directory. None of them is changed or belongs to this repository.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
PIN = json.loads((ROOT / "linux.json").read_bytes())
# Which files of the runtime are only for some services and buses.
SERVICES = {
    "net": {"netdev.c", "skb.c", "refuse.c"},
    "graphics": {"graphics.c", "screen.c", "file.c", "buffer.c", "model.c", "component.c"},
}
BUSES = {
    "virtio": {"virtio.c", "virtio_device.c"},
    "pci": {"pci.c"},
    "virtio_pci": {"pci.c", "virtio_pci.c", "virtio_device.c"},
}
TARGETS = {
    "x86_64": ["-mno-red-zone", "-mcmodel=small"],
    "aarch64": ["-mgeneral-regs-only", "-mno-outline-atomics"],
}
COMMON = ["-std=gnu11", "-ffreestanding", "-fno-strict-aliasing", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
          "-Wno-missing-field-initializers", "-Wno-sign-compare", "-Wno-pointer-sign",
          # A waiter on the stack leaves its list before the function returns, which GCC cannot see.
          "-Wno-dangling-pointer"]
# The driver as its own project builds it: signedness and unused results are not its concern.
IMPORTED = ["-Wno-unused-value", "-Wno-maybe-uninitialized", "-Wno-unused-function",
            "-Wno-type-limits", "-Wno-empty-body", "-Wno-stringop-overflow"]


def digest(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fetch(archives: Path) -> Path:
    """The pinned release archive, downloaded once."""
    path = archives / PIN["url"].rsplit("/", 1)[1]
    if not path.exists():
        archives.mkdir(parents=True, exist_ok=True)
        partial = path.with_name(path.name + ".part")
        with urllib.request.urlopen(PIN["url"], timeout=60) as source, partial.open("wb") as target:
            while block := source.read(1 << 20):
                target.write(block)
        partial.replace(path)
    if digest(path) != PIN["sha256"]:
        raise ValueError(f"{path} does not match its pin")
    return path


def pinned(tree: Path) -> bool:
    return all((tree / name).is_file() and digest(tree / name) == pin for name, pin in PIN["files"].items())


def unpack(archives: Path, tree: Path) -> Path:
    """Only the listed files, each checked against its own pin."""
    missing = [name for name, pin in PIN["files"].items() if not (tree / name).is_file() or digest(tree / name) != pin]
    if missing:
        prefix = f"linux-{PIN['version']}/"
        wanted = {prefix + name for name in missing}
        with tarfile.open(fetch(archives)) as archive:
            for member in archive:
                if member.name in wanted:
                    if not member.isreg():
                        raise ValueError(f"{member.name} is not a file")
                    target = tree / member.name.removeprefix(prefix)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(archive.extractfile(member).read())
                    wanted.remove(member.name)
                    if not wanted:
                        break
    if not pinned(tree):
        raise ValueError("a Linux file does not match its pin")
    return tree


def sources(driver: str, tree: Path) -> list[Path]:
    """The runtime with the bus of this driver, and the files of the driver."""
    about = PIN["drivers"][driver]
    service = about.get("service", "net")
    used = SERVICES[service] | BUSES[about["bus"]] | ({"net_pci.c"} if service == "net" and about["bus"] != "virtio" else set())
    unused = set().union({"net_pci.c"}, *SERVICES.values(), *BUSES.values()) - used
    parts = tuple(about["files"]) if isinstance(about["files"], list) else about["files"]
    return [*(path for path in sorted((ROOT / "src").glob("*.c")) if path.name not in unused),
            *(tree / name for name in PIN["files"] if name.startswith(parts) and name.endswith(".c"))]


def compile_all(cc: str, flags: list[str], driver: str, tree: Path, out: Path) -> list[Path]:
    out.mkdir(parents=True, exist_ok=True)
    # Of Linux's own headers only the BSD-licensed description of the device is visible.
    include = ["-I", ROOT / "include", "-I", ROOT / "exchange", "-I", tree / "include", "-I", tree / "include/uapi"]

    defines = [f"-D{name}=1" for name in PIN["drivers"][driver].get("defines", [])]

    def build(source: Path) -> Path:
        imported = source.is_relative_to(tree)
        target = out / (("driver-" if imported else "") + source.stem + ".o")
        subprocess.run([cc, *COMMON, *(IMPORTED if imported else []), *flags, *include,
 *defines, f'-DKBUILD_MODNAME="{driver}"', "-c", source, "-o", target], check=True)
        return target

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        return list(pool.map(build, sources(driver, tree)))


def symbol(program: Path, name: str) -> bytes:
    """The bytes of an object in a 64-bit little-endian ELF file with names."""
    data = program.read_bytes()
    table, size, count = struct.unpack_from("<Q", data, 40)[0], *struct.unpack_from("<HH", data, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, table + i * size) for i in range(count)]
    for section in sections:
        if section[1] != 2:
            continue
        names = sections[section[6]][4]
        for at in range(section[4], section[4] + section[5], 24):
            text, _, _, home, value, length = struct.unpack_from("<IBBHQQ", data, at)
            if data[names + text:data.index(0, names + text)].decode() == name and 0 < home < count:
                start = sections[home][4] + value - sections[home][3]
                return data[start:start + length]
    raise ValueError(f"{program} has no {name}")


def matches(program: Path, bus: str) -> list[bytes]:
    """Every function that the driver names in its table, as the package lists them for the kernel."""
    found, any_id = [], 0xffffffff
    if bus == "virtio_pci":
        # struct virtio_device_id: a device type, which a modern PCI function has in its own number.
        table = [entry for entry in struct.iter_unpack("<II", symbol(program, "ll_table_virtio")) if entry[0]]
        if any(vendor != any_id for _, vendor in table):
            raise ValueError("a virtio driver for one vendor")
        return [struct.pack("<4I", 0x1af4 | 0x1040 + device << 16, any_id, 0, 0) for device, _ in table]
    table = symbol(program, "ll_table_pci")
    # struct pci_device_id of include/ll/pci.h
    for vendor, device, subvendor, subdevice, code, mask in struct.iter_unpack("<6I16x", table):
        if not (vendor or device or subvendor or mask):
            break
        if any_id in (vendor, device) or (subvendor == any_id) != (subdevice == any_id):
            raise ValueError("the exchange has no wildcard for half of an identity")
        subsystem = any_id if subvendor == any_id else subvendor | subdevice << 16
        found.append(struct.pack("<4I", vendor | device << 16, subsystem, code, mask))
    if not 0 < len(found) <= 256:
        raise ValueError(f"{program} names {len(found)} functions")
    return found


def manifest(arch: str, bus: str, service: str, program: Path) -> bytes:
    """What the image needs. The kernel documents the sixteen words in docs/modules/liblinux.md."""
    magic, major, page, queue_depth, tick, vectors, transmit_credit = 0x58454c4c, 1, 4096, 8, 10_000_000, 4, 1
    machine, virtio, device = {"x86_64": (62, 8, 0x10411af4), "aarch64": (183, 0, 1)}[arch]
    if bus == "virtio":
        minor, services, heap, receive_credit = 3, 2, 256, 64
        return struct.pack("<16I", magic, major, minor, machine, page, services, virtio, device, heap, queue_depth,
                           tick, vectors, receive_credit, transmit_credit, 0, 0)
    # A PCI function: heap in pages, image limit in pages.
    found = matches(program, bus)
    minor, services, run, heap, image_pages = 4, 4 | 8, 65536, 1024, 256
    if service == "graphics":
        minor, services, heap = 5, 4 | 16, 2048
    return struct.pack("<16I", magic, major, minor, machine, page, services, len(found), run, heap, 0, tick, vectors,
                       image_pages, 1, 0, 0) + b"".join(found)


def host(args: argparse.Namespace, name: str) -> tuple[Path, list[str]]:
    """Where a hosted test is built, and how."""
    return (args.build / ("host-sanitized" if args.sanitize else "host") / name,
            ["-g", "-O1", *(["-fsanitize=address,undefined", "-fno-sanitize-recover=all"] if args.sanitize else [])])


# Tests of a part of the runtime without a driver, and the files that they need.
PARTS = {
    "threads": ("exec", "thread", "lock", "memory", "text", "time"),
    "tables": ("list", "tree", "idr", "memory", "text"),
    "words": ("text", "string", "memory"),
}


def test_part(args: argparse.Namespace, name: str) -> None:
    out, flags = host(args, name)
    out.mkdir(parents=True, exist_ok=True)
    files = [ROOT / "src" / f"{part}.c" for part in PARTS[name]]
    subprocess.run([args.cc, *COMMON, *flags, "-DLL_HOST", "-fno-builtin", "-U_FORTIFY_SOURCE", "-I", ROOT / "include",
                    "-I", ROOT / "exchange", "-I", ROOT / "src", *files, ROOT / "tests" / f"{name}.c", "-o", out / "test"],
                   check=True)
    subprocess.run([out / "test"], check=True, timeout=60)


def test(args: argparse.Namespace) -> None:
    if args.driver is None:
        for name in PARTS:
            test_part(args, name)
    tree = unpack(args.archives, args.build / "linux")
    for driver, about in PIN["drivers"].items():
        if args.driver not in (None, driver):
            continue
        out, flags = host(args, driver)
        objects = compile_all(args.cc, [*flags, "-DLL_HOST", "-fno-builtin", "-U_FORTIFY_SOURCE"], driver, tree, out)
        graphics = about.get("service") == "graphics"
        model = "graphics" if graphics else "virtio" if about["bus"] == "virtio" else "pci"
        # The programs of a test use the published interface of the driver.
        wire = ["-I", tree / "include/uapi", "-pthread"] if graphics else []
        card = [f'-DCARD="card_{about["card"]}.h"'] if "card" in about else []
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", *flags, *card, *wire, "-I", ROOT / "exchange",
                        ROOT / "tests" / f"{model}.c", *objects, "-o", out / "test"], check=True)
        subprocess.run([out / "test"], check=True, timeout=300)


def image(args: argparse.Namespace) -> None:
    """Each driver and the runtime as one image that the kernel's domain loader admits."""
    tree = unpack(args.archives, args.build / "linux")
    for driver, about in PIN["drivers"].items():
        if args.driver not in (None, driver):
            continue
        out = args.build / args.arch / driver
        objects = compile_all(args.prefix + "gcc", ["-O2", "-fno-pic", "-fno-pie", "-fno-stack-protector",
                                                   "-fno-asynchronous-unwind-tables", "-ffunction-sections",
                                                   "-fdata-sections", *TARGETS[args.arch]], driver, tree, out)
        program = args.build / args.arch / f"{driver}.elf"
        named = program.with_suffix(".debug")
        link = [args.prefix + "ld", "-static", "--no-undefined", "--gc-sections", "--build-id=none", "-z",
                "noexecstack", "-z", "max-page-size=4096", "-T", ROOT / "exchange/liblinux/program.ld"]
        # The first has the names for a debugger, the second is what the kernel loads.
        subprocess.run([*link, "-o", named, *objects], check=True)
        subprocess.run([*link, "-s", "-o", program, *objects], check=True)
        # The kernel reads the manifest first. A distribution puts the package in its boot archive.
        package = program.with_suffix(".okdrv")
        data = manifest(args.arch, about["bus"], about.get("service", "net"), named) + program.read_bytes()
        package.write_bytes(data)
        print(f"liblinux package={driver} arch={args.arch} bytes={len(data)} "
              f"sha256={hashlib.sha256(data).hexdigest()} file={package}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build")
    parser.add_argument("--archives", type=Path, default=ROOT / "archives")
    commands = parser.add_subparsers(dest="command", required=True)
    host = commands.add_parser("test", help="run the driver in a process against a model of the supervisor")
    host.add_argument("--cc", default="gcc")
    host.add_argument("--sanitize", action="store_true")
    host.set_defaults(run=test)
    target = commands.add_parser("image", help="compile for a kernel target with a SysToolchain")
    target.add_argument("--arch", choices=sorted(TARGETS), required=True)
    target.add_argument("--prefix", required=True, help="for example /opt/tc/x86_64-elf/bin/x86_64-elf-")
    target.set_defaults(run=image)
    for command in (host, target):
        command.add_argument("--driver", choices=sorted(PIN["drivers"]), help="only this one")
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"build: {error}")
