/* SPDX-License-Identifier: MIT */
/* A network card that the driver programs by itself: its own word counts for frames and carrier. */
#include <linux/i2c-algo-bit.h>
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

/* A card can register its auxiliary bus. There are no sensor clients in a network domain. */
static struct i2c_adapter *auxiliary;

int i2c_bit_add_bus(struct i2c_adapter *adapter)
{
	const struct i2c_algo_bit_data *bits = adapter->algo_data;

	if (!bits || !bits->setsda || !bits->setscl || !bits->getsda || !bits->getscl)
		return -EINVAL;
	if (auxiliary)
		return -EBUSY;
	auxiliary = adapter;
	return 0;
}

void i2c_del_adapter(struct i2c_adapter *adapter)
{
	if (auxiliary == adapter)
		auxiliary = NULL;
}
