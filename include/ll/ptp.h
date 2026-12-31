/* SPDX-License-Identifier: MIT */
/* Hardware time stamps and clocks. No clock is offered, so registering one gives none. */
#ifndef LL_PTP_H
#define LL_PTP_H

#include "ip.h"
#include "net.h"
#include "time.h"

enum {
	SOF_TIMESTAMPING_TX_HARDWARE = BIT(0),
	SOF_TIMESTAMPING_TX_SOFTWARE = BIT(1),
	SOF_TIMESTAMPING_RX_HARDWARE = BIT(2),
	SOF_TIMESTAMPING_RX_SOFTWARE = BIT(3),
	SOF_TIMESTAMPING_SOFTWARE = BIT(4),
	SOF_TIMESTAMPING_RAW_HARDWARE = BIT(6),
};
enum hwtstamp_tx_types {
	HWTSTAMP_TX_OFF,
	HWTSTAMP_TX_ON,
};
enum hwtstamp_rx_filters {
	HWTSTAMP_FILTER_NONE,
	HWTSTAMP_FILTER_ALL,
	HWTSTAMP_FILTER_SOME,
	HWTSTAMP_FILTER_PTP_V1_L4_EVENT,
	HWTSTAMP_FILTER_PTP_V1_L4_SYNC,
	HWTSTAMP_FILTER_PTP_V1_L4_DELAY_REQ,
	HWTSTAMP_FILTER_PTP_V2_L4_EVENT,
	HWTSTAMP_FILTER_PTP_V2_L4_SYNC,
	HWTSTAMP_FILTER_PTP_V2_L4_DELAY_REQ,
	HWTSTAMP_FILTER_PTP_V2_L2_EVENT,
	HWTSTAMP_FILTER_PTP_V2_L2_SYNC,
	HWTSTAMP_FILTER_PTP_V2_L2_DELAY_REQ,
	HWTSTAMP_FILTER_PTP_V2_EVENT,
	HWTSTAMP_FILTER_PTP_V2_SYNC,
	HWTSTAMP_FILTER_PTP_V2_DELAY_REQ,
	HWTSTAMP_FILTER_NTP_ALL,
};
#define PTP_EV_PORT 319

#define PTP_ENABLE_FEATURE BIT(0)
#define PTP_RISING_EDGE BIT(1)
#define PTP_FALLING_EDGE BIT(2)
#define PTP_STRICT_FLAGS BIT(3)
#define PTP_EXTTS_EDGES (PTP_RISING_EDGE | PTP_FALLING_EDGE)
enum ptp_pin_function { PTP_PF_NONE, PTP_PF_EXTTS, PTP_PF_PEROUT, PTP_PF_PHYSYNC };
struct ptp_pin_desc {
	char name[64];
	unsigned int index;
	enum ptp_pin_function func;
};
struct ptp_clock_request {
	enum { PTP_CLK_REQ_EXTTS, PTP_CLK_REQ_PEROUT, PTP_CLK_REQ_PPS } type;
	struct { u32 flags, index; } extts;
	struct {
		u32 flags, index;
		struct { s64 sec; u32 nsec; } start, period;
	} perout;
};
struct ptp_clock_event {
	enum { PTP_CLOCK_EXTTS, PTP_CLOCK_PPS } type;
	int index;
	u64 timestamp;
};
struct ptp_system_timestamp;
struct system_device_crosststamp;
struct ptp_clock;
struct ptp_clock_info {
	void *owner;
	char name[32];
	s32 max_adj;
	int n_alarm, n_ext_ts, n_per_out, n_pins, pps;
	u32 supported_extts_flags;
	int (*verify)(struct ptp_clock_info *, unsigned int, enum ptp_pin_function, unsigned int);
	struct ptp_pin_desc *pin_config;
	int (*adjfine)(struct ptp_clock_info *info, long parts);
	int (*adjtime)(struct ptp_clock_info *info, s64 change);
	int (*gettimex64)(struct ptp_clock_info *info, struct timespec64 *time, struct ptp_system_timestamp *around);
	int (*getcrosststamp)(struct ptp_clock_info *info, struct system_device_crosststamp *both);
	int (*settime64)(struct ptp_clock_info *info, const struct timespec64 *time);
	int (*enable)(struct ptp_clock_info *info, struct ptp_clock_request *request, int on);
};
static inline struct ptp_clock *ptp_clock_register(struct ptp_clock_info *info, struct device *parent)
{
	(void)info, (void)parent;
	return NULL;
}
#define ptp_clock_unregister(clock) ((void)(clock), 0)
#define ptp_clock_index(clock) ((void)(clock), -1)
#define ptp_read_system_prets(around) ((void)(around))
#define ptp_read_system_postts(around) ((void)(around))
void ptp_clock_event(struct ptp_clock *clock, struct ptp_clock_event *event);
int ptp_find_pin(struct ptp_clock *clock, enum ptp_pin_function func, unsigned int channel);
bool diff_by_scaled_ppm(u64 base, long parts, u64 *difference);
u64 adjust_by_scaled_ppm(u64 base, long parts);

#endif
