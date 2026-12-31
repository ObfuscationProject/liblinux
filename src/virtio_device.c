/* SPDX-License-Identifier: MIT */
/* The one virtio driver and its device, whatever transport is behind it. */
#include "runtime.h"
#include "virtio.h"
#include <linux/virtio_net.h>

static struct virtio_driver *driver;

void virtio_config_changed(struct virtio_device *vdev)
{
	if (!vdev->config_enabled) {
		vdev->config_pending = true;
		return;
	}
	if (driver && driver->config_changed)
		driver->config_changed(vdev);
}

void virtio_config_driver_enable(struct virtio_device *vdev)
{
	vdev->config_enabled = true;
	if (vdev->config_pending) {
		vdev->config_pending = false;
		virtio_config_changed(vdev);
	}
}

void virtio_config_driver_disable(struct virtio_device *vdev)
{
	vdev->config_enabled = false;
}

static bool matches(const struct virtio_driver *next, const struct virtio_device *vdev)
{
	for (const struct virtio_device_id *id = next->id_table; id->device; ++id)
		if (id->device == vdev->id.device && (id->vendor == VIRTIO_DEV_ANY_ID || id->vendor == vdev->id.vendor))
			return true;
	return false;
}

int register_virtio_driver(struct virtio_driver *next)
{
	struct virtio_device *vdev;
	u64 known = BIT_ULL(32);
	int result;

	if (driver)
		return -EBUSY;
	vdev = ll_virtio_find();
	if (!vdev)
		return 0;
	if (!matches(next, vdev)) {
		ll_virtio_release(vdev);
		return 0;
	}
	for (unsigned int i = 0; i < next->feature_table_size; ++i)
		if (next->feature_table[i] < 64)
			known |= BIT_ULL(next->feature_table[i]);
	vdev->dev.driver = &next->driver;
	driver = next;
	result = ll_virtio_negotiate(vdev, known);
	if (!result && next->validate)
		result = next->validate(vdev);
	if (!result)
		result = ll_virtio_accept(vdev);
	if (!result)
		result = next->probe(vdev);
	if (result) {
		ll_log("the driver's probe answered %d", result);
		ll_release_managed(&vdev->dev);
		ll_virtio_release(vdev);
		driver = NULL;
		return result;
	}
	virtio_device_ready(vdev);
	return 0;
}

void unregister_virtio_driver(struct virtio_driver *old)
{
	struct virtio_device *vdev = ll_virtio_find();

	if (!vdev || driver != old)
		return;
	if (old->remove)
		old->remove(vdev);
	ll_release_managed(&vdev->dev);
	ll_virtio_release(vdev);
	driver = NULL;
}

/* The domain negotiates no offloads, so every header must describe a complete plain frame. */
int virtio_net_hdr_tnl_from_skb(const struct sk_buff *skb, struct virtio_net_hdr_v1_hash_tunnel *header,
				bool tunnel, bool little_endian, int vlan_bytes, bool data_valid, bool header_length)
{
	(void)little_endian, (void)vlan_bytes, (void)data_valid, (void)header_length;
	if (tunnel || skb->ip_summed == CHECKSUM_PARTIAL || skb_is_gso(skb))
		return -EINVAL;
	memset(&header->hash_hdr.hdr, 0, sizeof(header->hash_hdr.hdr));
	return 0;
}

int virtio_net_hdr_tnl_to_skb(struct sk_buff *skb, const struct virtio_net_hdr_v1_hash_tunnel *header,
			      bool ethernet, bool tunnel, bool tunnel_csum, bool little_endian)
{
	const struct virtio_net_hdr_v1 *plain = &header->hash_hdr.hdr;

	(void)skb, (void)ethernet, (void)tunnel_csum, (void)little_endian;
	return tunnel || plain->gso_type != VIRTIO_NET_HDR_GSO_NONE || plain->flags & VIRTIO_NET_HDR_F_NEEDS_CSUM
		? -EINVAL : 0;
}

int virtio_net_handle_csum_offload(struct sk_buff *skb, const struct virtio_net_hdr *header, bool tunnel_csum)
{
	(void)tunnel_csum;
	if (header->flags & VIRTIO_NET_HDR_F_NEEDS_CSUM)
		return -EINVAL;
	if (header->flags & VIRTIO_NET_HDR_F_DATA_VALID)
		skb->ip_summed = CHECKSUM_UNNECESSARY;
	return 0;
}
