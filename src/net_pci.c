/* SPDX-License-Identifier: MIT */
/* A network card that the driver programs by itself: its own word counts for frames and carrier. */
#include "runtime.h"

/* The driver frees a frame when it was sent or could not be. */
bool ll_bus_drops(void)
{
	return true;
}

bool ll_bus_sent(u64 before)
{
	(void)before;
	return true;
}

u64 ll_bus_sending(void)
{
	return 0;
}

u64 ll_bus_completed(void)
{
	return ll_net_finished;
}

u64 ll_bus_link(void)
{
	const struct net_device *net = ll_netdev();
	u64 link = (u64)net->carrier << 48;

	for (unsigned int i = 0; i < ETH_ALEN; ++i)
		link |= (u64)net->dev_addr[i] << (8 * i);
	return link;
}
