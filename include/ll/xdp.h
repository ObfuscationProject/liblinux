/* SPDX-License-Identifier: MIT */
/*
 * A driver can describe receive queues and buffers even without a packet program.
 * Attaching programs and supplying user-owned packet memory are outside the exchange.
 */
#ifndef LL_XDP_H
#define LL_XDP_H

#include "net.h"

struct bpf_prog_aux {
	bool xdp_has_frags;
};
struct bpf_prog {
	struct bpf_prog_aux *aux;
};

enum xdp_action {
	XDP_ABORTED,
	XDP_DROP,
	XDP_PASS,
	XDP_TX,
	XDP_REDIRECT,
};
#define XDP_WAKEUP_RX BIT(0)
#define XDP_WAKEUP_TX BIT(1)
#define XDP_PACKET_HEADROOM 256
#define XDP_XMIT_FLUSH BIT(0)
#define XDP_XMIT_FLAGS_MASK XDP_XMIT_FLUSH
#define NETDEV_XDP_ACT_BASIC BIT(0)
#define NETDEV_XDP_ACT_REDIRECT BIT(1)
#define NETDEV_XDP_ACT_XSK_ZEROCOPY BIT(2)
#define NETDEV_XDP_ACT_RX_SG BIT(3)

enum xdp_mem_type {
	MEM_TYPE_PAGE_SHARED,
	MEM_TYPE_XSK_BUFF_POOL,
};
struct xdp_rxq_info {
	struct net_device *dev;
	bool shared_pages;
	bool registered;
};
struct xdp_buff {
	void *data, *data_end, *data_meta, *data_hard_start;
	struct xdp_rxq_info *rxq;
	u32 frame_sz, flags;
};
struct xdp_frame {
	void *data;
	u32 len, headroom;
	struct net_device *dev_rx;
};
struct xdp_desc {
	u64 addr;
	u32 len, options;
};
struct xdp_md;

enum xdp_rss_hash_type {
	XDP_RSS_TYPE_NONE,
	XDP_RSS_TYPE_L3_IPV4,
	XDP_RSS_TYPE_L3_IPV6,
	XDP_RSS_TYPE_L3_IPV6_EX,
	XDP_RSS_TYPE_L4_IPV4_TCP,
	XDP_RSS_TYPE_L4_IPV4_UDP,
	XDP_RSS_TYPE_L4_IPV6_TCP,
	XDP_RSS_TYPE_L4_IPV6_TCP_EX,
	XDP_RSS_TYPE_L4_IPV6_UDP,
	XDP_RSS_TYPE_L4_IPV6_UDP_EX,
};
struct xdp_metadata_ops {
	int (*xmo_rx_hash)(const struct xdp_md *context, u32 *hash, enum xdp_rss_hash_type *type);
};

enum bpf_netdev_command {
	XDP_SETUP_PROG,
	XDP_SETUP_XSK_POOL,
};
struct netdev_bpf {
	enum bpf_netdev_command command;
	struct bpf_prog *prog;
	struct netlink_ext_ack *extack;
	struct {
		struct xsk_buff_pool *pool;
		u16 queue_id;
	} xsk;
};
struct xsk_buff_pool {
	struct device *dev;
	struct xdp_desc *tx_descs;
	unsigned int heads_cnt;
};

#define LL_NO_XDP(name) ({ ll_refuse(name); })
#define LL_NO_XDP_VALUE(type, name) ({ ll_refuse(name); (type)0; })

#define bpf_prog_add(prog, count) ((void)(prog), (void)(count), LL_NO_XDP("bpf_prog_add"))
#define bpf_prog_sub(prog, count) ((void)(prog), (void)(count), LL_NO_XDP("bpf_prog_sub"))
#define bpf_prog_put(prog) ((void)(prog), LL_NO_XDP("bpf_prog_put"))
u32 bpf_prog_run_xdp(const struct bpf_prog *prog, struct xdp_buff *xdp);
#define bpf_warn_invalid_xdp_action(net, prog, action) ((void)(action), LL_NO_XDP("bpf_warn_invalid_xdp_action"))
#define trace_xdp_exception(net, prog, action) ((void)(action), LL_NO_XDP("trace_xdp_exception"))

/* A driver registers its receive queues whether or not a program is attached. */
#define xdp_rxq_info_is_reg(info) ((info)->registered)
#define xdp_rxq_info_unreg_mem_model(info) ((void)((info)->shared_pages = false))
#define xdp_buff_clear_frags_flag(xdp) ((void)((xdp)->flags &= ~1u))
int xdp_rxq_info_reg(struct xdp_rxq_info *info, struct net_device *dev, u32 queue, unsigned int napi);
int xdp_rxq_info_reg_mem_model(struct xdp_rxq_info *info, enum xdp_mem_type type, void *allocator);
void xdp_rxq_info_unreg(struct xdp_rxq_info *info);

#define xdp_features_set_redirect_target(net, frags) ((void)(net), (void)(frags), LL_NO_XDP("xdp_features_set"))
#define xdp_features_clear_redirect_target(net) ((void)(net), LL_NO_XDP("xdp_features_clear"))
#define xdp_do_flush() LL_NO_XDP("xdp_do_flush")
int xdp_do_redirect(struct net_device *dev, struct xdp_buff *xdp, const struct bpf_prog *prog);
void xdp_init_buff(struct xdp_buff *xdp, u32 size, struct xdp_rxq_info *queue);
void xdp_prepare_buff(struct xdp_buff *xdp, void *start, int headroom, int length, bool metadata);
struct xdp_frame *xdp_convert_buff_to_frame(struct xdp_buff *xdp);
void xdp_return_frame(struct xdp_frame *frame);
#define xdp_return_frame_rx_napi(frame) xdp_return_frame(frame)
bool xdp_buff_has_frags(const struct xdp_buff *xdp);
void xdp_buff_set_frags_flag(struct xdp_buff *xdp);
void xdp_buff_set_frag_pfmemalloc(struct xdp_buff *xdp);
u32 xdp_buff_get_skb_flags(const struct xdp_buff *xdp);
bool xdp_frame_has_frags(const struct xdp_frame *frame);
unsigned int xdp_get_frame_len(const struct xdp_frame *frame);
struct skb_shared_info *xdp_get_shared_info_from_buff(const struct xdp_buff *xdp);
struct skb_shared_info *xdp_get_shared_info_from_frame(const struct xdp_frame *frame);
void xdp_update_skb_frags_info(struct sk_buff *skb, u8 count, unsigned int size, unsigned int truesize, u32 flags);
#define xdp_data_hard_end(xdp) ((xdp)->data_hard_start + (xdp)->frame_sz - SKB_DATA_ALIGN(sizeof(struct skb_shared_info)))

#define xsk_get_pool_from_qid(dev, id) ((void)(dev), (void)(id), (struct xsk_buff_pool *)NULL)
void xsk_clear_rx_need_wakeup(struct xsk_buff_pool *pool);
void xsk_set_rx_need_wakeup(struct xsk_buff_pool *pool);
u32 xsk_pool_get_rx_frame_size(struct xsk_buff_pool *pool);
u32 xsk_pool_get_headroom(struct xsk_buff_pool *pool);
void xsk_pool_set_rxq_info(struct xsk_buff_pool *pool, struct xdp_rxq_info *info);
int xsk_pool_dma_map(struct xsk_buff_pool *pool, struct device *dev, unsigned long attributes);
void xsk_pool_dma_unmap(struct xsk_buff_pool *pool, unsigned long attributes);
u32 xsk_buff_alloc_batch(struct xsk_buff_pool *pool, struct xdp_buff **buffers, u32 count);
void xsk_buff_free(struct xdp_buff *xdp);
void xsk_buff_set_size(struct xdp_buff *xdp, u32 size);
void xsk_buff_dma_sync_for_cpu(struct xdp_buff *xdp);
dma_addr_t xsk_buff_xdp_get_dma(struct xdp_buff *xdp);
dma_addr_t xsk_buff_raw_get_dma(struct xsk_buff_pool *pool, u64 address);
void xsk_buff_raw_dma_sync_for_device(struct xsk_buff_pool *pool, dma_addr_t address, size_t size);
u32 xsk_tx_peek_release_desc_batch(struct xsk_buff_pool *pool, u32 count);
void xsk_tx_completed(struct xsk_buff_pool *pool, u32 count);
bool xsk_uses_need_wakeup(struct xsk_buff_pool *pool);
void xsk_set_tx_need_wakeup(struct xsk_buff_pool *pool);

#endif
