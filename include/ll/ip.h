/* SPDX-License-Identifier: MIT */
/*
 * Headers above Ethernet, for drivers that let their device compute checksums or cut segments.
 * The native side hands over complete frames, so only a frame's headers are ever read here.
 */
#ifndef LL_IP_H
#define LL_IP_H

#include "skb.h"

#define IPPROTO_TCP 6
#define IPPROTO_UDP 17

struct in6_addr {
	u8 s6_addr[16];
};
struct iphdr {
	u8 ihl : 4, version : 4;
	u8 tos;
	__be16 tot_len, id, frag_off;
	u8 ttl, protocol;
	__sum16 check;
	__be32 saddr, daddr;
};
struct ipv6hdr {
	u8 priority : 4, version : 4;
	u8 flow_lbl[3];
	__be16 payload_len;
	u8 nexthdr, hop_limit;
	struct in6_addr saddr, daddr;
};
struct tcphdr {
	__be16 source, dest;
	__be32 seq, ack_seq;
	union {
		u16 flags;
		struct { u16 reserved : 4, doff : 4, control : 8; };
	};
	__be16 window;
	__sum16 check;
	__be16 urg_ptr;
};
struct sctphdr {
	__be16 source, dest;
	__be32 vtag;
	__le32 checksum;
};
struct udphdr {
	__be16 source, dest, len;
	__sum16 check;
};

#define skb_network_header(skb) ((skb)->head + (skb)->network_header)
#define skb_transport_header(skb) ((skb)->head + (skb)->transport_header)
#define skb_network_offset(skb) ((int)(skb_network_header(skb) - (skb)->data))
#define skb_transport_offset(skb) ((int)(skb_transport_header(skb) - (skb)->data))
#define ip_hdr(skb) ((struct iphdr *)skb_network_header(skb))
#define ipv6_hdr(skb) ((struct ipv6hdr *)skb_network_header(skb))
#define tcp_hdr(skb) ((struct tcphdr *)skb_transport_header(skb))
#define udp_hdr(skb) ((struct udphdr *)skb_transport_header(skb))

/* Segments and checksums that the native side never asks for. */
__sum16 csum_fold(__wsum sum);
__wsum csum_partial(const void *data, int length, __wsum sum);
void csum_replace_by_diff(__sum16 *check, __wsum diff);
unsigned int skb_tcp_all_headers(const struct sk_buff *skb);
void tcp_v6_gso_csum_prep(struct sk_buff *skb);
__sum16 csum_tcpudp_magic(__be32 source, __be32 target, u32 length, u8 protocol, __wsum sum);
__sum16 csum_ipv6_magic(const struct in6_addr *source, const struct in6_addr *target, u32 length, u8 protocol,
			__wsum sum);

#endif
