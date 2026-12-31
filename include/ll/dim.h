/* SPDX-License-Identifier: MIT */
/*
 * Interrupt moderation, which a driver steers from its traffic. It needs a control queue
 * that the domain does not offer, so nothing here can be reached.
 */
#ifndef LL_DIM_H
#define LL_DIM_H

#include "net.h"

enum {
	DIM_START_MEASURE,
	DIM_MEASURE_IN_PROGRESS,
	DIM_APPLY_NEW_PROFILE,
};
#define DIM_CQ_PERIOD_MODE_START_FROM_EQE 0
#define DIM_PROFILE_RX BIT(0)
#define DIM_COALESCE_USEC BIT(0)
#define DIM_COALESCE_PKTS BIT(1)

struct dim_cq_moder {
	u16 usec, pkts;
};
struct dim_sample {
	u32 packets, bytes;
	u16 events;
};
struct dim {
	struct work_struct work;
	void *priv;
	u8 profile_ix, mode, state;
};
void dim_update_sample(u16 events, u64 packets, u64 bytes, struct dim_sample *sample);
void net_dim(struct dim *dim, const struct dim_sample *sample);
struct dim_cq_moder net_dim_get_rx_irq_moder(struct net_device *dev, struct dim *dim);
int net_dim_init_irq_moder(struct net_device *dev, u8 profiles, u8 values, u8 rx_mode, u8 tx_mode,
			   work_func_t rx, work_func_t tx);
void net_dim_free_irq_moder(struct net_device *dev);
void net_dim_setting(struct net_device *dev, struct dim *dim, bool transmit);
void net_dim_work_cancel(struct dim *dim);

#endif
