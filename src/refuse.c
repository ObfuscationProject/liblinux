/* SPDX-License-Identifier: MIT */
/*
 * Functions that a driver names but cannot reach with the features the domain offers. They
 * end the domain instead of pretending success. The headers hold their real types, so these
 * plain definitions stay in a file that includes none of them.
 */
extern void ll_refuse(const char *name) __attribute__((noreturn));

/* A file of the runtime that has the real function replaces the one here. */
#define REFUSE(name) __attribute__((weak)) void name(void) { ll_refuse(#name); }

/* Queue changes need a control queue or a device reset by the driver. */
REFUSE(virtqueue_add_sgs)
REFUSE(virtqueue_resize)
REFUSE(virtqueue_reset)
/* Address and settings changes from the native side do not exist yet. */
REFUSE(ndo_dflt_fdb_add)
REFUSE(eth_hw_addr_random)
REFUSE(eth_prepare_mac_addr_change)
REFUSE(eth_commit_mac_addr_change)
REFUSE(ethtool_op_get_ts_info)
REFUSE(ethtool_virtdev_set_link_ksettings)
REFUSE(netdev_stat_queue_sum)
REFUSE(net_failover_create)
/* Interrupt moderation. */
REFUSE(dim_update_sample)
REFUSE(net_dim)
REFUSE(net_dim_get_rx_irq_moder)
REFUSE(net_dim_init_irq_moder)
REFUSE(net_dim_free_irq_moder)
REFUSE(net_dim_setting)
REFUSE(net_dim_work_cancel)
/* Packet programs and user-owned packet memory. */
REFUSE(bpf_prog_run_xdp)
REFUSE(xdp_do_redirect)
REFUSE(xdp_convert_buff_to_frame)
REFUSE(xdp_return_frame)
REFUSE(xdp_buff_has_frags)
REFUSE(xdp_buff_set_frags_flag)
REFUSE(xdp_buff_set_frag_pfmemalloc)
REFUSE(xdp_buff_get_skb_flags)
REFUSE(xdp_frame_has_frags)
REFUSE(xdp_get_frame_len)
REFUSE(xdp_get_shared_info_from_buff)
REFUSE(xdp_get_shared_info_from_frame)
REFUSE(xdp_update_skb_frags_info)
REFUSE(xsk_pool_get_rx_frame_size)
REFUSE(xsk_pool_get_headroom)
REFUSE(xsk_pool_set_rxq_info)
REFUSE(xsk_pool_dma_map)
REFUSE(xsk_pool_dma_unmap)
REFUSE(xsk_buff_alloc_batch)
REFUSE(xsk_buff_free)
REFUSE(xsk_buff_set_size)
REFUSE(xsk_buff_dma_sync_for_cpu)
REFUSE(xsk_buff_xdp_get_dma)
REFUSE(xsk_buff_raw_get_dma)
REFUSE(xsk_buff_raw_dma_sync_for_device)
REFUSE(xsk_tx_peek_release_desc_batch)
REFUSE(xsk_tx_completed)
REFUSE(xsk_uses_need_wakeup)
REFUSE(xsk_clear_rx_need_wakeup)
REFUSE(xsk_set_rx_need_wakeup)
REFUSE(xsk_set_tx_need_wakeup)
/* Segments and checksums that the native side never asks for. */
REFUSE(skb_csum_is_sctp)
REFUSE(skb_checksum_help)
REFUSE(csum_partial)
REFUSE(csum_fold)
REFUSE(csum_replace_by_diff)
REFUSE(skb_tcp_all_headers)
REFUSE(tcp_v6_gso_csum_prep)
REFUSE(csum_tcpudp_magic)
REFUSE(csum_ipv6_magic)
/* Settings of the port. */
REFUSE(linkmode_andnot)
REFUSE(ethtool_convert_legacy_u32_to_link_mode)
REFUSE(ethtool_convert_link_mode_to_legacy_u32)
REFUSE(mii_lpa_to_ethtool_lpa_t)
REFUSE(mii_stat1000_to_ethtool_lpa_t)
REFUSE(mii_eee_cap1_mod_linkmode_t)
REFUSE(linkmode_to_mii_eee_cap1_t)
/* Clock controls and sensor clients. */
REFUSE(ptp_clock_event)
REFUSE(ptp_find_pin)
REFUSE(diff_by_scaled_ppm)
REFUSE(i2c_smbus_read_byte_data)
REFUSE(i2c_smbus_write_byte_data)
/* Traffic classification and scheduling. */
REFUSE(flow_block_cb_setup_simple)
REFUSE(flow_cls_offload_flow_rule)
REFUSE(flow_rule_match_has_control_flags)
REFUSE(flow_rule_match_key)
REFUSE(flow_rule_match_basic)
REFUSE(flow_rule_match_eth_addrs)
REFUSE(flow_rule_match_vlan)
REFUSE(tc_classid_to_hwtc)
REFUSE(tc_cls_can_offload_and_chain0)
/* Legacy receive mode, device self-tests and wake packets. */
REFUSE(eth_get_headlen)
REFUSE(ll_page_view)
REFUSE(netif_rx)
REFUSE(ll_copy_from_io)
