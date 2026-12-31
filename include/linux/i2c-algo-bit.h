/* SPDX-License-Identifier: MIT */
#ifndef LL_LINUX_I2C_ALGO_BIT_H
#define LL_LINUX_I2C_ALGO_BIT_H
#include <ll/model.h>

struct i2c_algo_bit_data {
	void *data;
	int udelay, timeout;
	void (*setsda)(void *, int);
	void (*setscl)(void *, int);
	int (*getsda)(void *);
	int (*getscl)(void *);
};
int i2c_bit_add_bus(struct i2c_adapter *adapter);
#endif
