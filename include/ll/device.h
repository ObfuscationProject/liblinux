/* SPDX-License-Identifier: MIT */
/* The device model as far as a driver sees it, module entry points and parameters. */
#ifndef LL_DEVICE_H
#define LL_DEVICE_H

#include "mem.h"

struct dev_pm_ops;
struct device_driver {
	const char *name;
	void *owner;
	const struct dev_pm_ops *pm;
};
struct ll_managed;
struct device {
	struct device *parent;
	struct device_driver *driver;
	void *driver_data;
	const char *name;
	struct ll_managed *managed;
};
static inline const char *dev_name(const struct device *dev)
{
	return dev->name;
}
#define dev_get_drvdata(dev) ((dev)->driver_data)
#define dev_set_drvdata(dev, data) ((void)((dev)->driver_data = (data)))

/* Memory that goes away with the device. */
void *devm_kzalloc(struct device *dev, size_t size, gfp_t flags);
void devm_kfree(struct device *dev, const void *memory);
void ll_release_managed(struct device *dev);

#define ll_dev_log(level, dev, format, ...) ll_log(level " %s: " format, dev_name(dev) __VA_OPT__(,) __VA_ARGS__)
#define dev_err(dev, ...) ll_dev_log("error", dev, __VA_ARGS__)
#define dev_warn(dev, ...) ll_dev_log("warning", dev, __VA_ARGS__)
#define dev_info(dev, ...) ll_dev_log("info", dev, __VA_ARGS__)
#define dev_notice(dev, ...) ll_dev_log("notice", dev, __VA_ARGS__)
#define dev_dbg(dev, ...) do { if (0) ll_dev_log("debug", dev, __VA_ARGS__); } while (0)

struct attribute {
	const char *name;
	umode_t mode;
};
struct attribute_group {
	const char *name;
	struct attribute **attrs;
};

#define THIS_MODULE ((void *)0)
#define MODULE_LICENSE(text) static const char ll_module_license[] __maybe_unused = text
#define MODULE_DESCRIPTION(text) static const char ll_module_description[] __maybe_unused = text
#define MODULE_AUTHOR(text)
#define MODULE_VERSION(text)
#define MODULE_IMPORT_NS(text)
#define MODULE_PARM_DESC(name, text) static const char ll_help_##name[] __maybe_unused = text
#define MODULE_DEVICE_TABLE(bus, table) extern __typeof__(table) ll_table_##bus __attribute__((unused, alias(#table)))
/* Parameters keep their defaults. */
#define module_param(name, type, mode) static type *const ll_param_##name __maybe_unused = &(name)
#define module_param_named(name, variable, type, mode) static type *const ll_param_##name __maybe_unused = &(variable)
#define module_param_array_named(name, array, type, count, mode) \
	static type *const ll_param_##name __maybe_unused = (array); \
	static void *const ll_count_##name __maybe_unused = (count)
#define __MODULE_STRING(value) ll_text_of(value)
#define ll_text_of(value) #value

/* The runtime calls these two. One domain holds one driver. */
#define module_init(function) int ll_module_init(void) { return function(); }
#define module_exit(function) void ll_module_exit(void) { function(); }
int ll_module_init(void);
void ll_module_exit(void);

#endif
