/* SPDX-License-Identifier: MIT */
/* Packet buffers: a linear part, page fragments, and shared information after the linear part. */
#ifndef LL_SKB_H
#define LL_SKB_H

#include "mem.h"

#define MAX_SKB_FRAGS 17
#define NET_SKB_PAD 64
#define NET_IP_ALIGN 0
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
struct skb_shared_info {
	u8 nr_frags, flags;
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
	u16 queue_mapping, network_header, mac_header, csum_start, csum_offset;
	__be16 protocol;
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
/* Buffers are never cloned here. */
#define skb_header_cloned(skb) ((void)(skb), 0)
#define skb_is_gso(skb) (skb_shinfo(skb)->gso_size != 0)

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

/* No sockets, routes, connection tracking or time stamps on this side of the exchange. */
#define skb_orphan(skb) ((void)(skb))
#define skb_dst_drop(skb) ((void)(skb))
#define nf_reset_ct(skb) ((void)(skb))
#define skb_tx_timestamp(skb) ((void)(skb))
#define skb_orphan_frags(skb, flags) ((void)(skb), (void)(flags), 0)

__be16 eth_type_trans(struct sk_buff *skb, struct net_device *dev);

#endif
