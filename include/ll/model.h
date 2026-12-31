/* SPDX-License-Identifier: MIT */
/*
 * Devices that a driver makes for others to find, and the text files, events and helpers around
 * them. There is no sysfs and no debugfs here: a class and its devices exist, and what they
 * would show is checked by the compiler and never read.
 */
#ifndef LL_MODEL_H
#define LL_MODEL_H

#include "file.h"
#include "device.h"

struct class {
	const char *name;
	char *(*devnode)(const struct device *dev, umode_t *mode);
	const struct attribute_group **dev_groups;
};
struct device_type {
	const char *name;
	const struct attribute_group **groups;
};
struct class *class_create(const char *name);
void class_destroy(struct class *class);
struct class_attribute {
	struct attribute attr;
};
#define CLASS_ATTR_STRING(name, mode, text) struct { struct class_attribute attr; } class_attr_##name = { { { #name, mode } } }
#define class_create_file(class, attribute) ((void)(class), (void)(attribute), 0)
#define class_remove_file(class, attribute) ((void)(class), (void)(attribute))

/* The last reference calls the release function of the device, its type or its driver. */
void device_initialize(struct device *dev);
int device_add(struct device *dev);
int device_register(struct device *dev);
void device_del(struct device *dev);
void device_unregister(struct device *dev);
struct device *get_device(struct device *dev);
void put_device(struct device *dev);
int dev_set_name(struct device *dev, const char *format, ...) __printf(2, 3);
#define device_is_registered(dev) ((dev)->registered)
#define device_attach(dev) ((void)(dev), 0)
/* Called in the opposite order when the device goes away, or by devm_release_action. */
int devm_add_action(struct device *dev, void (*action)(void *data), void *data);
int devm_add_action_or_reset(struct device *dev, void (*action)(void *data), void *data);
void devm_release_action(struct device *dev, void (*action)(void *data), void *data);
#define devm_kmalloc(dev, size, flags) devm_kzalloc(dev, size, flags)

struct device_attribute {
	struct attribute attr;
	ssize_t (*show)(struct device *dev, struct device_attribute *attribute, char *to);
	ssize_t (*store)(struct device *dev, struct device_attribute *attribute, const char *from, size_t size);
};
struct bin_attribute {
	struct attribute attr;
	size_t size;
	void *private;
	ssize_t (*read)(struct file *file, struct kobject *object, const struct bin_attribute *attribute, char *to,
			loff_t offset, size_t size);
};
#define DEVICE_ATTR_RO(name) struct device_attribute dev_attr_##name = { { #name, 0444 }, name##_show, NULL }
#define DEVICE_ATTR_RW(name) struct device_attribute dev_attr_##name = { { #name, 0644 }, name##_show, name##_store }
#define DEVICE_ATTR_WO(name) struct device_attribute dev_attr_##name = { { #name, 0200 }, NULL, name##_store }
#define sysfs_create_link(from, to, name) ((void)(from), (void)(to), (void)(name), 0)
#define sysfs_remove_link(from, name) ((void)(from), (void)(name))
#define sysfs_create_group(at, group) ((void)(at), (void)(group), 0)
#define sysfs_remove_group(at, group) ((void)(at), (void)(group))
int sysfs_emit(char *to, const char *format, ...) __printf(2, 3);
int sysfs_emit_at(char *to, int at, const char *format, ...) __printf(3, 4);
/* The same text, with or without a line end. */
bool sysfs_streq(const char *a, const char *b);
enum kobject_action {
	KOBJ_ADD,
	KOBJ_REMOVE,
	KOBJ_CHANGE,
};
/* The texts of an event, up to NULL. The supervisor learns that something changed. */
int kobject_uevent_env(struct kobject *object, enum kobject_action action, char *texts[]);
#define kobj_to_dev(object) container_of(object, struct device, kobj)

struct component_ops {
	int (*bind)(struct device *dev, struct device *whole, void *data);
	void (*unbind)(struct device *dev, struct device *whole, void *data);
};
struct component_master_ops {
	int (*bind)(struct device *whole);
	void (*unbind)(struct device *whole);
};
struct component_match;
#define component_add(dev, operations) ((void)(dev), (void)(operations), 0)
#define component_del(dev, operations) ((void)(dev), (void)(operations))

struct notifier_block {
	int (*notifier_call)(struct notifier_block *block, unsigned long action, void *data);
	struct notifier_block *next;
	int priority;
};
struct blocking_notifier_head {
	struct notifier_block *head;
};
#define NOTIFY_DONE 0
#define NOTIFY_OK 1

/* Text for a reader, or for nobody. */
struct seq_file {
	char *buf;
	size_t size, count;
	void *private;
	struct file *file;
};
void seq_printf(struct seq_file *text, const char *format, ...) __printf(2, 3);
void seq_puts(struct seq_file *text, const char *more);
void seq_putc(struct seq_file *text, char more);
int seq_write(struct seq_file *text, const void *data, size_t size);
struct seq_buf {
	char *buffer;
	size_t size, len;
};
static inline void seq_buf_init(struct seq_buf *text, char *buffer, unsigned int size)
{
	*text = (struct seq_buf){ .buffer = buffer, .size = size };
}
#define DECLARE_SEQ_BUF(name, bytes) struct seq_buf name = { .buffer = (char[bytes]){ 0 }, .size = (bytes) }
int seq_buf_printf(struct seq_buf *text, const char *format, ...) __printf(2, 3);
int seq_buf_puts(struct seq_buf *text, const char *more);
const char *seq_buf_str(struct seq_buf *text);
#define seq_buf_has_overflowed(text) ((text)->len > (text)->size)
#define DEFINE_SHOW_ATTRIBUTE(name) \
	static int (*const name##_shown)(struct seq_file *, void *) __maybe_unused = name##_show; \
	static const struct file_operations name##_fops __maybe_unused = { .owner = NULL }

/* No file system for debugging. */
#define debugfs_create_dir(name, parent) ((void)(name), (void)(parent), (struct dentry *)ERR_PTR(-ENODEV))
#define debugfs_create_file(name, mode, parent, data, operations) \
	((void)(name), (void)(parent), (void)(data), (void)(operations), (struct dentry *)ERR_PTR(-ENODEV))
#define debugfs_create_symlink(name, parent, target) \
	((void)(name), (void)(parent), (void)(target), (struct dentry *)ERR_PTR(-ENODEV))
#define debugfs_create_bool(name, mode, parent, value) ((void)(name), (void)(parent), (void)(value))
#define debugfs_remove_recursive(entry) ((void)(entry))
#define debugfs_remove(entry) ((void)(entry))

/* Descriptions of a machine by its firmware. The driver has only its function. */
struct fwnode_handle {
	struct fwnode_handle *secondary;
};
struct device_node {
	const char *name;
	struct fwnode_handle *fwnode;
};
struct of_endpoint {
	unsigned int port, id;
	const struct device_node *local_node;
};
#define dev_fwnode(dev) ((dev)->fwnode)
#define fwnode_handle_get(node) (node)
#define fwnode_handle_put(node) ((void)(node))
#define of_node_get(node) (node)
#define of_node_put(node) ((void)(node))
#define dev_of_node(dev) ((dev)->of_node)
#define of_fwnode_handle(node) ((void)(node), (struct fwnode_handle *)NULL)
struct dmi_system_id {
	const void *matches, *driver_data;
};

/* The two wires that ask a monitor what it is. */
struct i2c_msg {
	u16 addr, flags, len;
	u8 *buf;
};
#define I2C_M_RD 1
#define I2C_NAME_SIZE 20
struct i2c_adapter;
struct i2c_algorithm {
	int (*master_xfer)(struct i2c_adapter *adapter, struct i2c_msg *messages, int count);
	int (*xfer)(struct i2c_adapter *adapter, struct i2c_msg *messages, int count);
	u32 (*functionality)(struct i2c_adapter *adapter);
};
struct i2c_adapter {
	void *owner;
	const struct i2c_algorithm *algo;
	void *algo_data;
	struct device dev;
	int retries;
	char name[48];
};
int i2c_transfer(struct i2c_adapter *adapter, struct i2c_msg *messages, int count);
#define i2c_get_adapter(number) ((void)(number), (struct i2c_adapter *)NULL)
#define i2c_put_adapter(adapter) ((void)(adapter))

/* One graphics device at a time belongs to a domain, so nothing is switched or shared. */
#define vga_switcheroo_lock_ddc(pdev) ((void)(pdev), -ENODEV)
#define vga_switcheroo_unlock_ddc(pdev) ((void)(pdev), -ENODEV)
#define vga_switcheroo_process_delayed_switch() barrier()
#define VGA_RSRC_LEGACY_IO 1u
#define VGA_RSRC_LEGACY_MEM 2u
#define vga_get_interruptible(pdev, what) ((void)(pdev), (void)(what), 0)
#define vga_put(pdev, what) ((void)(pdev), (void)(what))
#define aperture_remove_conflicting_pci_devices(pdev, name) ((void)(pdev), (void)(name), 0)
#define aperture_remove_conflicting_devices(base, size, name) ((void)(base), (void)(size), (void)(name), 0)

/* Limits on the memory of a device, by group of programs. */
struct dmem_cgroup_region;
#define dmem_cgroup_register_region(size, name, ...) ((void)(size), (void)(name), (struct dmem_cgroup_region *)NULL)
#define dmem_cgroup_unregister_region(region) ((void)(region))

/* Text for a screen after a crash. The supervisor has one of its own. */
struct kmsg_dumper {
	void (*dump)(struct kmsg_dumper *dumper, void *detail);
	int max_reason;
};
#define video_firmware_drivers_only() false
#define video_get_options(name) ((void)(name), (const char *)NULL)
#define video_is_primary_device(dev) ((void)(dev), false)
#define MEDIA_BUS_FMT_FIXED 1
#define CEC_PHYS_ADDR_INVALID 0xffff
struct platform_device {
	struct device dev;
};
#define platform_device_unregister(pdev) ((void)(pdev))
struct debugfs_reg32 {
	char *name;
	unsigned long offset;
};
struct debugfs_regset32 {
	const struct debugfs_reg32 *regs;
	int nregs;
	void __iomem *base;
	struct device *dev;
};

struct mmu_interval_notifier;
struct mmu_notifier;
struct backlight_device;
struct cec_msg;
struct cec_adapter;
struct cec_notifier;
struct cec_connector_info;

#endif
