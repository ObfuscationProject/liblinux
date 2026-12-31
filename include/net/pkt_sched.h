/* SPDX-License-Identifier: MIT */
#ifndef LL_NET_PKT_SCHED_H
#define LL_NET_PKT_SCHED_H
#include <ll/net.h>

struct tc_cbs_qopt_offload {
	int queue, idleslope, sendslope, hicredit, locredit;
	bool enable;
};
struct tc_etf_qopt_offload {
	int queue;
	bool enable;
};
struct tc_query_caps_base {
	enum tc_setup_type type;
	void *caps;
};
struct tc_taprio_caps {
	bool broken_mqprio;
};
#endif
