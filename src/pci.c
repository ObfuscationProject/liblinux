/* SPDX-License-Identifier: MIT */
/*
 * One PCI function that the driver programs itself. The supervisor maps its registers, gives
 * memory for transfers and turns interrupts into events. A handler runs from the worker's loop
 * or while the worker sleeps, never in the middle of other code.
 */
#include "runtime.h"
#include <ll/pci.h>
#include "liblinux/pci.h"

/* The line has one number, messages have the next ones. */
#define LINE 16u
#define MESSAGE (LINE + 1)

static struct pci_dev device;
static struct pci_bus bus;
static struct pci_driver *driver;
static u64 mask;
static u32 pending, kind, count;
static struct {
	irq_handler_t handler;
	void *data;
	unsigned int off;
} vectors[1 + LL_PCI_VECTORS_MAX];
static const char *heap;
static size_t heap_size;

/* The bus address of each run of the heap. */
#ifdef LL_HOST
#define RUNS ll_host_runs()
#else
#define RUNS ((const volatile u64 *)LL_PCI_RUNS_BASE)
#endif

static u32 request(ll_message *message)
{
	message->handle = ll_device;
	return ll_request(message);
}

static int error(u32 status)
{
	switch (status) {
	case LL_OK:
		return 0;
	case LL_NO_MEMORY:
		return -ENOMEM;
	case LL_INVALID:
		return -EINVAL;
	case LL_UNSUPPORTED:
		return -EOPNOTSUPP;
	default:
		return -EPERM;
	}
}

static int config(int offset, unsigned int width, bool write, u32 *value)
{
	ll_message message = { .operation = LL_PCI_CONFIG, .offset = (u32)offset, .length = width, .flags = write,
			       .value = write ? *value : 0 };
	const u32 status = request(&message);

	if (!write)
		*value = status ? ~0u : (u32)message.value;
	else if (status)
		ll_log("the kernel keeps configuration register 0x%x", offset);
	return error(status);
}

#define DEFINE_CONFIG(name, type) \
	int pci_read_config_##name(const struct pci_dev *pdev, int offset, type *value) \
	{ \
		u32 word; \
		const int result = config(offset, sizeof(type), false, &word); \
\
		(void)pdev; \
		*value = (type)word; \
		return result; \
	} \
	int pci_write_config_##name(const struct pci_dev *pdev, int offset, type value) \
	{ \
		u32 word = value; \
\
		(void)pdev; \
		return config(offset, sizeof(type), true, &word); \
	}
DEFINE_CONFIG(byte, u8)
DEFINE_CONFIG(word, u16)
DEFINE_CONFIG(dword, u32)

u8 pci_find_capability(struct pci_dev *pdev, int id)
{
	u8 at, found;
	u16 status;

	pci_read_config_word(pdev, PCI_STATUS, &status);
	if (!(status & PCI_STATUS_CAP_LIST))
		return 0;
	pci_read_config_byte(pdev, PCI_CAPABILITY_LIST, &at);
	/* Longer lists do not fit, so this one is a circle. */
	for (unsigned int i = 0; i < 48 && at >= 0x40; ++i) {
		at &= 0xfc;
		pci_read_config_byte(pdev, at, &found);
		if (found == id)
			return at;
		pci_read_config_byte(pdev, at + 1, &at);
	}
	return 0;
}

int pcie_capability_read_word(struct pci_dev *pdev, int offset, u16 *value)
{
	*value = 0;
	return pdev->pcie_cap ? pci_read_config_word(pdev, pdev->pcie_cap + offset, value) : -EINVAL;
}

int pcie_capability_write_word(struct pci_dev *pdev, int offset, u16 value)
{
	return pdev->pcie_cap ? pci_write_config_word(pdev, pdev->pcie_cap + offset, value) : -EINVAL;
}

int pcie_capability_clear_and_set_word(struct pci_dev *pdev, int offset, u16 clear, u16 set)
{
	u16 value;
	const int result = pcie_capability_read_word(pdev, offset, &value);

	return result ? result : pcie_capability_write_word(pdev, offset, (u16)((value & ~clear) | set));
}

int pci_disable_link_state(struct pci_dev *pdev, int state)
{
	return pcie_capability_clear_word(pdev, PCI_EXP_LNKCTL, (u16)(state & PCI_EXP_LNKCTL_ASPMC));
}

static void set_master(bool on)
{
	ll_message message = { .operation = LL_PCI_MASTER, .flags = on };

	if (request(&message))
		ll_panic("the kernel refused bus mastering");
}

void pci_set_master(struct pci_dev *pdev)
{
	(void)pdev;
	set_master(true);
}

void pci_clear_master(struct pci_dev *pdev)
{
	(void)pdev;
	set_master(false);
}

void pci_disable_device(struct pci_dev *pdev)
{
	pci_clear_master(pdev);
}

void __iomem *ioremap(resource_size_t address, size_t size)
{
	for (u32 i = 0; i < PCI_STD_NUM_BARS; ++i) {
		const struct ll_resource *bar = &device.resource[i];
		ll_message message = { .operation = LL_PCI_MAP, .offset = i, .value = address - bar->start,
				       .length = (u32)size };

		if (!(bar->flags & IORESOURCE_MEM) || address < bar->start || address - bar->start >= bar->size)
			continue;
		return size == message.length && !request(&message) ? (void *)(uintptr_t)message.value : NULL;
	}
	return NULL;
}

void iounmap(const volatile void __iomem *address)
{
	ll_message message = { .operation = LL_PCI_UNMAP, .value = (uintptr_t)address };

	if (address && request(&message))
		ll_panic("iounmap of an unknown address");
}

int dma_set_mask_and_coherent(struct device *dev, u64 wanted)
{
	(void)dev;
	for (size_t i = 0; i < heap_size / LL_PCI_RUN; ++i)
		if (RUNS[i] + LL_PCI_RUN - 1 > wanted)
			return -EIO;
	mask = wanted;
	return 0;
}

void *dma_alloc_coherent(struct device *dev, size_t size, dma_addr_t *address, gfp_t flags)
{
	ll_message message = { .operation = LL_PCI_COHERENT, .length = (u32)size, .value = mask };

	(void)dev, (void)flags;
	if (size != message.length || request(&message))
		return NULL;
	*address = message.value;
	return (void *)(uintptr_t)message.auxiliary;
}

void dma_free_coherent(struct device *dev, size_t size, void *memory, dma_addr_t address)
{
	ll_message message = { .operation = LL_PCI_COHERENT_FREE, .value = (uintptr_t)memory };

	(void)dev, (void)size, (void)address;
	if (memory && request(&message))
		ll_panic("dma_free_coherent of unknown memory");
}

dma_addr_t dma_map_single(struct device *dev, const void *data, size_t size, enum dma_data_direction direction)
{
	const size_t offset = (size_t)((const char *)data - heap);

	(void)dev, (void)direction;
	if ((const char *)data < heap || !size || offset >= heap_size || size > heap_size - offset ||
	    offset / LL_PCI_RUN != (offset + size - 1) / LL_PCI_RUN)
		return DMA_MAPPING_ERROR;
	dma_wmb();
	return RUNS[offset / LL_PCI_RUN] + offset % LL_PCI_RUN;
}

/* Asks for vectors of one kind. More than one exist only with MSI-X. */
static int allocate(u32 number, u32 wanted)
{
	ll_message message = { .operation = LL_PCI_VECTORS, .length = number, .flags = wanted };
	const u32 status = kind ? LL_DENIED : request(&message);

	if (status)
		return error(status);
	kind = message.flags;
	count = message.length;
	pending = 0;
	return 0;
}

static void release(void)
{
	ll_message message = { .operation = LL_PCI_VECTORS };

	if (request(&message))
		ll_panic("the kernel kept the interrupts");
	kind = count = pending = 0;
}

static unsigned int vector_of(unsigned int irq)
{
	const unsigned int index = irq - LINE;

	BUG_ON(irq < LINE || (irq != LINE && (kind == LL_PCI_INTX || index > count)));
	return index;
}

int request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags, const char *name, void *data)
{
	const unsigned int index = vector_of(irq);
	int result = 0;

	(void)flags, (void)name;
	if (vectors[index].handler)
		return -EBUSY;
	if (irq == LINE)
		result = allocate(1, LL_PCI_INTX);
	if (result)
		return result;
	vectors[index].handler = handler;
	vectors[index].data = data;
	vectors[index].off = 0;
	return 0;
}

const void *free_irq(unsigned int irq, void *data)
{
	const unsigned int index = vector_of(irq);

	BUG_ON(!vectors[index].handler || vectors[index].data != data);
	vectors[index].handler = NULL;
	if (irq == LINE)
		release();
	return NULL;
}

void disable_irq(unsigned int irq)
{
	++vectors[vector_of(irq)].off;
}

void enable_irq(unsigned int irq)
{
	const unsigned int index = vector_of(irq);

	BUG_ON(!vectors[index].off);
	--vectors[index].off;
}

int pci_enable_msi(struct pci_dev *pdev)
{
	const int result = allocate(1, LL_PCI_MSI);

	if (!result) {
		pdev->msi_enabled = true;
		pdev->irq = MESSAGE;
	}
	return result;
}

int pci_enable_msix_range(struct pci_dev *pdev, struct msix_entry *entries, int least, int most)
{
	const u32 number = min_t(u32, most, LL_PCI_VECTORS_MAX);
	int result;

	if (least < 1 || most < least || number < (u32)least)
		return -ERANGE;
	for (u32 i = 0; i < number; ++i)
		if (entries[i].entry != i)
			return -EINVAL;
	result = allocate(number, LL_PCI_MSIX);
	if (result)
		return result;
	for (u32 i = 0; i < number; ++i)
		entries[i].vector = MESSAGE + i;
	pdev->msix_enabled = true;
	return (int)number;
}

static void disable_messages(struct pci_dev *pdev, bool *enabled)
{
	if (!*enabled)
		return;
	for (unsigned int i = 1; i < ARRAY_SIZE(vectors); ++i)
		BUG_ON(vectors[i].handler);
	release();
	*enabled = false;
	pdev->irq = LINE;
}

void pci_disable_msi(struct pci_dev *pdev)
{
	disable_messages(pdev, &pdev->msi_enabled);
}

void pci_disable_msix(struct pci_dev *pdev)
{
	disable_messages(pdev, &pdev->msix_enabled);
}

static const struct pci_device_id *match(const struct pci_device_id *id)
{
	for (; id->vendor || id->device || id->subvendor || id->class_mask; ++id)
		if ((id->vendor == PCI_ANY_ID || id->vendor == device.vendor) &&
		    (id->device == PCI_ANY_ID || id->device == device.device) &&
		    (id->subvendor == PCI_ANY_ID || id->subvendor == device.subsystem_vendor) &&
		    (id->subdevice == PCI_ANY_ID || id->subdevice == device.subsystem_device) &&
		    !((id->class ^ device.class) & id->class_mask))
			return id;
	return NULL;
}

int pci_register_driver(struct pci_driver *next)
{
	const struct pci_device_id *id = match(next->id_table);
	int result;

	if (driver)
		return -EBUSY;
	if (!id)
		return 0;
	next->driver.name = next->name;
	device.dev.driver = &next->driver;
	device.driver = driver = next;
	result = next->probe(&device, id);
	if (result) {
		ll_log("the driver's probe answered %d", result);
		ll_release_managed(&device.dev);
		driver = NULL;
	}
	return result;
}

void pci_unregister_driver(struct pci_driver *old)
{
	if (driver != old)
		return;
	if (old->remove)
		old->remove(&device);
	ll_release_managed(&device.dev);
	driver = NULL;
}

void *ll_bus_heap(const ll_header *header, size_t *size)
{
	*size = (size_t)header->arena_pages * LL_PAGE;
	return (void *)LL_PCI_HEAP_BASE;
}

bool ll_bus_compatible(const ll_header *header, u32 target)
{
	return ll_pci_compatible(header, target) && header->required == (LL_PCI | LL_ETHERNET);
}

void ll_bus_init(void *memory, size_t size)
{
	u32 word;

	heap = memory;
	heap_size = size;
	mask = 0xffffffff;
	pending = kind = count = 0;
	memset(vectors, 0, sizeof(vectors));
	driver = NULL;
	ll_call(LL_HELLO, ll_device, 0, 0, NULL);
	ll_time_init();
	device = (struct pci_dev){ .dev = { .name = "0000:00:00.0" }, .bus = &bus, .irq = LINE,
				   .error_state = pci_channel_io_normal };
	config(PCI_VENDOR_ID, 4, false, &word);
	device.vendor = (u16)word;
	device.device = (u16)(word >> 16);
	config(PCI_CLASS_REVISION, 4, false, &word);
	device.revision = (u8)word;
	device.class = word >> 8;
	config(PCI_SUBSYSTEM_VENDOR_ID, 4, false, &word);
	device.subsystem_vendor = (u16)word;
	device.subsystem_device = (u16)(word >> 16);
	device.pcie_cap = pci_find_capability(&device, PCI_CAP_ID_EXP);
	device.msi_cap = pci_find_capability(&device, PCI_CAP_ID_MSI);
	device.msix_cap = pci_find_capability(&device, PCI_CAP_ID_MSIX);
	for (u32 i = 0; i < PCI_STD_NUM_BARS; ++i) {
		ll_message message = { .operation = LL_PCI_BAR, .offset = i };

		if (request(&message))
			continue;
		device.resource[i] = (struct ll_resource){
			.start = message.value,
			.size = message.auxiliary,
			.flags = (message.flags & LL_PCI_BAR_IO ? IORESOURCE_IO : IORESOURCE_MEM) |
				 (message.flags & LL_PCI_BAR_PREFETCH ? IORESOURCE_PREFETCH : 0),
		};
	}
}

void ll_bus_interrupt(const ll_message *event)
{
	pending |= (u32)event->auxiliary;
}

/* Runs the handlers of the vectors that fired. A disabled one waits for enable_irq(). */
void ll_bus_slice(void)
{
	for (unsigned int i = 0; i < count; ++i) {
		const unsigned int index = kind == LL_PCI_INTX ? 0 : 1 + i;
		ll_message message = { .operation = LL_PCI_MASK, .offset = i };

		if (!(pending & (1u << i)) || vectors[index].off)
			continue;
		pending &= ~(1u << i);
		if (vectors[index].handler) {
			local_bh_disable();
			(void)vectors[index].handler((int)(kind == LL_PCI_INTX ? LINE : MESSAGE + i), vectors[index].data);
			local_bh_enable();
		}
		/* The kernel masked the line when it was asserted. */
		if (kind == LL_PCI_INTX && request(&message))
			ll_panic("the kernel kept the line masked");
	}
}

u32 ll_bus_next(u32 limit)
{
	for (unsigned int i = 0; i < count; ++i)
		if (pending & (1u << i) && !vectors[kind == LL_PCI_INTX ? 0 : 1 + i].off)
			return 1;
	return limit;
}

/* The driver frees a frame when it was sent or could not be. */
bool ll_bus_drops(void)
{
	return true;
}

bool ll_bus_sent(u64 before)
{
	(void)before;
	return true;
}

u64 ll_bus_sending(void)
{
	return 0;
}

u64 ll_bus_completed(void)
{
	return ll_net_finished;
}

u64 ll_bus_link(void)
{
	const struct net_device *net = ll_netdev();
	u64 link = (u64)net->carrier << 48;

	for (unsigned int i = 0; i < ETH_ALEN; ++i)
		link |= (u64)net->dev_addr[i] << (8 * i);
	return link;
}
