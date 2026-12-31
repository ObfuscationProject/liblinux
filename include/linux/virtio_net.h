/* SPDX-License-Identifier: MIT */
/* Between packet buffers and the header in front of every virtio frame. */
#ifndef LL_LINUX_VIRTIO_NET_H
#define LL_LINUX_VIRTIO_NET_H
#include <ll/virtio.h>
#include <ll/skb.h>
#include <uapi/linux/virtio_net.h>

/* Zero, or -EINVAL for a header that does not fit the packet. */
int virtio_net_hdr_tnl_from_skb(const struct sk_buff *skb, struct virtio_net_hdr_v1_hash_tunnel *header,
				bool tunnel, bool little_endian, int vlan_bytes, bool data_valid, bool header_length);
int virtio_net_hdr_tnl_to_skb(struct sk_buff *skb, const struct virtio_net_hdr_v1_hash_tunnel *header,
			      bool ethernet, bool tunnel, bool tunnel_csum, bool little_endian);
int virtio_net_handle_csum_offload(struct sk_buff *skb, const struct virtio_net_hdr *header, bool tunnel_csum);
#endif
