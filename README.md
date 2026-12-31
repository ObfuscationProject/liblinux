# liblinux

An independent, MIT-licensed implementation of the Linux kernel interfaces that a device
driver calls. It lets [ObfuscationKernel](https://github.com/ObfuscationProject/ObfuscationKernel)
run unmodified Linux drivers in a domain of their own: private page tables, one stack, a
watchdog, and an exchange of messages as the only connection to the kernel.

**State:** two drivers of Linux 6.18.68 compile unchanged for x86_64 and aarch64 and carry traffic
in the hosted tests and in ObfuscationKernel under QEMU:

| Driver | Device | How it reaches the device |
| --- | --- | --- |
| `drivers/net/virtio_net.c`, package `virtio_net` | virtio network device | The supervisor owns the rings |
| The same file, package `virtio_net_pci` | virtio network device on PCI | The runtime owns the PCI function and the rings |
| `drivers/net/ethernet/intel/e1000e/` | Intel gigabit cards, tested with QEMU's 82574L | The driver programs the PCI function itself |

Real network cards have not been tried.

| Path | Contents |
| --- | --- |
| `include/ll/` | The interfaces, grouped by subject: execution, threads, memory, packets, network devices, PCI, virtio |
| `include/linux/`, `include/net/` and others | The names under which drivers include them |
| `src/` | The runtime. An image has one bus: `virtio.c` (queues of the supervisor), `pci.c`, or `virtio_pci.c` on top of `pci.c` |
| `exchange/liblinux/` | The kernel's exchange headers, copied from its SDK |
| `tests/` | Models of the supervisor, the device and the peer that run a driver in a process. `card_*.h` are the cards for `pci.c`. `threads.c` needs no driver |
| `linux.json` | The pinned Linux release, the drivers and the files taken from it |

## Build and test

You need Python 3.11, GCC and about 150 MB for the Linux release, which the script downloads
once and checks.

```sh
python3 scripts/build.py test
python3 scripts/build.py image --arch x86_64 --prefix /opt/tc/x86_64-elf/bin/x86_64-elf-
```

The second command writes a package for each driver, for example `build/x86_64/e1000e.okdrv`: a
manifest of 64 bytes, for a PCI driver the list of the functions it knows, and the image.
`--driver NAME` builds or tests only one. ObfuscationOS puts a package in its boot archive with
`--linux_network_driver=FILE`, and a kernel built with `--liblinux=y` runs it from there.
Package and kernel must be built with the same version of the headers in `exchange/`.

## How it works

- **One worker, several threads.** Interrupt handlers, polls and timers run one after another.
  Work runs on threads with stacks of their own, which change only where one sleeps. A mutex may
  be held by a sleeper, and others wait. A spinlock found taken is a mistake and ends the domain.
- **A virtio device can stay with the supervisor.** It programs the rings and lends pages. The
  driver's queues are kept in memory, and buffers are copied to and from the lent pages.
- **Or the runtime drives it over PCI.** `virtio_pci.c` finds the registers, chooses the features
  and keeps split queues, with a vector for each queue or the shared line. It is written from the
  Virtio 1.2 specification and serves drivers of other virtio devices as well.
- **A PCI function belongs to the driver.** The supervisor maps its registers, gives memory
  whose bus addresses it publishes, and keeps the configuration header, the interrupt routing
  and the reset. Without an IOMMU nothing stops a wrong bus address, so such a driver needs the
  same trust as the kernel.
- **Sleeping lets others run.** While one part of the driver waits for two milliseconds or more,
  everything else goes on. When all threads sleep in the middle of some work, another one starts.
- **No pretended success.** A function that the offered features make unreachable ends the
  domain when it is called. `src/refuse.c` lists them all. Checksum and segmentation offload,
  several queues, packet programs, hardware clocks and suspend are not offered.
- **A mistake costs one restart.** The supervisor resets the device and starts the driver again.

## Licences

Everything in this repository is MIT. It was written from the interfaces' documentation and
from what the drivers call, without copying Linux code. Please keep it that way: no Linux
header, function or comment goes in here.

Linux files are downloaded for the build and keep their own licences. `virtio_net` is
GPL-2.0-or-later and the four device headers it includes are BSD-3-Clause. `e1000e` is GPL-2.0
only. An image that contains a driver is distributed under the driver's licence, with its source.
