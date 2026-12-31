/* SPDX-License-Identifier: MIT */
/* Packet buffers: a linear part, page fragments, and shared information after the linear part. */
#ifndef LL_SKB_H
#define LL_SKB_H

#include "mem.h"

#define MAX_SKB_FRAGS 17
#define NET_SKB_PAD 64
#define NET_IP_ALIGN 0
#define ETH_ZLEN 60
#define ETH_FCS_LEN 4
#define VLAN_ETH_HLEN 18
#define VLAN_ETH_FRAME_LEN 1518
#define VLAN_N_VID 4096
#define VLAN_PRIO_SHIFT 13
#define VLAN_PRIO_MASK 0xe000
#define VLAN_VID_MASK 0x0fff
#define ETH_ALEN 6
#define ETH_HLEN 14
#define ETH_DATA_LEN 1500
#define ETH_FRAME_LEN 1514
#define ETH_MIN_MTU 68
#define ETH_MAX_MTU 0xffffu
#define ETH_GSTRING_LEN 32
#define VLAN_HLEN 4
#define ETH_P_IP 0x0800
#define ETH_P_IPV6 0x86dd
#define ETH_P_8021Q 0x8100
#define ETH_P_1588 0x88f7
#define ETH_P_802_3 0x0001
#define ETH_P_802_2 0x0004

struct ethhdr {
	u8 h_dest[ETH_ALEN], h_source[ETH_ALEN];
	__be16 h_proto;
} __packed;

typedef struct skb_frag {
	struct page *page;
	u32 len, offset;
} skb_frag_t;

#define SKB_GSO_TCPV4 BIT(0)
#define SKB_GSO_DODGY BIT(1)
#define SKB_GSO_TCP_ECN BIT(2)
#define SKB_GSO_TCPV6 BIT(4)
#define SKB_GSO_UDP_L4 BIT(17)

struct sk_buff;
/* When a device sent or received a frame, and how a driver marks one that waits for it. */
struct skb_shared_hwtstamps {
	ktime_t hwtstamp;
};
#define SKBTX_HW_TSTAMP BIT(0)
#define SKBTX_IN_PROGRESS BIT(2)

struct skb_shared_info {
	u8 nr_frags, flags, tx_flags;
	struct skb_shared_hwtstamps hwtstamps;
	u16 gso_size, gso_segs;
	u32 gso_type;
	u32 xdp_frags_size;
	/* Never used here: a frame is one buffer with its fragments. */
	struct sk_buff *frag_list;
	skb_frag_t frags[MAX_SKB_FRAGS];
};

#define CHECKSUM_NONE 0
#define CHECKSUM_UNNECESSARY 1
#define CHECKSUM_COMPLETE 2
#define CHECKSUM_PARTIAL 3

#define PACKET_HOST 0
#define PACKET_BROADCAST 1
#define PACKET_MULTICAST 2
#define PACKET_OTHERHOST 3

enum pkt_hash_types {
	PKT_HASH_TYPE_NONE,
	PKT_HASH_TYPE_L2,
	PKT_HASH_TYPE_L3,
	PKT_HASH_TYPE_L4,
};

struct net_device;
struct sk_buff {
	struct sk_buff *next;
	struct net_device *dev;
	char cb[48] __aligned(8);
	unsigned int len, data_len, truesize;
	u32 hash;
	u16 queue_mapping, network_header, transport_header, mac_header, csum_start, csum_offset, vlan_tci;
	__be16 protocol, vlan_proto;
	bool vlan_present, no_fcs;
	/* A frame of the native side, which waits for the news that it was sent. */
	bool native;
	ktime_t tstamp;
	__wsum csum;
	u8 ip_summed, csum_level, pkt_type, encapsulation;
	/* The linear part came from a page fragment and goes back with put_page. */
	bool head_frag;
	refcount_t users;
	unsigned int tail, end;
	unsigned char *head, *data;
};

#define SKB_DATA_ALIGN(x) ALIGN(x, L1_CACHE_BYTES)
#define SKB_WITH_OVERHEAD(x) ((x) - SKB_DATA_ALIGN(sizeof(struct skb_shared_info)))

struct sk_buff *alloc_skb(unsigned int size, gfp_t flags);
/* Takes over size bytes at data, whose end has room for the shared information. */
struct sk_buff *build_skb(void *data, unsigned int size);
void kfree_skb(struct sk_buff *skb);
#define consume_skb(skb) kfree_skb(skb)
#define dev_kfree_skb(skb) kfree_skb(skb)
#define dev_kfree_skb_any(skb) kfree_skb(skb)
#define dev_consume_skb_any(skb) kfree_skb(skb)
#define dev_kfree_skb_irq(skb) kfree_skb(skb)
#define napi_consume_skb(skb, budget) ((void)(budget), kfree_skb(skb))

#define skb_shinfo(skb) ((struct skb_shared_info *)((skb)->head + (skb)->end))
static inline unsigned char *skb_tail_pointer(const struct sk_buff *skb)
{
	return skb->head + skb->tail;
}
static inline unsigned int skb_headlen(const struct sk_buff *skb)
{
	return skb->len - skb->data_len;
}
static inline unsigned int skb_headroom(const struct sk_buff *skb)
{
	return (unsigned int)(skb->data - skb->head);
}
static inline int skb_tailroom(const struct sk_buff *skb)
{
	return skb->data_len ? 0 : (int)(skb->end - skb->tail);
}
void skb_reserve(struct sk_buff *skb, int size);
void *skb_put(struct sk_buff *skb, unsigned int size);
void *__skb_put(struct sk_buff *skb, unsigned int size);
void *skb_put_data(struct sk_buff *skb, const void *data, unsigned int size);
void *__skb_push(struct sk_buff *skb, unsigned int size);
void *__skb_pull(struct sk_buff *skb, unsigned int size);
/* Cuts a buffer to length, or fills a short one with zeros. */
void skb_trim(struct sk_buff *skb, unsigned int length);
int pskb_trim(struct sk_buff *skb, unsigned int length);
int skb_put_padto(struct sk_buff *skb, unsigned int length);
/* Makes the first size bytes linear. */
void *__pskb_pull_tail(struct sk_buff *skb, int more);
static inline bool pskb_may_pull(struct sk_buff *skb, unsigned int size)
{
	return size <= skb_headlen(skb) || (size <= skb->len && __pskb_pull_tail(skb, (int)(size - skb_headlen(skb))));
}
static inline struct sk_buff *skb_get(struct sk_buff *skb)
{
	refcount_inc(&skb->users);
	return skb;
}
#define skb_copy_to_linear_data(skb, from, size) ((void)memcpy((skb)->data, from, size))
#define skb_copy_to_linear_data_offset(skb, offset, from, size) ((void)memcpy((skb)->data + (offset), from, size))
struct sk_buff *ll_netdev_alloc_skb(struct net_device *dev, unsigned int size, gfp_t flags);
#define __netdev_alloc_skb_ip_align(dev, size, flags) ll_netdev_alloc_skb(dev, size, flags)
#define netdev_alloc_skb_ip_align(dev, size) ll_netdev_alloc_skb(dev, size, GFP_ATOMIC)
#define netdev_alloc_skb(dev, size) ll_netdev_alloc_skb(dev, size, GFP_ATOMIC)
/* Buffers are never cloned here. */
#define skb_cow_head(skb, room) ((void)(room), (void)(skb), 0)
#define skb_header_cloned(skb) ((void)(skb), 0)
#define skb_is_gso(skb) (skb_shinfo(skb)->gso_size != 0)
#define skb_is_gso_v6(skb) ((skb_shinfo(skb)->gso_type & SKB_GSO_TCPV6) != 0)
#define skb_checksum_none_assert(skb) ((void)((skb)->ip_summed = CHECKSUM_NONE))
#define skb_checksum_start(skb) ((skb)->head + (skb)->csum_start)
#define skb_txtime_consumed(skb) ((void)((skb)->tstamp = 0))
bool skb_csum_is_sctp(const struct sk_buff *skb);
int skb_checksum_help(struct sk_buff *skb);
#define skb_checksum_start_offset(skb) ((int)(skb)->csum_start - (int)skb_headroom(skb))
#define skb_hwtstamps(skb) (&skb_shinfo(skb)->hwtstamps)
#define skb_tstamp_tx(skb, stamps) ((void)(skb), (void)(stamps))

#define skb_frag_page(frag) ((frag)->page)
#define skb_frag_size(frag) ((frag)->len)
#define skb_frag_off(frag) ((frag)->offset)
#define skb_frag_address(frag) ((char *)page_address((frag)->page) + (frag)->offset)
static inline void skb_frag_fill_page_desc(skb_frag_t *frag, struct page *page, int offset, int size)
{
	frag->page = page;
	frag->offset = (u32)offset;
	frag->len = (u32)size;
}
#define skb_fill_page_desc(skb, index, page, offset, size) \
	((void)(skb_shinfo(skb)->nr_frags = (u8)((index) + 1)), \
	 skb_frag_fill_page_desc(&skb_shinfo(skb)->frags[index], page, offset, size))
#define skb_frag_dma_map(dev, frag, start, size, direction) \
	dma_map_page(dev, (frag)->page, (frag)->offset + (start), size, direction)
void skb_add_rx_frag(struct sk_buff *skb, int index, struct page *page, int offset, int size, unsigned int truesize);
void skb_coalesce_rx_frag(struct sk_buff *skb, int index, int size, unsigned int truesize);
bool skb_can_coalesce(struct sk_buff *skb, int index, const struct page *page, int offset);
int skb_copy_bits(const struct sk_buff *skb, int offset, void *to, int size);
int skb_to_sgvec(struct sk_buff *skb, struct scatterlist *list, int offset, int size);

#define skb_get_queue_mapping(skb) ((skb)->queue_mapping)
#define skb_set_queue_mapping(skb, queue) ((void)((skb)->queue_mapping = (u16)(queue)))
#define skb_record_rx_queue(skb, queue) ((void)((skb)->queue_mapping = (u16)((queue) + 1)))
static inline void skb_set_hash(struct sk_buff *skb, u32 hash, enum pkt_hash_types type)
{
	skb->hash = type == PKT_HASH_TYPE_NONE ? 0 : hash;
}
#define skb_set_network_header(skb, offset) \
	((void)((skb)->network_header = (u16)((skb)->data - (skb)->head + (offset))))
#define skb_reset_mac_header(skb) ((void)((skb)->mac_header = (u16)((skb)->data - (skb)->head)))
#define skb_metadata_set(skb, size) BUG_ON((size) != 0)

#define skb_reset_network_header(skb) ((void)((skb)->network_header = (u16)((skb)->data - (skb)->head)))
#define skb_reset_transport_header(skb) ((void)((skb)->transport_header = (u16)((skb)->data - (skb)->head)))

/* A tag that the device took off a received frame. The native side gets it back in the frame. */
#define skb_vlan_tag_present(skb) ((skb)->vlan_present)
#define skb_vlan_tag_get(skb) ((skb)->vlan_tci)
#define __vlan_hwaccel_put_tag(skb, protocol, tag) \
	((void)((skb)->vlan_proto = (protocol), (skb)->vlan_tci = (tag), (skb)->vlan_present = true))
#define vlan_get_protocol(skb) ((skb)->protocol)

/* No sockets, routes, connection tracking or time stamps on this side of the exchange. */
#define skb_orphan(skb) ((void)(skb))
#define skb_dst_drop(skb) ((void)(skb))
#define nf_reset_ct(skb) ((void)(skb))
#define skb_tx_timestamp(skb) ((void)(skb))
#define skb_orphan_frags(skb, flags) ((void)(skb), (void)(flags), 0)

__be16 eth_type_trans(struct sk_buff *skb, struct net_device *dev);

#endif
