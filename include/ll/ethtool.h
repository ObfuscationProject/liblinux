/* SPDX-License-Identifier: MIT */
/* Settings and statistics of a network device, as far as its driver's table names them. */
#ifndef LL_ETHTOOL_H
#define LL_ETHTOOL_H

#include "net.h"

#define ETH_SS_TEST 0
#define ETH_SS_STATS 1
#define ETH_SS_PRIV_FLAGS 2
#define SPEED_10 10
#define SPEED_100 100
#define SPEED_1000 1000
#define SPEED_2500 2500
#define SPEED_UNKNOWN (-1)
#define DUPLEX_HALF 0
#define DUPLEX_FULL 1
#define DUPLEX_UNKNOWN 0xff
#define PORT_TP 0
#define PORT_FIBRE 3
#define PORT_OTHER 0xff
#define AUTONEG_DISABLE 0
#define AUTONEG_ENABLE 1
#define ETH_TP_MDI_INVALID 0
#define ETH_TP_MDI 1
#define ETH_TP_MDI_X 2
#define ETH_TP_MDI_AUTO 3
#define ETH_TEST_FL_OFFLINE BIT(0)
#define ETH_TEST_FL_FAILED BIT(1)
#define WAKE_PHY BIT(0)
#define WAKE_UCAST BIT(1)
#define WAKE_MCAST BIT(2)
#define WAKE_BCAST BIT(3)
#define WAKE_ARP BIT(4)
#define WAKE_MAGIC BIT(5)
#define WAKE_MAGICSECURE BIT(6)
#define WAKE_FILTER BIT(7)

/* What a port can do, by the number of its bit. */
enum {
	ETHTOOL_LINK_MODE_10baseT_Half_BIT,
	ETHTOOL_LINK_MODE_10baseT_Full_BIT,
	ETHTOOL_LINK_MODE_100baseT_Half_BIT,
	ETHTOOL_LINK_MODE_100baseT_Full_BIT,
	ETHTOOL_LINK_MODE_1000baseT_Half_BIT,
	ETHTOOL_LINK_MODE_1000baseT_Full_BIT,
	ETHTOOL_LINK_MODE_Autoneg_BIT,
	ETHTOOL_LINK_MODE_TP_BIT,
	ETHTOOL_LINK_MODE_FIBRE_BIT = 10,
	ETHTOOL_LINK_MODE_Pause_BIT = 13,
	ETHTOOL_LINK_MODE_Asym_Pause_BIT,
	ETHTOOL_LINK_MODE_2500baseX_Full_BIT = 15,
	ETHTOOL_LINK_MODE_1000baseKX_Full_BIT = 17,
	ETHTOOL_LINK_MODE_2500baseT_Full_BIT = 47,
	LL_LINK_MODES = 128,
};
#define LL_OLD_MODE(name) ((u32)BIT(ETHTOOL_LINK_MODE_##name##_BIT))
#define SUPPORTED_2500baseX_Full LL_OLD_MODE(2500baseX_Full)
#define SUPPORTED_1000baseKX_Full LL_OLD_MODE(1000baseKX_Full)
#define ADVERTISED_2500baseX_Full SUPPORTED_2500baseX_Full
#define ADVERTISED_1000baseKX_Full SUPPORTED_1000baseKX_Full
#define SUPPORTED_10baseT_Half LL_OLD_MODE(10baseT_Half)
#define SUPPORTED_10baseT_Full LL_OLD_MODE(10baseT_Full)
#define SUPPORTED_100baseT_Half LL_OLD_MODE(100baseT_Half)
#define SUPPORTED_100baseT_Full LL_OLD_MODE(100baseT_Full)
#define SUPPORTED_1000baseT_Half LL_OLD_MODE(1000baseT_Half)
#define SUPPORTED_1000baseT_Full LL_OLD_MODE(1000baseT_Full)
#define SUPPORTED_Autoneg LL_OLD_MODE(Autoneg)
#define SUPPORTED_TP LL_OLD_MODE(TP)
#define SUPPORTED_FIBRE LL_OLD_MODE(FIBRE)
#define SUPPORTED_Pause LL_OLD_MODE(Pause)
#define SUPPORTED_Asym_Pause LL_OLD_MODE(Asym_Pause)
#define ADVERTISED_10baseT_Half SUPPORTED_10baseT_Half
#define ADVERTISED_10baseT_Full SUPPORTED_10baseT_Full
#define ADVERTISED_100baseT_Half SUPPORTED_100baseT_Half
#define ADVERTISED_100baseT_Full SUPPORTED_100baseT_Full
#define ADVERTISED_1000baseT_Half SUPPORTED_1000baseT_Half
#define ADVERTISED_1000baseT_Full SUPPORTED_1000baseT_Full
#define ADVERTISED_Autoneg SUPPORTED_Autoneg
#define ADVERTISED_TP SUPPORTED_TP
#define ADVERTISED_FIBRE SUPPORTED_FIBRE
#define ADVERTISED_Pause SUPPORTED_Pause
#define ADVERTISED_Asym_Pause SUPPORTED_Asym_Pause
#define __ETHTOOL_DECLARE_LINK_MODE_MASK(name) unsigned long name[BITS_TO_LONGS(LL_LINK_MODES)]
#define linkmode_set_bit(bit, modes) set_bit(bit, modes)
#define linkmode_test_bit(bit, modes) test_bit(bit, modes)
#define linkmode_zero(modes) ((void)memset(modes, 0, BITS_TO_LONGS(LL_LINK_MODES) * sizeof(long)))
bool linkmode_andnot(unsigned long *to, const unsigned long *from, const unsigned long *without);
void ethtool_convert_legacy_u32_to_link_mode(unsigned long *modes, u32 old);
bool ethtool_convert_link_mode_to_legacy_u32(u32 *old, const unsigned long *modes);
#define ETHTOOL_COALESCE_USECS BIT(0)
#define ETHTOOL_COALESCE_RX_USECS ETHTOOL_COALESCE_USECS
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
	SCTP_V4_FLOW,
	SCTP_V6_FLOW,
	AH_ESP_V4_FLOW,
	AH_ESP_V6_FLOW,
	AH_V4_FLOW,
	AH_V6_FLOW,
	ESP_V4_FLOW,
	ESP_V6_FLOW,
	ETHER_FLOW,
};
#define RXH_IP_SRC BIT(0)
#define RXH_IP_DST BIT(1)
#define RXH_L4_B_0_1 BIT(2)
#define RXH_L4_B_2_3 BIT(3)
#define RXH_DISCARD BIT(4)

struct ethtool_drvinfo {
	char driver[32], version[32], fw_version[32], bus_info[32];
	u32 n_priv_flags;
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
		u8 duplex, port, phy_address, autoneg, eth_tp_mdix, eth_tp_mdix_ctrl;
	} base;
	struct {
		__ETHTOOL_DECLARE_LINK_MODE_MASK(supported);
		__ETHTOOL_DECLARE_LINK_MODE_MASK(advertising);
		__ETHTOOL_DECLARE_LINK_MODE_MASK(lp_advertising);
	} link_modes;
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
struct kernel_ethtool_ts_info {
	u32 so_timestamping;
	int phc_index;
	u32 tx_types, rx_filters;
};
struct ethtool_regs {
	u32 version, len;
};
struct ethtool_eeprom {
	u32 magic, offset, len;
};
struct ethtool_wolinfo {
	u32 supported, wolopts;
	u8 sopass[6];
};
struct ethtool_pauseparam {
	u32 autoneg, rx_pause, tx_pause;
};
struct ethtool_test {
	u32 flags, len;
};
struct ethtool_keee {
	__ETHTOOL_DECLARE_LINK_MODE_MASK(supported);
	__ETHTOOL_DECLARE_LINK_MODE_MASK(advertised);
	__ETHTOOL_DECLARE_LINK_MODE_MASK(lp_advertised);
	u32 tx_lpi_timer;
	bool tx_lpi_enabled, eee_active, eee_enabled;
};
enum ethtool_phys_id_state {
	ETHTOOL_ID_INACTIVE,
	ETHTOOL_ID_ACTIVE,
	ETHTOOL_ID_ON,
	ETHTOOL_ID_OFF,
};

enum {
	ETHTOOL_GRXRINGS = 0x2d,
	ETHTOOL_GRXCLSRLCNT,
	ETHTOOL_GRXCLSRULE,
	ETHTOOL_GRXCLSRLALL,
	ETHTOOL_SRXCLSRLDEL,
	ETHTOOL_SRXCLSRLINS,
};
#define FLOW_EXT BIT(31)
#define RX_CLS_FLOW_DISC U64_MAX
struct ethtool_rx_flow_spec {
	u32 flow_type, location;
	u64 ring_cookie;
	struct { struct ethhdr ether_spec; } h_u, m_u;
	struct { __be16 vlan_tci; } h_ext, m_ext;
};
struct ethtool_rxnfc {
	u32 cmd, rule_cnt, flow_type;
	u64 data;
	struct ethtool_rx_flow_spec fs;
};
#define ETH_MODULE_SFF_8079 1
#define ETH_MODULE_SFF_8079_LEN 256
#define ETH_MODULE_SFF_8472 2
#define ETH_MODULE_SFF_8472_LEN 512
struct ethtool_modinfo {
	u32 type, eeprom_len;
};
#define ethtool_puts(text, value) ethtool_sprintf(text, "%s", value)

struct ethtool_ops {
	int (*get_rxnfc)(struct net_device *, struct ethtool_rxnfc *, u32 *);
	int (*set_rxnfc)(struct net_device *, struct ethtool_rxnfc *);
	int (*get_module_info)(struct net_device *, struct ethtool_modinfo *);
	int (*get_module_eeprom)(struct net_device *, struct ethtool_eeprom *, u8 *);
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
	int (*get_regs_len)(struct net_device *dev);
	void (*get_regs)(struct net_device *dev, struct ethtool_regs *regs, void *data);
	void (*get_wol)(struct net_device *dev, struct ethtool_wolinfo *wake);
	int (*set_wol)(struct net_device *dev, struct ethtool_wolinfo *wake);
	u32 (*get_msglevel)(struct net_device *dev);
	void (*set_msglevel)(struct net_device *dev, u32 level);
	int (*nway_reset)(struct net_device *dev);
	int (*get_eeprom_len)(struct net_device *dev);
	int (*get_eeprom)(struct net_device *dev, struct ethtool_eeprom *eeprom, u8 *data);
	int (*set_eeprom)(struct net_device *dev, struct ethtool_eeprom *eeprom, u8 *data);
	void (*get_pauseparam)(struct net_device *dev, struct ethtool_pauseparam *pause);
	int (*set_pauseparam)(struct net_device *dev, struct ethtool_pauseparam *pause);
	void (*self_test)(struct net_device *dev, struct ethtool_test *test, u64 *data);
	int (*set_phys_id)(struct net_device *dev, enum ethtool_phys_id_state state);
	int (*get_eee)(struct net_device *dev, struct ethtool_keee *settings);
	int (*set_eee)(struct net_device *dev, struct ethtool_keee *settings);
	u32 (*get_priv_flags)(struct net_device *dev);
	int (*set_priv_flags)(struct net_device *dev, u32 flags);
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
