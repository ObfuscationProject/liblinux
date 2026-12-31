/* SPDX-License-Identifier: MIT */
/*
 * One PCI function that the domain owns: registers, transfers, interrupts and its place in the
 * device model. The kernel keeps the configuration header, power states and the routing of
 * interrupts, so the functions that manage those answer without an effect.
 */
#ifndef LL_PCI_H
#define LL_PCI_H

#include "device.h"
#include "time.h"

/* Registers. Reads and writes happen in program order with accesses to memory. */
#ifdef LL_HOST
u64 ll_host_read(const volatile void *address, unsigned int width);
void ll_host_write(volatile void *address, u64 value, unsigned int width);
#define ll_raw_read(type, address) ((type)ll_host_read(address, sizeof(type)))
#define ll_raw_write(type, value, address) ll_host_write(address, value, sizeof(type))
#else
#define ll_raw_read(type, address) (*(const volatile type *)(address))
#define ll_raw_write(type, value, address) ((void)(*(volatile type *)(address) = (value)))
#endif
#define LL_DEFINE_REGISTER(name, type) \
	static inline type read##name(const volatile void __iomem *address) \
	{ \
		const type value = ll_raw_read(type, address); \
		dma_rmb(); \
		return value; \
	} \
	static inline void write##name(type value, volatile void __iomem *address) \
	{ \
		dma_wmb(); \
		ll_raw_write(type, value, address); \
	}
LL_DEFINE_REGISTER(b, u8)
LL_DEFINE_REGISTER(w, u16)
LL_DEFINE_REGISTER(l, u32)
LL_DEFINE_REGISTER(q, u64)
#define readl_relaxed(address) ll_raw_read(u32, address)
#define writel_relaxed(value, address) ll_raw_write(u32, value, address)

typedef u64 resource_size_t;
void __iomem *ioremap(resource_size_t address, size_t size);
void iounmap(const volatile void __iomem *address);

/* Transfers. The heap is contiguous for the device in runs, whose bus addresses the kernel publishes. */
#define DMA_BIT_MASK(bits) ((bits) == 64 ? ~0ull : (1ull << ((bits) & 63)) - 1)
#define DEFINE_DMA_UNMAP_ADDR(field) dma_addr_t field
#define DEFINE_DMA_UNMAP_LEN(field) u32 field
#define dma_unmap_addr(item, field) ((item)->field)
#define dma_unmap_len(item, field) ((item)->field)
#define dma_unmap_addr_set(item, field, value) ((void)((item)->field = (value)))
#define dma_unmap_len_set(item, field, value) ((void)((item)->field = (value)))

#define DMA_MAPPING_ERROR (~(dma_addr_t)0)
int dma_set_mask_and_coherent(struct device *dev, u64 mask);
void *dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *bus, gfp_t flags);
void dma_free_coherent(struct device *dev, size_t size, void *memory, dma_addr_t bus);
/* Fails for a buffer that crosses the end of a run or lies outside of the heap. */
dma_addr_t dma_map_single(struct device *dev, const void *data, size_t size, enum dma_data_direction direction);
#define dma_map_page(dev, page, offset, size, direction) \
	dma_map_single(dev, (char *)page_address(page) + (offset), size, direction)
#define dma_mapping_error(dev, bus) ((void)(dev), (bus) == DMA_MAPPING_ERROR)
/* Both machines keep their caches and the devices coherent. */
static inline void dma_sync_single_for_cpu(struct device *dev, dma_addr_t bus, size_t size,
					   enum dma_data_direction direction)
{
	(void)dev, (void)bus, (void)size, (void)direction;
	dma_rmb();
}
static inline void dma_sync_single_for_device(struct device *dev, dma_addr_t bus, size_t size,
					      enum dma_data_direction direction)
{
	(void)dev, (void)bus, (void)size, (void)direction;
	dma_wmb();
}
/* Coherent memory needs only ordering. A stronger barrier is safe even when optional. */
#define dma_map_page_attrs(dev, page, offset, size, dir, attrs) \
	((void)(attrs), dma_map_page(dev, page, offset, size, dir))
#define dma_unmap_page_attrs(dev, bus, size, dir, attrs) ((void)(attrs), dma_unmap_page(dev, bus, size, dir))
#define dma_sync_single_range_for_cpu(dev, bus, offset, size, dir) \
	dma_sync_single_for_cpu(dev, (bus) + (offset), size, dir)
#define dma_sync_single_range_for_device(dev, bus, offset, size, dir) \
	dma_sync_single_for_device(dev, (bus) + (offset), size, dir)
#define dma_unmap_single(dev, bus, size, direction) dma_sync_single_for_cpu(dev, bus, size, direction)
#define dma_unmap_page(dev, bus, size, direction) dma_sync_single_for_cpu(dev, bus, size, direction)

/* Interrupts. A handler runs from the worker's loop or while the worker sleeps. */
typedef enum {
	IRQ_NONE,
	IRQ_HANDLED,
} irqreturn_t;
typedef irqreturn_t (*irq_handler_t)(int irq, void *data);
#define IRQF_SHARED BIT(7)
#define IRQF_PROBE_SHARED BIT(8)
int request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags, const char *name, void *data);
const void *free_irq(unsigned int irq, void *data);
void disable_irq(unsigned int irq);
void enable_irq(unsigned int irq);
#define disable_irq_nosync(irq) disable_irq(irq)
/* No handler can be running in the middle of other code. */
#define disable_hardirq(irq) (disable_irq(irq), true)
#define synchronize_irq(irq) ((void)(irq))

struct pci_device_id {
	u32 vendor, device, subvendor, subdevice, class, class_mask;
	unsigned long driver_data;
	u32 override_only;
};
#define PCI_ANY_ID (~0u)
#define PCI_VENDOR_ID_DELL 0x1028
#define PCI_VENDOR_ID_HP 0x103c
#define PCI_VENDOR_ID_INTEL 0x8086
#define PCI_VENDOR_ID_REDHAT_QUMRANET 0x1af4
#define PCI_VENDOR_ID_LOONGSON 0x0014
#define PCI_CLASS_DISPLAY_VGA 0x0300
#define PCI_CLASS_DISPLAY_OTHER 0x0380
#define PCI_DEVICE(vend, dev) \
	.vendor = (vend), .device = (dev), .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID
#define PCI_VDEVICE(vend, dev) PCI_DEVICE(PCI_VENDOR_ID_##vend, dev), .class = 0, .class_mask = 0

#define PCI_VENDOR_ID 0x00
#define PCI_DEVICE_ID 0x02
#define PCI_COMMAND 0x04
#define PCI_COMMAND_IO 0x1
#define PCI_COMMAND_MEMORY 0x2
#define PCI_COMMAND_MASTER 0x4
#define PCI_COMMAND_SERR 0x100
#define PCI_STATUS 0x06
#define PCI_STATUS_CAP_LIST 0x10
#define PCI_REVISION_ID 0x08
#define PCI_CLASS_REVISION 0x08
#define PCI_SUBSYSTEM_VENDOR_ID 0x2c
#define PCI_CAPABILITY_LIST 0x34
#define PCI_CAP_ID_PM 0x01
#define PCI_CAP_ID_MSI 0x05
#define PCI_CAP_ID_EXP 0x10
#define PCI_CAP_ID_MSIX 0x11
#define PCI_EXP_DEVCAP 4
#define PCI_EXP_DEVCTL 8
#define PCI_EXP_DEVCTL_CERE 0x1
#define PCI_EXP_DEVCTL_READRQ 0x7000
#define PCI_EXP_LNKCAP 12
#define PCI_EXP_LNKCTL 16
#define PCI_EXP_LNKCTL_ASPMC 0x3
#define PCI_EXP_LNKCTL_ASPM_L0S 0x1
#define PCI_EXP_LNKCTL_ASPM_L1 0x2
#define PCI_EXP_LNKSTA 18
#define PCI_EXP_LNKSTA_CLS 0xf
#define PCI_EXP_LNKSTA_CLS_2_5GB 1
#define PCI_EXP_LNKSTA_CLS_5_0GB 2
#define PCI_EXP_LNKSTA_NLW 0x3f0
#define PCI_EXP_DEVCTL2 40
#define PCI_LTR_VALUE_MASK 0x3ff
#define PCI_LTR_SCALE_MASK 0x1c00
#define PCI_LTR_SCALE_SHIFT 10
#define PCIE_LINK_STATE_L0S BIT(0)
#define PCIE_LINK_STATE_L1 BIT(1)

#define PCI_STD_NUM_BARS 6
#define IORESOURCE_IO 0x100u
#define IORESOURCE_MEM 0x200u
#define IORESOURCE_PREFETCH 0x2000u

typedef enum {
	PCI_D0,
	PCI_D1,
	PCI_D2,
	PCI_D3hot,
	PCI_D3cold,
} pci_power_t;
typedef enum {
	pci_channel_io_normal = 1,
	pci_channel_io_frozen,
	pci_channel_io_perm_failure,
} pci_channel_state_t;
typedef enum {
	PCI_ERS_RESULT_NONE = 1,
	PCI_ERS_RESULT_CAN_RECOVER,
	PCI_ERS_RESULT_NEED_RESET,
	PCI_ERS_RESULT_DISCONNECT,
	PCI_ERS_RESULT_RECOVERED,
} pci_ers_result_t;

struct pci_bus {
	struct pci_dev *self;
	u8 number;
};
/* Places on the bus as Linux writes them down. Nothing is known of other devices. */
struct resource {
	resource_size_t start, end;
	const char *name;
	struct resource *child, *sibling;
};
extern struct resource iomem_resource;
#define devm_request_mem_region(dev, start, size, name) \
	((void)(dev), (void)(start), (void)(size), (void)(name), &iomem_resource)
struct ll_resource {
	resource_size_t start, size;
	unsigned int flags;
};
struct pci_driver;
struct pci_dev {
	struct device dev;
	struct pci_bus *bus;
	struct pci_driver *driver;
	unsigned short vendor, device, subsystem_vendor, subsystem_device;
	unsigned int class, devfn, irq;
	u8 revision, pcie_cap, msi_cap, msix_cap;
	bool is_virtfn, msi_enabled, msix_enabled, pme_poll;
	pci_power_t current_state;
	pci_channel_state_t error_state;
	struct ll_resource resource[PCI_STD_NUM_BARS];
};
#define to_pci_dev(device) container_of(device, struct pci_dev, dev)
#define pci_domain_nr(bus) ((void)(bus), 0)
#define pci_is_vga(pdev) ((pdev)->class >> 8 == PCI_CLASS_DISPLAY_VGA)
bool dev_is_pci(const struct device *dev);
/* The domain sees one function. */
#define pci_get_device(vendor, device, from) \
	((void)(vendor), (void)(device), (void)(from), (struct pci_dev *)NULL)
#define pci_dev_put(pdev) ((void)(pdev))
#define dma_set_max_seg_size(dev, size) ((void)(dev), (void)(size))
#define pci_name(pdev) dev_name(&(pdev)->dev)
#define PCI_FUNC(devfn) ((devfn) & 7)
#define PCI_SLOT(devfn) (((devfn) >> 3) & 31)
#define pci_is_pcie(pdev) ((pdev)->pcie_cap != 0)
#define pci_pcie_cap(pdev) ((int)(pdev)->pcie_cap)
#define pci_upstream_bridge(pdev) ((void)(pdev), (struct pci_dev *)NULL)

struct pci_error_handlers {
	pci_ers_result_t (*error_detected)(struct pci_dev *pdev, pci_channel_state_t state);
	pci_ers_result_t (*mmio_enabled)(struct pci_dev *pdev);
	pci_ers_result_t (*slot_reset)(struct pci_dev *pdev);
	void (*reset_prepare)(struct pci_dev *pdev);
	void (*reset_done)(struct pci_dev *pdev);
	void (*resume)(struct pci_dev *pdev);
};
struct pci_driver {
	const char *name;
	const struct pci_device_id *id_table;
	int (*probe)(struct pci_dev *pdev, const struct pci_device_id *id);
	void (*remove)(struct pci_dev *pdev);
	void (*shutdown)(struct pci_dev *pdev);
	int (*sriov_configure)(struct pci_dev *pdev, int functions);
	const struct pci_error_handlers *err_handler;
	struct device_driver driver;
};
int pci_register_driver(struct pci_driver *driver);
void pci_unregister_driver(struct pci_driver *driver);

#define pci_set_drvdata(pdev, data) dev_set_drvdata(&(pdev)->dev, data)
#define pci_get_drvdata(pdev) dev_get_drvdata(&(pdev)->dev)
#define pci_resource_start(pdev, bar) ((pdev)->resource[bar].start)
#define pci_resource_len(pdev, bar) ((pdev)->resource[bar].size)
#define pci_resource_flags(pdev, bar) ((pdev)->resource[bar].flags)
#define pci_resource_end(pdev, bar) (pci_resource_start(pdev, bar) + pci_resource_len(pdev, bar) - 1)
static inline void __iomem *pci_iomap(struct pci_dev *pdev, int bar, unsigned long limit)
{
	if ((unsigned int)bar >= PCI_STD_NUM_BARS || !(pci_resource_flags(pdev, bar) & IORESOURCE_MEM))
		return NULL;
	const resource_size_t size = pci_resource_len(pdev, bar);

	return ioremap(pci_resource_start(pdev, bar), limit && limit < size ? limit : size);
}
#define pci_iounmap(pdev, address) ((void)(pdev), iounmap(address))
#define pci_ioremap_bar(pdev, bar) ioremap(pci_resource_start(pdev, bar), pci_resource_len(pdev, bar))
static inline int pci_select_bars(const struct pci_dev *pdev, unsigned int flags)
{
	int bars = 0;

	for (int i = 0; i < PCI_STD_NUM_BARS; ++i)
		if (pdev->resource[i].flags & flags)
			bars |= 1 << i;
	return bars;
}

/* The kernel claimed the function and decodes its memory before the driver starts. */
#define pci_enable_device_mem(pdev) ((void)(pdev), 0)
#define pci_enable_device(pdev) ((void)(pdev), 0)
void pci_disable_device(struct pci_dev *pdev);
#define pci_request_selected_regions_exclusive(pdev, bars, name) ((void)(pdev), (void)(bars), (void)(name), 0)
#define pci_request_selected_regions(pdev, bars, name) pci_request_selected_regions_exclusive(pdev, bars, name)
#define pci_request_mem_regions(pdev, name) ((void)(pdev), (void)(name), 0)
#define pci_release_selected_regions(pdev, bars) ((void)(pdev), (void)(bars))
#define pci_release_mem_regions(pdev) ((void)(pdev))
void pci_set_master(struct pci_dev *pdev);
void pci_clear_master(struct pci_dev *pdev);

int pci_read_config_byte(const struct pci_dev *pdev, int offset, u8 *value);
int pci_read_config_word(const struct pci_dev *pdev, int offset, u16 *value);
int pci_read_config_dword(const struct pci_dev *pdev, int offset, u32 *value);
int pci_write_config_byte(const struct pci_dev *pdev, int offset, u8 value);
int pci_write_config_word(const struct pci_dev *pdev, int offset, u16 value);
int pci_write_config_dword(const struct pci_dev *pdev, int offset, u32 value);
u8 pci_find_capability(struct pci_dev *pdev, int id);
int pcie_capability_read_word(struct pci_dev *pdev, int offset, u16 *value);
int pcie_capability_write_word(struct pci_dev *pdev, int offset, u16 value);
int pcie_capability_clear_and_set_word(struct pci_dev *pdev, int offset, u16 clear, u16 set);
#define pcie_capability_clear_word(pdev, offset, bits) pcie_capability_clear_and_set_word(pdev, offset, bits, 0)
#define pcie_capability_set_word(pdev, offset, bits) pcie_capability_clear_and_set_word(pdev, offset, 0, bits)
int pci_disable_link_state(struct pci_dev *pdev, int state);
#define pci_disable_link_state_locked(pdev, state) pci_disable_link_state(pdev, state)

struct msix_entry {
	u32 vector;
	u16 entry;
};
int pci_enable_msi(struct pci_dev *pdev);
void pci_disable_msi(struct pci_dev *pdev);
int pci_enable_msix_range(struct pci_dev *pdev, struct msix_entry *entries, int least, int most);
void pci_disable_msix(struct pci_dev *pdev);

/* The kernel owns power management and gives the function back in the state it wants. */
#define pci_save_state(pdev) ((void)(pdev), 0)
#define pci_restore_state(pdev) ((void)(pdev))
#define pci_set_power_state(pdev, state) ((void)(pdev), (void)(state), 0)
#define pci_enable_wake(pdev, state, enable) ((void)(pdev), (void)(state), (void)(enable), 0)
#define pci_wake_from_d3(pdev, enable) ((void)(pdev), (void)(enable), 0)
#define pci_prepare_to_sleep(pdev) ((void)(pdev), 0)
#define pci_dev_run_wake(pdev) ((void)(pdev), false)
#define pci_channel_offline(pdev) ((void)(pdev), false)
#define pci_device_is_present(pdev) ((void)(pdev), true)

#endif
