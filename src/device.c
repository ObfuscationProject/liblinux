/* SPDX-License-Identifier: MIT */
/* What goes away with a device: memory of its driver, and functions to be called then. */
#include <ll/misc.h>

#include "runtime.h"

struct ll_managed {
	struct ll_managed *next;
	void (*action)(void *data);
	void *argument;
	u64 data[];
};

static struct ll_managed *tie(struct device *dev, size_t size, gfp_t flags)
{
	struct ll_managed *const item = kzalloc(size_add(size, sizeof(*item)), flags);

	if (item) {
		item->next = dev->managed;
		dev->managed = item;
	}
	return item;
}

void *devm_kzalloc(struct device *dev, size_t size, gfp_t flags)
{
	struct ll_managed *const item = tie(dev, size, flags);

	return item ? item->data : NULL;
}

static void untie(struct device *dev, struct ll_managed **link)
{
	struct ll_managed *const item = *link;

	(void)dev;
	BUG_ON(!item);
	*link = item->next;
	kfree(item);
}

void devm_kfree(struct device *dev, const void *memory)
{
	struct ll_managed **link = &dev->managed;

	while (*link && (const void *)(*link)->data != memory)
		link = &(*link)->next;
	untie(dev, link);
}

int devm_add_action(struct device *dev, void (*action)(void *data), void *data)
{
	struct ll_managed *const item = tie(dev, 0, GFP_KERNEL);

	if (!item)
		return -ENOMEM;
	item->action = action;
	item->argument = data;
	return 0;
}

int devm_add_action_or_reset(struct device *dev, void (*action)(void *data), void *data)
{
	const int error = devm_add_action(dev, action, data);

	if (error)
		action(data);
	return error;
}

void devm_release_action(struct device *dev, void (*action)(void *data), void *data)
{
	struct ll_managed **link = &dev->managed;

	while (*link && ((*link)->action != action || (*link)->argument != data))
		link = &(*link)->next;
	untie(dev, link);
	action(data);
}

/* The last one first. A function may still use what was tied before it. */
void ll_release_managed(struct device *dev)
{
	while (dev->managed) {
		struct ll_managed *const item = dev->managed;

		dev->managed = item->next;
		if (item->action)
			item->action(item->argument);
		kfree(item);
	}
}
