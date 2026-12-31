#!/usr/bin/env python3
"""Fetch the pinned Linux release, build a driver from it with the runtime, and test the pair.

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
DRIVER = "drivers/net/virtio_net.c"
TARGETS = {
    "x86_64": ["-mno-red-zone", "-mcmodel=small"],
    "aarch64": ["-mgeneral-regs-only", "-mno-outline-atomics"],
}
COMMON = ["-std=gnu11", "-ffreestanding", "-fno-strict-aliasing", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
          "-Wno-missing-field-initializers", "-Wno-sign-compare", "-Wno-pointer-sign"]
# The driver as its own project builds it: signedness and unused results are not its concern.
IMPORTED = ["-Wno-unused-value", "-Wno-maybe-uninitialized", "-Wno-unused-function"]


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
    for name, pin in PIN["files"].items():
        if digest(tree / name) != pin:
            raise ValueError(f"{name} does not match its pin")
    return tree


def compile_all(cc: str, flags: list[str], tree: Path, out: Path) -> list[Path]:
    out.mkdir(parents=True, exist_ok=True)
    # Of Linux's own headers only the BSD-licensed description of the device is visible.
    include = ["-I", ROOT / "include", "-I", ROOT / "exchange", "-I", tree / "include", "-I", tree / "include/uapi"]

    def build(source: Path) -> Path:
        imported = source.is_relative_to(tree)
        target = out / (source.stem + ".o")
        subprocess.run([cc, *COMMON, *(IMPORTED if imported else []), *flags, *include,
                        f'-DKBUILD_MODNAME="{source.stem}"', "-c", source, "-o", target], check=True)
        return target

    with ThreadPoolExecutor(os.cpu_count()) as pool:
        return list(pool.map(build, [*sorted((ROOT / "src").glob("*.c")), tree / DRIVER]))


def manifest(arch: str) -> bytes:
    """What the image needs. The kernel documents the sixteen words in docs/modules/liblinux.md."""
    magic, major, minor, page, network, heap = 0x58454c4c, 1, 3, 4096, 2, 256
    machine, transport, device = {"x86_64": (62, 8, 0x10411af4), "aarch64": (183, 0, 1)}[arch]
    queue_depth, tick, vectors, receive_credit, transmit_credit = 8, 10_000_000, 4, 64, 1
    return struct.pack("<16I", magic, major, minor, machine, page, network, transport, device, heap, queue_depth,
                       tick, vectors, receive_credit, transmit_credit, 0, 0)


def test(args: argparse.Namespace) -> None:
    tree = unpack(args.archives, args.build / "linux")
    out = args.build / ("host-sanitized" if args.sanitize else "host")
    flags = ["-g", "-O1", *(["-fsanitize=address,undefined", "-fno-sanitize-recover=all"] if args.sanitize else [])]
    objects = compile_all(args.cc, [*flags, "-DLL_HOST", "-fno-builtin", "-U_FORTIFY_SOURCE"], tree, out)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", *flags, "-I", ROOT / "exchange",
                    ROOT / "tests/host.c", *objects, "-o", out / "test"], check=True)
    subprocess.run([out / "test"], check=True, timeout=300)


def image(args: argparse.Namespace) -> None:
    """The driver and the runtime as one image that the kernel's domain loader admits."""
    tree = unpack(args.archives, args.build / "linux")
    out = args.build / args.arch
    objects = compile_all(args.prefix + "gcc", ["-O2", "-fno-pic", "-fno-pie", "-fno-stack-protector",
                                               "-fno-asynchronous-unwind-tables", "-ffunction-sections",
                                               "-fdata-sections", *TARGETS[args.arch]], tree, out)
    program = out / f"{Path(DRIVER).stem}.elf"
    link = [args.prefix + "ld", "-static", "--no-undefined", "--gc-sections", "--build-id=none", "-z", "noexecstack",
            "-z", "max-page-size=4096", "-T", ROOT / "exchange/liblinux/program.ld"]
    # The first has the names for a debugger, the second is what the kernel loads.
    subprocess.run([*link, "-o", program.with_suffix(".debug"), *objects], check=True)
    subprocess.run([*link, "-s", "-o", program, *objects], check=True)
    # The kernel reads the manifest first. A distribution puts the package in its boot archive.
    package = program.with_suffix(".okdrv")
    data = manifest(args.arch) + program.read_bytes()
    package.write_bytes(data)
    print(f"liblinux package={args.arch} bytes={len(data)} sha256={hashlib.sha256(data).hexdigest()} file={package}")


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
    args = parser.parse_args()
    args.run(args)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"build: {error}")
