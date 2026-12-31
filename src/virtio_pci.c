/* SPDX-License-Identifier: MIT */
/*
 * A virtio device on a PCI function that the domain owns: the modern PCI transport and split
 * queues, both written from the Virtio 1.2 specification. Interrupts are MSI-X, one vector for
 * the configuration and one per queue, or the line with the status register that tells them apart.
 */
#include "runtime.h"
#include "virtio.h"
#include <ll/pci.h>
#include <linux/virtio_config.h>

/* Common configuration, section 4.1.4.3 */
enum {
	DEVICE_FEATURE_SELECT = 0,
	DEVICE_FEATURE = 4,
	DRIVER_FEATURE_SELECT = 8,
	DRIVER_FEATURE = 12,
	CONFIG_VECTOR = 16,
	NUM_QUEUES = 18,
	DEVICE_STATUS = 20,
	CONFIG_GENERATION = 21,
	QUEUE_SELECT = 22,
	QUEUE_SIZE = 24,
	QUEUE_VECTOR = 26,
	QUEUE_ENABLE = 28,
	QUEUE_NOTIFY_OFF = 30,
	QUEUE_DESCRIPTORS = 32,
	QUEUE_DRIVER = 40,
	QUEUE_DEVICE = 48,
	COMMON_BYTES = 56,
	NO_VECTOR = 0xffff,
};

/* Kinds of the vendor's capabilities, section 4.1.4 */
enum {
	COMMON = 1,
	NOTIFY,
	STATUS,
	SPECIFIC,
	KINDS,
	CAPABILITY_VENDOR = 9,
};

#define SIZE_MAX_USED 256u
#define QUEUES 16u
#define NEXT 1u
#define WRITE 2u
#define NO_NOTIFY 1u
#define NO_INTERRUPT 1u

struct descriptor {
	u64 address;
	u32 length;
	u16 flags, next;
};
struct available {
	u16 flags, index, ring[];
};
struct used {
	u16 flags, index;
	struct {
		u32 id, length;
	} ring[];
};

struct slot {
	void *cookie, *context;
	unsigned int count;
};

struct queue {
	struct virtqueue vq;
	unsigned int size;
	dma_addr_t bus;
	size_t bytes;
	struct descriptor *descriptors;
	struct available *available;
	struct used *used;
	struct slot *slots;
	/* The first of the free descriptors, which are linked, and the counters of both rings. */
	u16 free, next_available, next_used;
	bool broken;
	void __iomem *notify;
};

static struct {
	struct virtio_device vdev;
	struct pci_dev *pdev;
	void __iomem *bar[PCI_STD_NUM_BARS];
	/* Registers of each kind and how many bytes there are. */
	void __iomem *part[KINDS];
	u32 length[KINDS];
	u32 notify_step;
	struct queue *queues;
	unsigned int count;
	struct msix_entry vectors[1 + QUEUES];
} t;

static struct queue *of(const struct virtqueue *vq)
{
	return container_of(vq, struct queue, vq);
}

static void __iomem *common(unsigned int offset)
{
	return (char __iomem *)t.part[COMMON] + offset;
}

static u8 status(void)
{
	return readb(common(DEVICE_STATUS));
}

static void write_address(unsigned int offset, u64 value)
{
	writel((u32)value, common(offset));
	writel((u32)(value >> 32), common(offset + 4));
}

/* The device's own configuration. A longer field is read again when the device changed it meanwhile. */
static void config_get(struct virtio_device *vdev, unsigned int offset, void *to, unsigned int size)
{
	const char __iomem *const from = (const char __iomem *)t.part[SPECIFIC] + offset;
	u8 generation;

	(void)vdev;
	BUG_ON(!t.part[SPECIFIC] || offset > t.length[SPECIFIC] || size > t.length[SPECIFIC] - offset);
	do {
		generation = readb(common(CONFIG_GENERATION));
		if (size == 2 && !(offset & 1)) {
			*(u16 *)to = readw(from);
		} else if (size && !(size & 3) && !(offset & 3)) {
			for (unsigned int i = 0; i < size; i += 4) {
				const u32 word = readl(from + i);

				memcpy((u8 *)to + i, &word, 4);
			}
		} else {
			for (unsigned int i = 0; i < size; ++i)
				((u8 *)to)[i] = readb(from + i);
		}
	} while (readb(common(CONFIG_GENERATION)) != generation);
}

static bool completed(const struct queue *queue)
{
	return __atomic_load_n(&queue->used->index, __ATOMIC_ACQUIRE) != queue->next_used;
}

static irqreturn_t queue_interrupt(int irq, void *data)
{
	struct queue *queue = data;

	(void)irq;
	if (queue->broken || !completed(queue))
		return IRQ_NONE;
	if (queue->vq.callback)
		queue->vq.callback(&queue->vq);
	return IRQ_HANDLED;
}

static irqreturn_t config_interrupt(int irq, void *data)
{
	(void)irq, (void)data;
	virtio_config_changed(&t.vdev);
	return IRQ_HANDLED;
}

static irqreturn_t line_interrupt(int irq, void *data)
{
	/* Reading it takes the line back. */
	const u8 reasons = readb(t.part[STATUS]);

	if (reasons & 2)
		config_interrupt(irq, data);
	if (reasons & 1)
		for (unsigned int i = 0; i < t.count; ++i)
			queue_interrupt(irq, &t.queues[i]);
	return reasons ? IRQ_HANDLED : IRQ_NONE;
}

static void close_interrupts(void)
{
	if (!t.pdev->msix_enabled) {
		free_irq(t.pdev->irq, &t);
		return;
	}
	for (unsigned int i = 0; i < t.count; ++i)
		free_irq(t.vectors[1 + i].vector, &t.queues[i]);
	free_irq(t.vectors[0].vector, &t);
	pci_disable_msix(t.pdev);
}

static int open_interrupts(void)
{
	const int wanted = (int)t.count + 1;
	int result;

	for (int i = 0; i < wanted; ++i)
		t.vectors[i].entry = (u16)i;
	if (pci_enable_msix_range(t.pdev, t.vectors, wanted, wanted) != wanted)
		return request_irq(t.pdev->irq, line_interrupt, IRQF_SHARED, "virtio", &t);
	/* These cannot fail: each vector was just given out and has no handler. */
	result = request_irq(t.vectors[0].vector, config_interrupt, 0, "virtio-config", &t);
	for (unsigned int i = 0; i < t.count; ++i)
		result |= request_irq(t.vectors[1 + i].vector, queue_interrupt, 0, "virtio-queue", &t.queues[i]);
	BUG_ON(result);
	writew(0, common(CONFIG_VECTOR));
	return readw(common(CONFIG_VECTOR)) == NO_VECTOR ? -EBUSY : 0;
}

static void close_queue(struct queue *queue)
{
	if (queue->descriptors)
		dma_free_coherent(&t.pdev->dev, queue->bytes, queue->descriptors, queue->bus);
	kfree(queue->slots);
	queue->descriptors = NULL;
	queue->slots = NULL;
}

static int open_queue(struct queue *queue, unsigned int index, const struct virtqueue_info *info)
{
	unsigned int size, driver_at, device_at;
	u32 notify;

	writew((u16)index, common(QUEUE_SELECT));
	size = min_t(unsigned int, readw(common(QUEUE_SIZE)), SIZE_MAX_USED);
	if (!size || readw(common(QUEUE_ENABLE)))
		return -ENOENT;
	/* The split format has a power of two. */
	while (size & (size - 1))
		size &= size - 1;
	driver_at = size * sizeof(struct descriptor);
	device_at = ALIGN(driver_at + 4 + 2 * size + 2, 4);
	queue->size = size;
	queue->bytes = device_at + 4 + size * 8 + 2;
	queue->slots = kcalloc(size, sizeof(*queue->slots), GFP_KERNEL);
	queue->descriptors = queue->slots ? dma_alloc_coherent(&t.pdev->dev, queue->bytes, &queue->bus, GFP_KERNEL) : NULL;
	if (!queue->descriptors)
		return -ENOMEM;
	queue->available = (void *)((char *)queue->descriptors + driver_at);
	queue->used = (void *)((char *)queue->descriptors + device_at);
	for (unsigned int i = 0; i < size; ++i)
		queue->descriptors[i].next = (u16)(i + 1);
	queue->vq = (struct virtqueue){
		.name = info->name,
		.vdev = &t.vdev,
		.index = index,
		.num_free = size,
		.num_max = size,
		.callback = info->callback,
	};
	if (!info->callback)
		queue->available->flags = NO_INTERRUPT;
	writew((u16)size, common(QUEUE_SIZE));
	write_address(QUEUE_DESCRIPTORS, queue->bus);
	write_address(QUEUE_DRIVER, queue->bus + driver_at);
	write_address(QUEUE_DEVICE, queue->bus + device_at);
	if (t.pdev->msix_enabled) {
		writew((u16)(1 + index), common(QUEUE_VECTOR));
		if (readw(common(QUEUE_VECTOR)) == NO_VECTOR)
			return -EBUSY;
	}
	notify = readw(common(QUEUE_NOTIFY_OFF)) * t.notify_step;
	if (notify > t.length[NOTIFY] - 2)
		return -EINVAL;
	queue->notify = (char __iomem *)t.part[NOTIFY] + notify;
	writew(1, common(QUEUE_ENABLE));
	return 0;
}

static void delete_queues(struct virtio_device *vdev)
{
	if (!t.queues)
		return;
	/* The device may still use the rings of a driver that forgot the reset. */
	if (status() & VIRTIO_CONFIG_S_DRIVER_OK)
		virtio_reset_device(vdev);
	close_interrupts();
	for (unsigned int i = 0; i < t.count; ++i)
		close_queue(&t.queues[i]);
	kfree(t.queues);
	t.queues = NULL;
	t.count = 0;
}

int virtio_find_vqs(struct virtio_device *vdev, unsigned int count, struct virtqueue *out[],
		    struct virtqueue_info info[], struct irq_affinity *affinity)
{
	int result;

	(void)affinity;
	if (t.queues || !count || count > QUEUES || count > readw(common(NUM_QUEUES)))
		return -EINVAL;
	t.queues = kcalloc(count, sizeof(*t.queues), GFP_KERNEL);
	if (!t.queues)
		return -ENOMEM;
	t.count = count;
	result = open_interrupts();
	if (result && !t.pdev->msix_enabled) {
		kfree(t.queues);
		t.queues = NULL;
		t.count = 0;
		return result;
	}
	for (unsigned int i = 0; !result && i < count; ++i) {
		result = open_queue(&t.queues[i], i, &info[i]);
		out[i] = &t.queues[i].vq;
	}
	if (result) {
		/* Some queues may be enabled already. */
		virtio_reset_device(vdev);
		delete_queues(vdev);
	}
	return result;
}

static void config_set(struct virtio_device *vdev, unsigned int offset, const void *from, unsigned int size)
{
	char __iomem *const to = (char __iomem *)t.part[SPECIFIC] + offset;

	(void)vdev;
	BUG_ON(!t.part[SPECIFIC] || size != 4 || offset & 3 || offset > t.length[SPECIFIC] ||
	       size > t.length[SPECIFIC] - offset);
	writel(*(const u32 *)from, to);
}

static const struct virtio_config_ops config_ops = {
	.get = config_get,
	.set = config_set,
	.del_vqs = delete_queues,
};

void virtio_device_ready(struct virtio_device *vdev)
{
	const u8 now = status();

	(void)vdev;
	if (!(now & VIRTIO_CONFIG_S_DRIVER_OK))
		writeb(now | VIRTIO_CONFIG_S_DRIVER_OK, common(DEVICE_STATUS));
}

void virtio_reset_device(struct virtio_device *vdev)
{
	(void)vdev;
	writeb(0, common(DEVICE_STATUS));
	for (unsigned int i = 0; status(); ++i) {
		if (i == 1000)
			ll_panic("the device does not finish its reset");
		usleep_range(1000, 2000);
	}
	for (unsigned int i = 0; i < t.count; ++i)
		t.queues[i].broken = true;
}

int ll_virtio_negotiate(struct virtio_device *vdev, u64 known)
{
	u64 offered;

	writeb(VIRTIO_CONFIG_S_ACKNOWLEDGE | VIRTIO_CONFIG_S_DRIVER, common(DEVICE_STATUS));
	writel(0, common(DEVICE_FEATURE_SELECT));
	offered = readl(common(DEVICE_FEATURE));
	writel(1, common(DEVICE_FEATURE_SELECT));
	offered |= (u64)readl(common(DEVICE_FEATURE)) << 32;
	/* The native side neither asks for nor understands an offload. */
	if (vdev->id.device == 1)
		known &= LL_NET_FEATURES;
	vdev->features = offered & known;
	return virtio_has_feature(vdev, VIRTIO_F_VERSION_1) ? 0 : -ENODEV;
}

int ll_virtio_accept(struct virtio_device *vdev)
{
	writel(0, common(DRIVER_FEATURE_SELECT));
	writel((u32)vdev->features, common(DRIVER_FEATURE));
	writel(1, common(DRIVER_FEATURE_SELECT));
	writel((u32)(vdev->features >> 32), common(DRIVER_FEATURE));
	writeb(status() | VIRTIO_CONFIG_S_FEATURES_OK, common(DEVICE_STATUS));
	return status() & VIRTIO_CONFIG_S_FEATURES_OK ? 0 : -ENODEV;
}

/* Finds the registers of each kind. The first capability of a kind is the one to use. */
static int find_registers(void)
{
	u8 at, id, kind, bar;
	u32 offset, length;

	pci_read_config_byte(t.pdev, PCI_CAPABILITY_LIST, &at);
	for (unsigned int i = 0; i < 48 && at >= 0x40; ++i, pci_read_config_byte(t.pdev, at + 1, &at)) {
		at &= 0xfc;
		pci_read_config_byte(t.pdev, at, &id);
		pci_read_config_byte(t.pdev, at + 3, &kind);
		pci_read_config_byte(t.pdev, at + 4, &bar);
		if (id != CAPABILITY_VENDOR || !kind || kind >= KINDS || t.part[kind] || bar >= PCI_STD_NUM_BARS)
			continue;
		pci_read_config_dword(t.pdev, at + 8, &offset);
		pci_read_config_dword(t.pdev, at + 12, &length);
		if (!length || offset >= pci_resource_len(t.pdev, bar) || length > pci_resource_len(t.pdev, bar) - offset)
			continue;
		if (!t.bar[bar])
			t.bar[bar] = pci_ioremap_bar(t.pdev, bar);
		if (!t.bar[bar])
			return -ENOMEM;
		if (kind == NOTIFY)
			pci_read_config_dword(t.pdev, at + 16, &t.notify_step);
		t.part[kind] = (char __iomem *)t.bar[bar] + offset;
		t.length[kind] = length;
	}
	return t.part[COMMON] && t.length[COMMON] >= COMMON_BYTES && t.part[NOTIFY] && t.length[NOTIFY] >= 2 &&
	       t.part[STATUS] ? 0 : -ENODEV;
}

static void unmap_registers(void)
{
	for (unsigned int i = 0; i < PCI_STD_NUM_BARS; ++i)
		iounmap(t.bar[i]);
	t.pdev = NULL;
}

static int transport_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	int result;

	(void)id;
	if (pdev->device <= 0x1040 || pdev->device > 0x107f)
		return -ENODEV;
	memset(&t, 0, sizeof(t));
	t.pdev = pdev;
	t.vdev = (struct virtio_device){
		.dev = { .name = "virtio0", .parent = &pdev->dev, .ll_bus = LL_BUS_VIRTIO },
		.id = { .device = pdev->device - 0x1040u, .vendor = pdev->subsystem_vendor },
		.config = &config_ops,
		.config_enabled = true,
	};
	result = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));
	if (!result)
		result = find_registers();
	if (result) {
		unmap_registers();
		return result;
	}
	/* The device forgets what an earlier driver told it before it may transfer again. */
	virtio_reset_device(&t.vdev);
	pci_set_master(pdev);
	return 0;
}

static void transport_remove(struct pci_dev *pdev)
{
	virtio_reset_device(&t.vdev);
	pci_disable_device(pdev);
	unmap_registers();
}

static const struct pci_device_id transport_ids[] = {
	{ PCI_DEVICE(0x1af4, PCI_ANY_ID) },
	{ }
};

static struct pci_driver transport = {
	.name = "virtio-pci",
	.id_table = transport_ids,
	.probe = transport_probe,
	.remove = transport_remove,
};

struct virtio_device *ll_virtio_find(void)
{
	if (!t.pdev)
		(void)pci_register_driver(&transport);
	return t.pdev ? &t.vdev : NULL;
}

void ll_virtio_release(struct virtio_device *vdev)
{
	delete_queues(vdev);
	pci_unregister_driver(&transport);
}

static unsigned int entries(struct scatterlist *list, unsigned int limit)
{
	unsigned int count = 0;

	for (; list && count < limit; list = sg_next(list))
		++count;
	return count;
}

/*
 * Queues the lists as one chain: first those that the device reads, then those it writes. A list
 * ends with its last entry or after `limit` ones. Mapped lists have their device addresses.
 */
static int add(struct virtqueue *vq, struct scatterlist *lists[], unsigned int out, unsigned int in, unsigned int limit,
	       void *cookie, void *context, bool mapped)
{
	struct queue *queue = of(vq);
	unsigned int total = 0, done = 0;
	u16 at = queue->free;

	if (queue->broken)
		return -EIO;
	for (unsigned int i = 0; i < out + in; ++i)
		total += entries(lists[i], limit);
	BUG_ON(!total || !cookie);
	if (total > vq->num_free)
		return -ENOSPC;
	for (unsigned int i = 0; i < out + in; ++i) {
		struct scatterlist *entry = lists[i];

		for (unsigned int left = entries(entry, limit); left; --left, entry = sg_next(entry)) {
			struct descriptor *descriptor = &queue->descriptors[at];
			const enum dma_data_direction direction = i < out ? DMA_TO_DEVICE : DMA_FROM_DEVICE;
			const dma_addr_t bus = mapped ? entry->dma_address :
				dma_map_single(&t.pdev->dev, sg_virt(entry), entry->length, direction);

			if (bus == DMA_MAPPING_ERROR)
				return -ENOMEM;
			descriptor->address = bus;
			descriptor->length = entry->length;
			descriptor->flags = (u16)((i < out ? 0 : WRITE) | (++done < total ? NEXT : 0));
			at = descriptor->next;
		}
	}
	queue->slots[queue->free] = (struct slot){ .cookie = cookie, .context = context, .count = total };
	queue->available->ring[queue->next_available++ % queue->size] = queue->free;
	queue->free = at;
	vq->num_free -= total;
	/* The device may look at the entry as soon as the index says that it is there. */
	dma_wmb();
	WRITE_ONCE(queue->available->index, queue->next_available);
	return 0;
}

int virtqueue_add_sgs(struct virtqueue *vq, struct scatterlist *lists[], unsigned int out, unsigned int in, void *cookie,
		      gfp_t flags)
{
	(void)flags;
	return add(vq, lists, out, in, ~0u, cookie, NULL, false);
}
int virtqueue_add_outbuf(struct virtqueue *vq, struct scatterlist *list, unsigned int count, void *cookie, gfp_t flags)
{
	(void)flags;
	return add(vq, &list, 1, 0, count, cookie, NULL, false);
}
int virtqueue_add_outbuf_premapped(struct virtqueue *vq, struct scatterlist *list, unsigned int count, void *cookie,
				   gfp_t flags)
{
	(void)flags;
	return add(vq, &list, 1, 0, count, cookie, NULL, true);
}
int virtqueue_add_inbuf(struct virtqueue *vq, struct scatterlist *list, unsigned int count, void *cookie, gfp_t flags)
{
	(void)flags;
	return add(vq, &list, 0, 1, count, cookie, NULL, false);
}
int virtqueue_add_inbuf_premapped(struct virtqueue *vq, struct scatterlist *list, unsigned int count, void *cookie,
				  void *context, gfp_t flags)
{
	(void)flags;
	return add(vq, &list, 0, 1, count, cookie, context, true);
}

/* Gives the descriptors of a chain back and returns the driver's cookie. */
static void *collect(struct queue *queue, unsigned int head, void **context)
{
	struct slot *slot = &queue->slots[head];
	void *const cookie = slot->cookie;
	unsigned int at = head;

	if (context)
		*context = slot->context;
	for (unsigned int i = 1; i < slot->count; ++i)
		at = queue->descriptors[at].next;
	queue->descriptors[at].next = queue->free;
	queue->free = (u16)head;
	queue->vq.num_free += slot->count;
	slot->cookie = NULL;
	return cookie;
}

void *virtqueue_get_buf_ctx(struct virtqueue *vq, unsigned int *length, void **context)
{
	struct queue *queue = of(vq);
	unsigned int at, id;

	if (queue->broken || !completed(queue))
		return NULL;
	at = queue->next_used++ % queue->size;
	id = queue->used->ring[at].id;
	*length = queue->used->ring[at].length;
	if (id >= queue->size || !queue->slots[id].cookie)
		ll_panic("a completion without its buffer");
	return collect(queue, id, context);
}
void *virtqueue_get_buf(struct virtqueue *vq, unsigned int *length)
{
	return virtqueue_get_buf_ctx(vq, length, NULL);
}

void *virtqueue_detach_unused_buf(struct virtqueue *vq)
{
	struct queue *queue = of(vq);

	for (unsigned int i = 0; i < queue->size; ++i)
		if (queue->slots[i].cookie)
			return collect(queue, i, NULL);
	return NULL;
}

bool virtqueue_kick_prepare(struct virtqueue *vq)
{
	/* The device must see the new index before its wish is read. */
	mb();
	return !(READ_ONCE(of(vq)->used->flags) & NO_NOTIFY);
}
bool virtqueue_notify(struct virtqueue *vq)
{
	if (of(vq)->broken)
		return false;
	writew((u16)vq->index, of(vq)->notify);
	return true;
}
bool virtqueue_kick(struct virtqueue *vq)
{
	return !virtqueue_kick_prepare(vq) || virtqueue_notify(vq);
}

void virtqueue_disable_cb(struct virtqueue *vq)
{
	WRITE_ONCE(of(vq)->available->flags, NO_INTERRUPT);
}
unsigned int virtqueue_enable_cb_prepare(struct virtqueue *vq)
{
	WRITE_ONCE(of(vq)->available->flags, 0);
	return of(vq)->next_used;
}
bool virtqueue_poll(struct virtqueue *vq, unsigned int seen)
{
	/* The device must see the flag before its index is read. */
	mb();
	return !of(vq)->broken && READ_ONCE(of(vq)->used->index) != (u16)seen;
}
bool virtqueue_enable_cb(struct virtqueue *vq)
{
	return !virtqueue_poll(vq, virtqueue_enable_cb_prepare(vq));
}
bool virtqueue_enable_cb_delayed(struct virtqueue *vq)
{
	return !virtqueue_poll(vq, virtqueue_enable_cb_prepare(vq));
}
bool virtqueue_is_broken(const struct virtqueue *vq)
{
	return of(vq)->broken;
}

dma_addr_t virtqueue_map_single_attrs(const struct virtqueue *vq, void *data, size_t size,
				      enum dma_data_direction direction, unsigned long attributes)
{
	(void)vq, (void)attributes;
	return dma_map_single(&t.pdev->dev, data, size, direction);
}
void virtqueue_unmap_single_attrs(const struct virtqueue *vq, dma_addr_t address, size_t size,
				  enum dma_data_direction direction, unsigned long attributes)
{
	(void)vq, (void)attributes;
	dma_unmap_single(&t.pdev->dev, address, size, direction);
}
