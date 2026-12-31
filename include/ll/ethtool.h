/* SPDX-License-Identifier: MIT */
/* Settings and statistics of a network device, as far as its driver's table names them. */
#ifndef LL_ETHTOOL_H
#define LL_ETHTOOL_H

#include "net.h"

#define ETH_SS_STATS 1
#define SPEED_UNKNOWN (-1)
#define DUPLEX_HALF 0
#define DUPLEX_FULL 1
#define DUPLEX_UNKNOWN 0xff
#define PORT_OTHER 0xff
#define ETHTOOL_COALESCE_USECS BIT(0)
#define ETHTOOL_COALESCE_MAX_FRAMES BIT(1)
#define ETHTOOL_COALESCE_USE_ADAPTIVE_RX BIT(2)
#define ETH_RSS_HASH_NO_CHANGE 0
#define ETH_RSS_HASH_TOP 1

/* Kinds of traffic, and the header fields a hash covers. */
enum {
	TCP_V4_FLOW = 1,
	UDP_V4_FLOW,
	TCP_V6_FLOW,
	UDP_V6_FLOW,
	IPV4_FLOW,
	IPV6_FLOW,
};
#define RXH_IP_SRC BIT(0)
#define RXH_IP_DST BIT(1)
#define RXH_L4_B_0_1 BIT(2)
#define RXH_L4_B_2_3 BIT(3)
#define RXH_DISCARD BIT(4)

struct ethtool_drvinfo {
	char driver[32], version[32], bus_info[32];
};
struct ethtool_ringparam {
	u32 rx_max_pending, rx_mini_max_pending, rx_jumbo_max_pending, tx_max_pending;
	u32 rx_pending, rx_mini_pending, rx_jumbo_pending, tx_pending;
};
struct kernel_ethtool_ringparam {
	u32 rx_buf_len;
};
struct ethtool_channels {
	u32 max_rx, max_tx, max_other, max_combined, rx_count, tx_count, other_count, combined_count;
};
struct ethtool_coalesce {
	u32 rx_coalesce_usecs, rx_max_coalesced_frames, tx_coalesce_usecs, tx_max_coalesced_frames;
	u32 use_adaptive_rx_coalesce;
};
struct kernel_ethtool_coalesce {
	u8 use_cqe_mode_tx, use_cqe_mode_rx;
};
struct ethtool_stats {
	u32 n_stats;
};
struct ethtool_link_ksettings {
	struct {
		u32 speed;
		u8 duplex, port;
	} base;
};
struct ethtool_rxfh_param {
	u8 hfunc;
	u32 indir_size, key_size;
	u32 *indir;
	u8 *key;
};
struct ethtool_rxfh_fields {
	u32 data, flow_type;
};
struct kernel_ethtool_ts_info;

struct ethtool_ops {
	u32 supported_coalesce_params;
	void (*get_drvinfo)(struct net_device *dev, struct ethtool_drvinfo *info);
	u32 (*get_link)(struct net_device *dev);
	void (*get_ringparam)(struct net_device *dev, struct ethtool_ringparam *ring,
			      struct kernel_ethtool_ringparam *more, struct netlink_ext_ack *ack);
	int (*set_ringparam)(struct net_device *dev, struct ethtool_ringparam *ring,
			     struct kernel_ethtool_ringparam *more, struct netlink_ext_ack *ack);
	void (*get_strings)(struct net_device *dev, u32 set, u8 *text);
	int (*get_sset_count)(struct net_device *dev, int set);
	void (*get_ethtool_stats)(struct net_device *dev, struct ethtool_stats *stats, u64 *data);
	int (*set_channels)(struct net_device *dev, struct ethtool_channels *channels);
	void (*get_channels)(struct net_device *dev, struct ethtool_channels *channels);
	int (*get_ts_info)(struct net_device *dev, struct kernel_ethtool_ts_info *info);
	int (*get_link_ksettings)(struct net_device *dev, struct ethtool_link_ksettings *settings);
	int (*set_link_ksettings)(struct net_device *dev, const struct ethtool_link_ksettings *settings);
	int (*set_coalesce)(struct net_device *dev, struct ethtool_coalesce *settings,
			    struct kernel_ethtool_coalesce *more, struct netlink_ext_ack *ack);
	int (*get_coalesce)(struct net_device *dev, struct ethtool_coalesce *settings,
			    struct kernel_ethtool_coalesce *more, struct netlink_ext_ack *ack);
	int (*set_per_queue_coalesce)(struct net_device *dev, u32 queue, struct ethtool_coalesce *settings);
	int (*get_per_queue_coalesce)(struct net_device *dev, u32 queue, struct ethtool_coalesce *settings);
	u32 (*get_rxfh_key_size)(struct net_device *dev);
	u32 (*get_rxfh_indir_size)(struct net_device *dev);
	int (*get_rxfh)(struct net_device *dev, struct ethtool_rxfh_param *settings);
	int (*set_rxfh)(struct net_device *dev, struct ethtool_rxfh_param *settings, struct netlink_ext_ack *ack);
	int (*get_rxfh_fields)(struct net_device *dev, struct ethtool_rxfh_fields *fields);
	int (*set_rxfh_fields)(struct net_device *dev, const struct ethtool_rxfh_fields *fields,
			       struct netlink_ext_ack *ack);
	u32 (*get_rx_ring_count)(struct net_device *dev);
};

u32 ethtool_op_get_link(struct net_device *dev);
int ethtool_op_get_ts_info(struct net_device *dev, struct kernel_ethtool_ts_info *info);
void ethtool_sprintf(u8 **text, const char *format, ...) __printf(2, 3);
int ethtool_virtdev_set_link_ksettings(struct net_device *dev, const struct ethtool_link_ksettings *settings,
				       u32 *speed, u8 *duplex);
#define ethtool_validate_speed(speed) ((speed) <= 0x7fffffffu || (speed) == (u32)SPEED_UNKNOWN)
#define ethtool_validate_duplex(duplex) \
	((duplex) == DUPLEX_HALF || (duplex) == DUPLEX_FULL || (duplex) == DUPLEX_UNKNOWN)
#define ethtool_rxfh_indir_default(index, rings) ((index) % (rings))
void netdev_rss_key_fill(void *key, size_t size);

struct netdev_queue_stats_rx {
	u64 packets, bytes, alloc_fail, hw_drops, hw_drop_overruns, csum_unnecessary, csum_none, csum_bad;
	u64 hw_gro_packets, hw_gro_bytes, hw_gro_wire_packets, hw_gro_wire_bytes, hw_drop_ratelimits;
};
struct netdev_queue_stats_tx {
	u64 packets, bytes, hw_drops, hw_drop_errors, csum_none, needs_csum;
	u64 hw_gso_packets, hw_gso_bytes, hw_gso_wire_packets, hw_gso_wire_bytes, hw_drop_ratelimits, stop, wake;
};
struct netdev_stat_ops {
	void (*get_queue_stats_rx)(struct net_device *dev, int queue, struct netdev_queue_stats_rx *stats);
	void (*get_queue_stats_tx)(struct net_device *dev, int queue, struct netdev_queue_stats_tx *stats);
	void (*get_base_stats)(struct net_device *dev, struct netdev_queue_stats_rx *rx, struct netdev_queue_stats_tx *tx);
};
void netdev_stat_queue_sum(struct net_device *dev, int rx_start, int rx_end, struct netdev_queue_stats_rx *rx,
			   int tx_start, int tx_end, struct netdev_queue_stats_tx *tx);

#endif
