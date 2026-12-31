/* SPDX-License-Identifier: MIT */
#ifndef LL_NET_PKT_CLS_H
#define LL_NET_PKT_CLS_H
#include <ll/net.h>

enum {
	FLOW_DISSECTOR_KEY_CONTROL, FLOW_DISSECTOR_KEY_BASIC, FLOW_DISSECTOR_KEY_ETH_ADDRS, FLOW_DISSECTOR_KEY_VLAN,
};
struct flow_dissector {
	unsigned long used_keys;
};
struct flow_rule {
	struct { struct flow_dissector *dissector; } match;
};
struct flow_cls_offload {
	struct { struct netlink_ext_ack *extack; } common;
	enum { FLOW_CLS_DESTROY, FLOW_CLS_REPLACE, FLOW_CLS_STATS } command;
	u32 classid;
	unsigned long cookie;
};
struct flow_match_basic {
	struct { __be16 n_proto; } *key, *mask;
};
struct flow_match_eth_addrs {
	struct { u8 src[ETH_ALEN], dst[ETH_ALEN]; } *key, *mask;
};
struct flow_match_vlan {
	struct { u8 vlan_priority; } *key, *mask;
};
struct flow_block_offload;
int flow_block_cb_setup_simple(struct flow_block_offload *, struct list_head *,
			       int (*)(enum tc_setup_type, void *, void *), void *, void *, bool);
struct flow_rule *flow_cls_offload_flow_rule(struct flow_cls_offload *);
bool flow_rule_match_has_control_flags(struct flow_rule *, struct netlink_ext_ack *);
bool flow_rule_match_key(struct flow_rule *, int);
void flow_rule_match_basic(struct flow_rule *, struct flow_match_basic *);
void flow_rule_match_eth_addrs(struct flow_rule *, struct flow_match_eth_addrs *);
void flow_rule_match_vlan(struct flow_rule *, struct flow_match_vlan *);
int tc_classid_to_hwtc(struct net_device *, u32);
bool tc_cls_can_offload_and_chain0(struct net_device *, void *);
#endif
