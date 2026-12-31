# liblinux

An independent, MIT-licensed implementation of the Linux kernel interfaces that a device
driver calls. It lets [ObfuscationKernel](https://github.com/ObfuscationProject/ObfuscationKernel)
run unmodified Linux drivers in a domain of their own: private page tables, one stack, a
watchdog, and an exchange of messages as the only connection to the kernel.

**State:** the first driver, `drivers/net/virtio_net.c` of Linux 6.18.68, compiles unchanged for
x86_64 and aarch64. It carries traffic in the hosted tests and in ObfuscationKernel under QEMU,
where it answers the echo requests of a test peer on both machines. Real network cards have
not been tried.

| Path | Contents |
| --- | --- |
| `include/ll/` | The interfaces, grouped by subject: execution, memory, packets, network devices, virtio |
| `include/linux/`, `include/net/` | The names under which drivers include them |
| `src/` | The runtime |
| `exchange/liblinux/` | The kernel's exchange headers, copied from its SDK |
| `tests/host.c` | A model of the supervisor, the device and the peer that runs the driver in a process |
| `linux.json` | The pinned Linux release and the files taken from it |

## Build and test

You need Python 3.11, GCC and about 150 MB for the Linux release, which the script downloads
once and checks.

```sh
python3 scripts/build.py test
python3 scripts/build.py image --arch x86_64 --prefix /opt/tc/x86_64-elf/bin/x86_64-elf-
```

The second command writes a driver package, `build/x86_64/virtio_net.okdrv`: a manifest of
64 bytes and the image. ObfuscationOS puts it in its boot archive with
`--linux_network_driver=FILE`, and a kernel built with `--liblinux=y` runs it from there.
Package and kernel must be built with the same version of the headers in `exchange/`.

## How it works

- **One worker.** Interrupt handlers, polls, timers and work run one after another. A lock is
  never contended. Finding one taken is a mistake and ends the domain.
- **The supervisor owns the device.** It programs the rings and lends pages. The driver's
  queues are kept in memory, and buffers are copied to and from the lent pages.
- **No pretended success.** A function that the offered features make unreachable ends the
  domain when it is called. `src/refuse.c` lists them all. Checksum and segmentation offload,
  several queues, packet programs and suspend are not offered.
- **A mistake costs one restart.** The supervisor resets the device and starts the driver again.

## Licences

Everything in this repository is MIT. It was written from the interfaces' documentation and
from what the drivers call, without copying Linux code. Please keep it that way: no Linux
header, function or comment goes in here.

Linux files are downloaded for the build and keep their own licences. The network driver is
GPL-2.0-or-later, so an image that contains it is distributed under that licence, with its
source. The four device headers it includes are BSD-3-Clause.
