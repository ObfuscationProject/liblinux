/* SPDX-License-Identifier: MIT */
/*
 * Virtio devices and queues. In the profile with leased queues the rings belong to the supervisor
 * and contents are copied. On a PCI function of its own the runtime has the rings.
 */
#ifndef LL_VIRTIO_H
#define LL_VIRTIO_H

#include "device.h"

#define VIRTIO_DEV_ANY_ID 0xffffffffu
#define VIRTIO_ID_NET 1
#define VIRTIO_ID_GPU 16
#define VIRTIO_RING_F_INDIRECT_DESC 28
#define VIRTIO_F_VERSION_1 32
#define VIRTIO_F_ACCESS_PLATFORM 33
struct virtio_device_id {
	u32 device, vendor;
};

struct virtio_device;
struct virtqueue {
	const char *name;
	struct virtio_device *vdev;
	unsigned int index, num_free, num_max;
	void (*callback)(struct virtqueue *queue);
	void *priv;
};
struct virtqueue_info {
	const char *name;
	void (*callback)(struct virtqueue *queue);
	bool ctx;
};
struct irq_affinity;
struct virtio_shm_region {
	u64 addr, len;
};
struct virtio_config_ops {
	void (*get)(struct virtio_device *vdev, unsigned int offset, void *to, unsigned int size);
	/* NULL when the transport has no such thing. */
	void (*set)(struct virtio_device *vdev, unsigned int offset, const void *from, unsigned int size);
	bool (*get_shm_region)(struct virtio_device *vdev, struct virtio_shm_region *region, u8 id);
	void (*del_vqs)(struct virtio_device *vdev);
};
struct virtio_device {
	int index;
	struct device dev;
	struct virtio_device_id id;
	const struct virtio_config_ops *config;
	u64 features;
	bool config_enabled, config_pending;
	void *priv;
};
struct virtio_driver {
	struct device_driver driver;
	const struct virtio_device_id *id_table;
	const unsigned int *feature_table, *feature_table_legacy;
	unsigned int feature_table_size, feature_table_size_legacy;
	int (*validate)(struct virtio_device *vdev);
	int (*probe)(struct virtio_device *vdev);
	void (*remove)(struct virtio_device *vdev);
	void (*shutdown)(struct virtio_device *vdev);
	void (*config_changed)(struct virtio_device *vdev);
	int (*freeze)(struct virtio_device *vdev);
	int (*restore)(struct virtio_device *vdev);
};

int register_virtio_driver(struct virtio_driver *driver);
void unregister_virtio_driver(struct virtio_driver *driver);
#define virtio_bus_name(vdev) dev_name(&(vdev)->dev)

static inline bool virtio_has_feature(const struct virtio_device *vdev, unsigned int bit)
{
	return bit < 64 && (vdev->features >> bit) & 1;
}
static inline void __virtio_clear_bit(struct virtio_device *vdev, unsigned int bit)
{
	if (bit < 64)
		vdev->features &= ~BIT_ULL(bit);
}
void virtio_device_ready(struct virtio_device *vdev);
void virtio_reset_device(struct virtio_device *vdev);
/* Reports a change of the configuration, or keeps it until the driver wants to hear of it. */
void virtio_config_changed(struct virtio_device *vdev);
void virtio_config_driver_enable(struct virtio_device *vdev);
void virtio_config_driver_disable(struct virtio_device *vdev);

/* Only modern devices: their fields are little-endian, like both targets. */
#define virtio_is_little_endian(vdev) ((void)(vdev), true)
#define virtio16_to_cpu(vdev, x) ((void)(vdev), (u16)(x))
#define virtio32_to_cpu(vdev, x) ((void)(vdev), (u32)(x))
#define cpu_to_virtio16(vdev, x) ((void)(vdev), (__virtio16)(x))
#define cpu_to_virtio32(vdev, x) ((void)(vdev), (__virtio32)(x))
#define cpu_to_virtio64(vdev, x) ((void)(vdev), (__virtio64)(x))
#define ll_cread(vdev, type, offset) \
	({ type value_; (vdev)->config->get(vdev, offset, &value_, sizeof(value_)); value_; })
#define virtio_cread8(vdev, offset) ll_cread(vdev, u8, offset)
#define virtio_cread16(vdev, offset) ll_cread(vdev, u16, offset)
#define virtio_cread32(vdev, offset) ll_cread(vdev, u32, offset)
#define virtio_cread_bytes(vdev, offset, to, size) (vdev)->config->get(vdev, offset, to, size)
#define virtio_cread_le(vdev, type, member, to) \
	((void)(*(to) = ll_cread(vdev, __typeof__(((type *)0)->member), offsetof(type, member))))
#define virtio_cread_feature(vdev, bit, type, member, to) \
	({ int result_ = -ENOENT; \
	   if (virtio_has_feature(vdev, bit)) { virtio_cread_le(vdev, type, member, to); result_ = 0; } result_; })
#define virtio_cwrite_le(vdev, type, member, from) \
	({ const __typeof__(((type *)0)->member) value_ = *(from); \
	   (vdev)->config->set(vdev, offsetof(type, member), &value_, sizeof(value_)); })
#define virtio_get_shm_region(vdev, region, id) \
	((vdev)->config->get_shm_region && (vdev)->config->get_shm_region(vdev, region, id))
/* Buffers always go through addresses for the device. */
#define virtio_has_dma_quirk(vdev) ((void)(vdev), false)
bool is_virtio_device(const struct device *dev);
#define virtio_cwrite8(vdev, offset, value) ((void)(vdev), (void)(offset), (void)(value), ll_refuse("virtio_cwrite8"))
void ll_refuse(const char *name) __noreturn;

int virtio_find_vqs(struct virtio_device *vdev, unsigned int count, struct virtqueue *queues[],
		    struct virtqueue_info info[], struct irq_affinity *affinity);
/* Zero or a negative error. The caller's cookie comes back with the completed buffer. */
int virtqueue_add_sgs(struct virtqueue *queue, struct scatterlist *lists[], unsigned int out, unsigned int in,
		      void *cookie, gfp_t flags);
int virtqueue_add_outbuf(struct virtqueue *queue, struct scatterlist *list, unsigned int count, void *cookie,
			 gfp_t flags);
int virtqueue_add_inbuf(struct virtqueue *queue, struct scatterlist *list, unsigned int count, void *cookie,
			gfp_t flags);
int virtqueue_add_outbuf_premapped(struct virtqueue *queue, struct scatterlist *list, unsigned int count,
				   void *cookie, gfp_t flags);
int virtqueue_add_inbuf_premapped(struct virtqueue *queue, struct scatterlist *list, unsigned int count,
				  void *cookie, void *context, gfp_t flags);
void *virtqueue_get_buf_ctx(struct virtqueue *queue, unsigned int *length, void **context);
void *virtqueue_get_buf(struct virtqueue *queue, unsigned int *length);
void *virtqueue_detach_unused_buf(struct virtqueue *queue);
bool virtqueue_kick_prepare(struct virtqueue *queue);
bool virtqueue_notify(struct virtqueue *queue);
bool virtqueue_kick(struct virtqueue *queue);
void virtqueue_disable_cb(struct virtqueue *queue);
unsigned int virtqueue_enable_cb_prepare(struct virtqueue *queue);
bool virtqueue_enable_cb(struct virtqueue *queue);
bool virtqueue_enable_cb_delayed(struct virtqueue *queue);
bool virtqueue_poll(struct virtqueue *queue, unsigned int seen);
bool virtqueue_is_broken(const struct virtqueue *queue);
#define virtqueue_get_vring_size(queue) ((queue)->num_max)
int virtqueue_resize(struct virtqueue *queue, u32 size, void (*recycle)(struct virtqueue *queue, void *cookie),
		     void (*done)(struct virtqueue *queue));
int virtqueue_reset(struct virtqueue *queue, void (*recycle)(struct virtqueue *queue, void *cookie),
		    void (*done)(struct virtqueue *queue));
#define virtqueue_set_affinity(queue, mask) ((void)(queue), (void)(mask), 0)
#define virtqueue_dma_dev(queue) ((struct device *)&(queue)->vdev->dev)

/*
 * With leased queues a "device address" is the domain's own address of the buffer. The device never
 * sees it: contents are copied when a buffer is handed over and comes back.
 */
dma_addr_t virtqueue_map_single_attrs(const struct virtqueue *queue, void *data, size_t size,
				      enum dma_data_direction direction, unsigned long attributes);
void virtqueue_unmap_single_attrs(const struct virtqueue *queue, dma_addr_t address, size_t size,
				  enum dma_data_direction direction, unsigned long attributes);
#define virtqueue_map_mapping_error(queue, address) ((void)(queue), !(address) || (address) == ~(dma_addr_t)0)
#define virtqueue_map_need_sync(queue, address) ((void)(queue), (void)(address), false)
#define virtqueue_map_sync_single_range_for_cpu(queue, address, offset, size, direction) \
	((void)(queue), (void)(address), (void)(offset), (void)(size), (void)(direction))

#endif
