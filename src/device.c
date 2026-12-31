/* SPDX-License-Identifier: MIT */
/* Memory that a driver binds to its device. */
#include "runtime.h"

struct ll_managed {
	struct ll_managed *next;
	u64 data[];
};

void *devm_kzalloc(struct device *dev, size_t size, gfp_t flags)
{
	struct ll_managed *item = kzalloc(size + sizeof(*item), flags);

	if (!item)
		return NULL;
	item->next = dev->managed;
	dev->managed = item;
	return item->data;
}

void devm_kfree(struct device *dev, const void *memory)
{
	struct ll_managed **link = &dev->managed;

	while (*link && (const void *)(*link)->data != memory)
		link = &(*link)->next;
	BUG_ON(!*link);
	{
		struct ll_managed *item = *link;

		*link = item->next;
		kfree(item);
	}
}

void ll_release_managed(struct device *dev)
{
	while (dev->managed) {
		struct ll_managed *item = dev->managed;

		dev->managed = item->next;
		kfree(item);
	}
}
