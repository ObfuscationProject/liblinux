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
struct class;
struct device_type;
struct device_node;
struct fwnode_handle;
struct attribute_group;
struct kobject {
	const char *name;
	struct kobject *parent;
};
/* What the device is found on. */
enum ll_bus {
	LL_BUS_NONE,
	LL_BUS_PCI,
	LL_BUS_VIRTIO,
};
struct device {
	struct kobject kobj;
	enum ll_bus ll_bus;
	struct device *parent;
	struct class *class;
	const struct device_type *type;
	const struct attribute_group **groups;
	void (*release)(struct device *dev);
	struct device_node *of_node;
	struct fwnode_handle *fwnode;
	dev_t devt;
	refcount_t references;
	bool registered;
	/* The name, when the runtime allocated it. */
	char *own_name;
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

#define dev_driver_string(dev) ((dev)->driver ? (dev)->driver->name : "")

/* Memory that goes away with the device. */
void *devm_kzalloc(struct device *dev, size_t size, gfp_t flags);
int devm_add_action(struct device *dev, void (*action)(void *data), void *data);
int devm_add_action_or_reset(struct device *dev, void (*action)(void *data), void *data);
void devm_release_action(struct device *dev, void (*action)(void *data), void *data);
void devm_kfree(struct device *dev, const void *memory);
void ll_release_managed(struct device *dev);

#define ll_dev_log(level, dev, format, ...) ll_log(level " %s: " format, dev_name(dev) __VA_OPT__(,) __VA_ARGS__)
#define dev_err(dev, ...) ll_dev_log("error", dev, __VA_ARGS__)
#define dev_warn(dev, ...) ll_dev_log("warning", dev, __VA_ARGS__)
#define dev_info(dev, ...) ll_dev_log("info", dev, __VA_ARGS__)
#define dev_notice(dev, ...) ll_dev_log("notice", dev, __VA_ARGS__)
#define dev_printk(level, dev, format, ...) ll_log("%s: " format, dev_name(dev) __VA_OPT__(,) __VA_ARGS__)
#define dev_warn_once(dev, ...) ({ static bool said_; if (!said_) { said_ = true; dev_warn(dev, __VA_ARGS__); } })
#define dev_info_once(dev, ...) ({ static bool said_; if (!said_) { said_ = true; dev_info(dev, __VA_ARGS__); } })
#define dev_err_ratelimited(dev, ...) dev_err(dev, __VA_ARGS__)
#define dev_err_probe(dev, error, ...) ({ dev_err(dev, __VA_ARGS__); (int)(error); })
#define dev_to_node(dev) ((void)(dev), 0)
#define dev_dbg(dev, ...) do { if (0) ll_dev_log("debug", dev, __VA_ARGS__); } while (0)

struct attribute {
	const char *name;
	umode_t mode;
};
struct bin_attribute;
struct attribute_group {
	const char *name;
	struct attribute **attrs;
	const struct bin_attribute *const *bin_attrs;
	umode_t (*is_visible)(struct kobject *object, struct attribute *attribute, int index);
};

#define THIS_MODULE ((void *)0)
struct module;
#define try_module_get(owner) ((void)(owner), true)
#define __module_get(owner) ((void)(owner))
#define module_put(owner) ((void)(owner))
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
#define module_param_cb(name, operations, argument, mode) \
	static const struct kernel_param_ops *const ll_param_##name __maybe_unused = (operations)
struct kernel_param;
struct kernel_param_ops {
	int (*set)(const char *text, const struct kernel_param *parameter);
	int (*get)(char *text, const struct kernel_param *parameter);
};
struct kernel_param {
	const char *name;
	void *arg;
};
#define __MODULE_STRING(value) ll_text_of(value)
#define ll_text_of(value) #value

#ifdef LL_COMPONENT
/*
 * A program of several modules. Their entry functions stand in tables, and the runtime calls
 * them in the order of the files, those of the core first.
 */
struct ll_entry {
	const char *name;
	int (*start)(void);
	void (*stop)(void);
};
#define ll_entry_named(file, level, begin, end) \
	static const struct ll_entry LL_JOIN_NAME(ll_entry_, __COUNTER__) \
		__attribute__((used, section("ll_entries_" level), aligned(8))) = { file, begin, end }
#define LL_JOIN_NAME_2(a, b) a##b
#define LL_JOIN_NAME(a, b) LL_JOIN_NAME_2(a, b)
#define subsys_initcall(function) ll_entry_named(KBUILD_MODNAME, "1", function, NULL)
#define module_init(function) ll_entry_named(KBUILD_MODNAME, "2", function, NULL)
#define __exitcall(function) ll_entry_named(KBUILD_MODNAME, "1", NULL, function)
#define module_exit(function) ll_entry_named(KBUILD_MODNAME, "2", NULL, function)
#else
/* The runtime calls these two. One domain holds one driver. */
#define module_init(function) int ll_module_init(void) { return function(); }
#define module_exit(function) void ll_module_exit(void) { function(); }
#define subsys_initcall(function) module_init(function)
#endif
int ll_module_init(void);
void ll_module_exit(void);

#endif
