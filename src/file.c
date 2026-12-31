/* SPDX-License-Identifier: MIT */
/* Open files, their inodes, and what reaches into the program behind a request. */
#include <ll/file.h>
#include <ll/misc.h>
#include <ll/model.h>

#include "runtime.h"

#define MAJORS 4u
static struct chrdev {
	unsigned int major;
	const struct file_operations *operations;
} drivers[MAJORS];
/* For files that have no node. */
static struct inode shared_inode = { .count = REFCOUNT_INIT(1), .i_mapping = &shared_inode.i_data };
static LIST_HEAD(pids);

static struct inode *new_inode(void)
{
	static unsigned long number;
	struct inode *const inode = kzalloc(sizeof(*inode), GFP_KERNEL);

	if (!inode)
		return NULL;
	refcount_set(&inode->count, 1);
	inode->i_ino = ++number;
	inode->i_mapping = &inode->i_data;
	inode->i_data.gfp = GFP_KERNEL;
	return inode;
}

struct inode *alloc_anon_inode(struct super_block *super)
{
	struct inode *const inode = new_inode();

	(void)super;
	return inode ? inode : ERR_PTR(-ENOMEM);
}

void iput(struct inode *inode)
{
	if (!inode || !refcount_dec_and_test(&inode->count))
		return;
	ll_buffer_free(inode->i_data.buffer);
	kfree(inode);
}

static void forget_watches(struct file *file)
{
	for (unsigned int i = 0; i < ARRAY_SIZE(file->watches); ++i) {
		if (file->watches[i].queue)
			remove_wait_queue(file->watches[i].queue, &file->watches[i].entry);
		file->watches[i].queue = NULL;
	}
}

/* One call for all queues: the supervisor asks again when it wants to know. */
static int changed(wait_queue_entry_t *entry, unsigned int mode, int flags, void *key)
{
	struct file *const file = entry->private;

	(void)mode, (void)flags, (void)key;
	forget_watches(file);
	ll_file_changed(file);
	return 0;
}

static void watch(struct file *file, wait_queue_head_t *queue, struct poll_table_struct *table)
{
	(void)table;
	for (struct ll_watch *at = file->watches; at < file->watches + ARRAY_SIZE(file->watches); ++at) {
		if (at->queue == queue)
			return;
		if (at->queue)
			continue;
		at->queue = queue;
		at->entry = (wait_queue_entry_t){ .private = file, .func = changed };
		add_wait_queue(queue, &at->entry);
		return;
	}
	ll_panic("a file with too many queues");
}

__poll_t ll_file_poll(struct file *file, __poll_t wanted)
{
	poll_table table = { watch, wanted };

	forget_watches(file);
	return file->f_op->poll ? file->f_op->poll(file, &table) : EPOLLIN | EPOLLOUT | EPOLLRDNORM | EPOLLWRNORM;
}

static void finish(struct work_struct *work)
{
	struct file *const file = container_of(work, struct file, release);
	const struct vfsmount *const mount = file->f_path.mnt;

	forget_watches(file);
	if (file->f_op && file->f_op->release)
		file->f_op->release(file->f_inode, file);
	if (mount && mount->mnt_sb->s_d_op && mount->mnt_sb->s_d_op->d_release)
		mount->mnt_sb->s_d_op->d_release(&file->dentry);
	iput(file->f_inode);
	kfree(file);
}

/* It takes over the caller's reference on the inode. */
static struct file *new_file(struct inode *inode, const char *name, const struct file_operations *operations,
			     unsigned int flags)
{
	struct file *const file = kzalloc(sizeof(*file), GFP_KERNEL);

	if (!file)
		return NULL;
	atomic_long_set(&file->f_ref, 1);
	file->f_op = operations;
	file->f_inode = inode;
	file->f_mapping = inode->i_mapping;
	file->f_flags = flags;
	file->f_mode = (flags & O_ACCMODE) == O_WRONLY ? FMODE_WRITE :
		       (flags & O_ACCMODE) == O_RDWR   ? FMODE_READ | FMODE_WRITE :
							 FMODE_READ;
	file->dentry.d_name.name = name;
	file->dentry.d_inode = inode;
	file->f_path.dentry = &file->dentry;
	INIT_LIST_HEAD(&file->known);
	INIT_WORK(&file->release, finish);
	return file;
}

void fput(struct file *file)
{
	const s64 left = atomic64_add_return(-1, &file->f_ref);

	BUG_ON(left < 0);
	if (!left)
		schedule_work(&file->release);
}

struct file *alloc_file_pseudo(struct inode *inode, struct vfsmount *mount, const char *name, unsigned int flags,
			       const struct file_operations *operations)
{
	struct file *const file = new_file(inode, name, operations, flags);

	if (!file)
		return ERR_PTR(-ENOMEM);
	file->f_path.mnt = mount;
	return file;
}

struct file *anon_inode_getfile(const char *name, const struct file_operations *operations, void *data,
				unsigned int flags)
{
	struct file *const file = new_file(&shared_inode, name, operations, flags);

	if (!file)
		return ERR_PTR(-ENOMEM);
	refcount_inc(&shared_inode.count);
	file->private_data = data;
	return file;
}

int anon_inode_getfd(const char *name, const struct file_operations *operations, void *data, unsigned int flags)
{
	const int fd = get_unused_fd_flags(flags);
	struct file *file;

	if (fd < 0)
		return fd;
	file = anon_inode_getfile(name, operations, data, flags);
	if (IS_ERR(file)) {
		put_unused_fd((unsigned int)fd);
		return (int)PTR_ERR(file);
	}
	fd_install((unsigned int)fd, file);
	return fd;
}

void kill_anon_super(struct super_block *super)
{
	(void)super;
}

struct vfsmount *kern_mount(struct file_system_type *type)
{
	struct vfsmount *const mount = kzalloc(sizeof(*mount), GFP_KERNEL);
	struct fs_context context = { { NULL } };
	int error;

	if (!mount)
		return ERR_PTR(-ENOMEM);
	mount->mnt_sb = &mount->sb;
	error = type->init_fs_context(&context);
	if (error) {
		kfree(mount);
		return ERR_PTR(error);
	}
	mount->sb.s_d_op = context.pseudo.dops;
	return mount;
}

void kern_unmount(struct vfsmount *mount)
{
	if (!IS_ERR_OR_NULL(mount))
		kfree(mount);
}

int simple_pin_fs(struct file_system_type *type, struct vfsmount **mount, int *count)
{
	if (!*mount) {
		struct vfsmount *const made = kern_mount(type);

		if (IS_ERR(made))
			return (int)PTR_ERR(made);
		*mount = made;
	}
	++*count;
	return 0;
}

void simple_release_fs(struct vfsmount **mount, int *count)
{
	BUG_ON(*count < 1);
	if (--*count)
		return;
	kern_unmount(*mount);
	*mount = NULL;
}

int nonseekable_open(struct inode *inode, struct file *file)
{
	(void)inode, (void)file;
	return 0;
}

loff_t noop_llseek(struct file *file, loff_t offset, int from)
{
	(void)offset, (void)from;
	return file->f_pos;
}

/* Programs with 32-bit pointers are not served by a 64-bit domain. */
long compat_ptr_ioctl(struct file *file, unsigned int command, unsigned long argument)
{
	(void)file, (void)command, (void)argument;
	return -ENOTTY;
}

char *dynamic_dname(char *to, int size, const char *format, ...)
{
	va_list list;

	va_start(list, format);
	vsnprintf(to, (size_t)size, format, list);
	va_end(list);
	return to;
}

int register_chrdev(unsigned int major, const char *name, const struct file_operations *operations)
{
	(void)name;
	for (struct chrdev *driver = drivers; driver < drivers + MAJORS; ++driver) {
		if (driver->operations && driver->major == major)
			return -EBUSY;
		if (driver->operations)
			continue;
		*driver = (struct chrdev){ major, operations };
		return 0;
	}
	return -EBUSY;
}

void unregister_chrdev(unsigned int major, const char *name)
{
	(void)name;
	for (struct chrdev *driver = drivers; driver < drivers + MAJORS; ++driver)
		if (driver->major == major)
			driver->operations = NULL;
}

struct file *ll_file_open(dev_t node, unsigned int flags)
{
	const struct file_operations *operations = NULL;
	struct inode *inode;
	struct file *file;
	int error;

	for (const struct chrdev *driver = drivers; driver < drivers + MAJORS; ++driver)
		if (driver->operations && driver->major == MAJOR(node))
			operations = driver->operations;
	if (!operations || !operations->open)
		return ERR_PTR(-ENXIO);
	inode = new_inode();
	if (!inode)
		return ERR_PTR(-ENOMEM);
	inode->i_rdev = node;
	file = new_file(inode, "node", operations, flags);
	if (!file) {
		iput(inode);
		return ERR_PTR(-ENOMEM);
	}
	/* The function may put the operations of one device in the place of the common ones. */
	error = operations->open(inode, file);
	if (!error)
		return file;
	iput(inode);
	kfree(file);
	return ERR_PTR(error);
}

struct file *file_clone_open(struct file *file)
{
	return ll_file_open(file->f_inode->i_rdev, file->f_flags);
}

int get_unused_fd_flags(unsigned int flags)
{
	struct ll_caller *const caller = current->caller;

	return caller ? ll_fd_reserve(caller, flags) : -EBADF;
}

void put_unused_fd(unsigned int fd)
{
	ll_fd_cancel(current->caller, fd);
}

void fd_install(unsigned int fd, struct file *file)
{
	ll_fd_install(current->caller, fd, file);
}

struct file *fget(unsigned int fd)
{
	struct ll_caller *const caller = current->caller;
	struct file *const file = caller ? ll_fd_find(caller, fd) : NULL;

	return file ? get_file(file) : NULL;
}

struct eventfd_ctx *eventfd_ctx_fdget(int fd)
{
	(void)fd;
	return ERR_PTR(-EOPNOTSUPP);
}

void eventfd_ctx_put(struct eventfd_ctx *event)
{
	(void)event;
}

void eventfd_signal(struct eventfd_ctx *event)
{
	(void)event;
}

unsigned long copy_from_user(void *to, const void __user *from, unsigned long size)
{
	struct ll_caller *const caller = current->caller;

	if (!size)
		return 0;
	ll_exec_may_sleep();
	if (caller && !ll_user_read(caller, to, (uintptr_t)from, size))
		return 0;
	/* What is not there must not be taken for what was there before. */
	memset(to, 0, size);
	return size;
}

unsigned long copy_to_user(void __user *to, const void *from, unsigned long size)
{
	struct ll_caller *const caller = current->caller;

	if (!size)
		return 0;
	ll_exec_may_sleep();
	return caller && !ll_user_write(caller, (uintptr_t)to, from, size) ? 0 : size;
}

unsigned long clear_user(void __user *to, unsigned long size)
{
	static const u8 zeros[256];

	while (size) {
		const unsigned long part = min(size, sizeof(zeros));

		if (copy_to_user(to, zeros, part))
			return size;
		to = (char *)to + part;
		size -= part;
	}
	return 0;
}

static void *duplicate(const void __user *from, size_t size, size_t more)
{
	char *copy;

	if (size > INT_MAX)
		return ERR_PTR(-ENOMEM);
	copy = kmalloc(size + more, GFP_KERNEL);
	if (!copy)
		return ERR_PTR(-ENOMEM);
	if (copy_from_user(copy, from, size)) {
		kfree(copy);
		return ERR_PTR(-EFAULT);
	}
	if (more)
		copy[size] = 0;
	return copy;
}

void *memdup_user(const void __user *from, size_t size)
{
	return duplicate(from, size, 0);
}

void *memdup_user_nul(const void __user *from, size_t size)
{
	return duplicate(from, size, 1);
}

/* A text may end right before memory that is not there, so no page is read before its turn. */
long strncpy_from_user(char *to, const char __user *from, long size)
{
	long done = 0;

	while (done < size) {
		const long part = min(size - done, (long)(PAGE_SIZE - offset_in_page(from + done)));
		size_t length;

		if (copy_from_user(to + done, from + done, (unsigned long)part))
			return -EFAULT;
		length = strnlen(to + done, (size_t)part);
		done += (long)length;
		if ((long)length < part)
			break;
	}
	return done;
}

/* The size counts the zero at the end, which must be there. */
char *strndup_user(const char __user *from, long size)
{
	char *text;
	long length;

	if (size <= 0)
		return ERR_PTR(-EINVAL);
	text = kmalloc((size_t)size, GFP_KERNEL);
	if (!text)
		return ERR_PTR(-ENOMEM);
	length = strncpy_from_user(text, from, size);
	if (length >= 0 && length < size)
		return text;
	kfree(text);
	return ERR_PTR(length < 0 ? length : -EINVAL);
}

bool capable(int capability)
{
	(void)capability;
	/* A thread of the domain itself may do anything. */
	return !current->caller || current->caller->admin;
}

struct pid *task_tgid(struct task_struct *task)
{
	static struct pid domain = { REFCOUNT_INIT(1), 0, LIST_HEAD_INIT(domain.entry) };

	return task->caller ? task->caller->pid : &domain;
}

int task_pid_nr(struct task_struct *task)
{
	return task_tgid(task)->number;
}

int task_tgid_vnr(struct task_struct *task)
{
	return task_tgid(task)->number;
}

struct pid *get_pid(struct pid *pid)
{
	if (pid)
		refcount_inc(&pid->count);
	return pid;
}

void put_pid(struct pid *pid)
{
	if (!pid || !refcount_dec_and_test(&pid->count))
		return;
	list_del(&pid->entry);
	kfree(pid);
}

struct pid *ll_pid(int number)
{
	struct pid *pid;

	list_for_each_entry(pid, &pids, entry)
		if (pid->number == number)
			return get_pid(pid);
	pid = kzalloc(sizeof(*pid), GFP_KERNEL);
	if (!pid)
		return NULL;
	refcount_set(&pid->count, 1);
	pid->number = number;
	list_add(&pid->entry, &pids);
	return pid;
}
