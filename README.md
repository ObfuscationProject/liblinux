# liblinux

An independent, MIT-licensed implementation of the Linux kernel interfaces that a device
driver calls. It lets [ObfuscationKernel](https://github.com/ObfuscationProject/ObfuscationKernel)
run unmodified Linux drivers in a domain of their own: private page tables, one stack, a
watchdog, and an exchange of messages as the only connection to the kernel.

**State:** four drivers of Linux 6.18.68 compile unchanged for x86_64 and aarch64 and pass the
hosted tests. `virtio_net` and `e1000e` also carry traffic in ObfuscationKernel under QEMU.

| Driver | Device | How it reaches the device |
| --- | --- | --- |
| `drivers/net/virtio_net.c`, package `virtio_net` | virtio network device | The supervisor owns the rings |
| The same file, package `virtio_net_pci` | virtio network device on PCI | The runtime owns the PCI function and the rings |
| `drivers/net/ethernet/intel/e1000e/` | Intel gigabit cards, tested with QEMU's 82574L | The driver programs the PCI function itself |
| `drivers/net/ethernet/intel/igb/` | Intel gigabit cards including 82576, I210 and I350 | The driver programs the PCI function itself. Tested with the hosted 82576 model only |
| `drivers/gpu/drm/virtio/` with Linux's graphics core and `dma-buf` | virtio graphics device on PCI | As `virtio_net_pci`. The kernel does not serve it yet |

The 82576 model exercises one receive queue and one transmit queue, with separate MSI-X
vectors for each queue and for link changes. The test covers QEMU 8.2.2 interrupt masking,
automatic masking on delivery, and MSI and INTx fallback. The model covers the copper port
and advanced descriptors used by the driver. I210, I350 and real cards have not been tried.

| Path | Contents |
| --- | --- |
| `include/ll/` | The interfaces, grouped by subject: execution, threads, memory, packets, network devices, files, buffers, PCI, virtio |
| `include/linux/`, `include/net/` and others | The names under which drivers include them |
| `src/` | The runtime. An image has one bus: `virtio.c` (queues of the supervisor), `pci.c`, or `virtio_pci.c` on top of `pci.c`. It has one service: `netdev.c` or `graphics.c` |
| `exchange/liblinux/` | The kernel's exchange headers, copied from its SDK |
| `tests/` | Models of the supervisor, the device and the peer or the programs that run a driver in a process. `machine.h` is the PCI part of the supervisor, `card_*.h` are the cards. `threads.c`, `tables.c` and `words.c` need no driver |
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
- **A graphics driver serves files.** The supervisor sends each `open`, `ioctl`, `read`, `poll` or
  `mmap` of a program as a request, and a thread of its own answers it. Memory of the program is
  reached by calls that belong to such a request. Buffers are sets of pages that the supervisor
  owns. It maps them into programs itself, so that no page fault comes here.
- **The native desktop is a client of the graphics core.** `screen.c` keeps one buffer in the mode
  that the screen prefers. The supervisor draws into it and says which part is new.
- **Sleeping lets others run.** While one part of the driver waits for two milliseconds or more,
  everything else goes on. When all threads sleep in the middle of some work, another one starts.
- **No pretended success.** A function that the offered features make unreachable ends the
  domain when it is called. `src/refuse.c` lists them all. Checksum and segmentation offload,
  several queues, packet programs, hardware clocks and suspend are not offered.
- **A mistake costs one restart.** The supervisor resets the device and starts the driver again.

## Licences

Everything in this repository is MIT. It was written from the interfaces' documentation and
from what the drivers call, without copying Linux code. Please keep it that way: no Linux
header, function or comment goes in here. The headers of the graphics core belong to that
component: they are pinned files too, and only its sources and `src/screen.c` include them.

Linux files are downloaded for the build and keep their own licences. `virtio_net` is
GPL-2.0-or-later and the four device headers it includes are BSD-3-Clause. `e1000e` and `igb`
are GPL-2.0 only. The graphics core is mostly under MIT terms, with files under GPL-2.0 among
them. An image that contains a driver is distributed under the driver's licence, with its source.
