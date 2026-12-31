/* SPDX-License-Identifier: MIT */
/* Classes, devices with references, and what is tied to them. */
#include <ll/misc.h>
#include <ll/model.h>
#include <ll/pci.h>
#include <ll/virtio.h>

#include "runtime.h"

struct resource iomem_resource = { 0, ~0ull, "memory", NULL, NULL };

struct class *class_create(const char *name)
{
	struct class *const class = kzalloc(sizeof(*class), GFP_KERNEL);

	if (!class)
		return ERR_PTR(-ENOMEM);
	class->name = name;
	return class;
}

void class_destroy(struct class *class)
{
	if (!IS_ERR_OR_NULL(class))
		kfree(class);
}

void device_initialize(struct device *dev)
{
	refcount_set(&dev->references, 1);
}

static void add_node(struct device *dev)
{
	umode_t mode = 0;
	char *const name = dev->class && dev->class->devnode ? dev->class->devnode(dev, &mode) : NULL;

	ll_node_add(name ? name : dev_name(dev), dev->devt);
	kfree(name);
}

/* A child keeps its parent. The device of the bus itself is not counted. */
int device_add(struct device *dev)
{
	if (!dev_name(dev))
		return -EINVAL;
	get_device(dev->parent);
	if (dev->parent)
		dev->kobj.parent = &dev->parent->kobj;
	dev->registered = true;
	if (dev->devt)
		add_node(dev);
	return 0;
}

int device_register(struct device *dev)
{
	device_initialize(dev);
	return device_add(dev);
}

void device_del(struct device *dev)
{
	if (!dev->registered)
		return;
	dev->registered = false;
	if (dev->devt)
		ll_node_remove(dev->devt);
	put_device(dev->parent);
}

void device_unregister(struct device *dev)
{
	device_del(dev);
	put_device(dev);
}

struct device *get_device(struct device *dev)
{
	if (dev && refcount_read(&dev->references))
		refcount_inc(&dev->references);
	return dev;
}

void put_device(struct device *dev)
{
	char *name;

	if (!dev || !refcount_read(&dev->references) || !refcount_dec_and_test(&dev->references))
		return;
	name = dev->own_name;
	ll_release_managed(dev);
	if (dev->release)
		dev->release(dev);
	kfree(name);
}

int dev_set_name(struct device *dev, const char *format, ...)
{
	va_list list;
	char *name;

	va_start(list, format);
	name = kvasprintf(GFP_KERNEL, format, list);
	va_end(list);
	if (!name)
		return -ENOMEM;
	kfree(dev->own_name);
	dev->own_name = name;
	dev->name = name;
	return 0;
}

int kobject_uevent_env(struct kobject *object, enum kobject_action action, char *texts[])
{
	(void)object, (void)action;
	ll_device_changed(texts);
	return 0;
}

int i2c_transfer(struct i2c_adapter *adapter, struct i2c_msg *messages, int count)
{
	int (*const transfer)(struct i2c_adapter *, struct i2c_msg *, int) =
		adapter->algo->xfer ? adapter->algo->xfer : adapter->algo->master_xfer;

	return transfer ? transfer(adapter, messages, count) : -EOPNOTSUPP;
}

bool dev_is_pci(const struct device *dev)
{
	return dev->ll_bus == LL_BUS_PCI;
}

bool is_virtio_device(const struct device *dev)
{
	return dev->ll_bus == LL_BUS_VIRTIO;
}
