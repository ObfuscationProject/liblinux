/* SPDX-License-Identifier: MIT */
/*
 * Open files, the memory of the program behind a request, and its descriptors. The supervisor
 * has the descriptor table and the address space. The runtime only keeps the files themselves.
 */
#ifndef LL_FILE_H
#define LL_FILE_H

#include "buffer.h"
#include "lock.h"

typedef unsigned int __poll_t;
typedef unsigned int fmode_t;

#define MINORBITS 20
#define MAJOR(dev) ((unsigned int)((dev) >> MINORBITS))
#define MINOR(dev) ((unsigned int)((dev) & ((1u << MINORBITS) - 1)))
#define MKDEV(major, minor) (((dev_t)(major) << MINORBITS) | (minor))
#define old_encode_dev(dev) ((u16)(MAJOR(dev) << 8 | MINOR(dev)))

#define O_ACCMODE 3u
#define O_RDONLY 0u
#define O_WRONLY 1u
#define O_RDWR 2u
#define O_NONBLOCK 04000u
#define O_CLOEXEC 02000000u
#define O_EXCL 0200u
#define FMODE_READ 1u
#define FMODE_WRITE 2u
#define FMODE_UNSIGNED_OFFSET 0x2000u
#define FOP_UNSIGNED_OFFSET 1u
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

struct file;
struct inode;
struct dentry;
struct seq_file;
struct poll_table_struct;
struct module;
struct file_operations {
	void *owner;
	unsigned int fop_flags;
	loff_t (*llseek)(struct file *file, loff_t offset, int from);
	ssize_t (*read)(struct file *file, char __user *to, size_t size, loff_t *offset);
	ssize_t (*write)(struct file *file, const char __user *from, size_t size, loff_t *offset);
	__poll_t (*poll)(struct file *file, struct poll_table_struct *table);
	long (*unlocked_ioctl)(struct file *file, unsigned int command, unsigned long argument);
	long (*compat_ioctl)(struct file *file, unsigned int command, unsigned long argument);
	int (*mmap)(struct file *file, struct vm_area_struct *area);
	int (*open)(struct inode *inode, struct file *file);
	int (*release)(struct inode *inode, struct file *file);
	unsigned long (*get_unmapped_area)(struct file *file, unsigned long address, unsigned long size,
					   unsigned long offset, unsigned long flags);
	void (*show_fdinfo)(struct seq_file *text, struct file *file);
};
struct dentry_operations {
	void (*d_release)(struct dentry *entry);
	char *(*d_dname)(struct dentry *entry, char *to, int size);
};
struct super_block {
	const struct dentry_operations *s_d_op;
};
struct vfsmount {
	struct super_block *mnt_sb;
	struct super_block sb;
};
struct inode {
	refcount_t count;
	unsigned long i_ino;
	loff_t i_size;
	dev_t i_rdev;
	void *i_private;
	struct address_space *i_mapping, i_data;
};
struct dentry {
	struct {
		const char *name;
	} d_name;
	void *d_fsdata;
	struct inode *d_inode;
};
struct path {
	struct vfsmount *mnt;
	struct dentry *dentry;
};
struct file {
	atomic_long_t f_ref;
	const struct file_operations *f_op;
	struct inode *f_inode;
	struct address_space *f_mapping;
	void *private_data;
	unsigned int f_flags;
	fmode_t f_mode;
	loff_t f_pos;
	struct path f_path;
	struct dentry dentry;
	struct work_struct release;
	/* The supervisor's name for it, and its place among those that the supervisor knows. */
	u32 id;
	unsigned int installed;
	struct list_head known;
	/* Queues that can change the answer of the last poll. */
	struct ll_watch {
		wait_queue_entry_t entry;
		wait_queue_head_t *queue;
	} watches[3];
};
#define file_inode(file) ((file)->f_inode)
#define inode_set_bytes(inode, bytes) ((void)(inode), (void)(bytes))
#define iminor(inode) MINOR((inode)->i_rdev)
#define imajor(inode) MAJOR((inode)->i_rdev)
#define file_count(file) atomic_long_read(&(file)->f_ref)
#define replace_fops(file, next) ((void)((file)->f_op = (next)))
#define fops_get(operations) (operations)
#define fops_put(operations) ((void)(operations))
#define DEFINE_DEBUGFS_ATTRIBUTE(name, get, set, format) \
	static const struct file_operations name __maybe_unused = { .owner = NULL }

static inline struct file *get_file(struct file *file)
{
	atomic64_inc(&file->f_ref);
	return file;
}
static inline bool file_ref_get(atomic_long_t *count)
{
	if (!atomic64_read(count))
		return false;
	atomic64_inc(count);
	return true;
}
/* The last reference ends the file from a worker, so the caller may hold any lock. */
void fput(struct file *file);

/* Files without a name. */
struct fs_context;
struct pseudo_fs_context {
	const struct dentry_operations *dops;
};
struct fs_context {
	struct pseudo_fs_context pseudo;
};
struct file_system_type {
	const char *name;
	void *owner;
	int (*init_fs_context)(struct fs_context *context);
	void (*kill_sb)(struct super_block *super);
};
#define DMA_BUF_MAGIC 0x444d4142
#define init_pseudo(context, magic) ((void)(magic), &(context)->pseudo)
void kill_anon_super(struct super_block *super);
struct vfsmount *kern_mount(struct file_system_type *type);
void kern_unmount(struct vfsmount *mount);
int simple_pin_fs(struct file_system_type *type, struct vfsmount **mount, int *count);
void simple_release_fs(struct vfsmount **mount, int *count);
struct inode *alloc_anon_inode(struct super_block *super);
void iput(struct inode *inode);
struct file *alloc_file_pseudo(struct inode *inode, struct vfsmount *mount, const char *name, unsigned int flags,
			       const struct file_operations *operations);
struct file *anon_inode_getfile(const char *name, const struct file_operations *operations, void *data,
				unsigned int flags);
int anon_inode_getfd(const char *name, const struct file_operations *operations, void *data, unsigned int flags);
/* Another file of the same node. */
struct file *file_clone_open(struct file *file);
int nonseekable_open(struct inode *inode, struct file *file);
loff_t noop_llseek(struct file *file, loff_t offset, int from);
#define no_llseek NULL
long compat_ptr_ioctl(struct file *file, unsigned int command, unsigned long argument);
char *dynamic_dname(char *to, int size, const char *format, ...) __printf(3, 4);

int register_chrdev(unsigned int major, const char *name, const struct file_operations *operations);
void unregister_chrdev(unsigned int major, const char *name);
/* For the requests of the supervisor: opens a node of a registered number. */
struct file *ll_file_open(dev_t node, unsigned int flags);
/* The events that are there. When they may be different, the function below is called once. */
__poll_t ll_file_poll(struct file *file, __poll_t wanted);
void ll_file_changed(struct file *file);

/* The program behind a request. The functions below take it from the current thread, and refuse without one. */
struct ll_caller {
	struct pid *pid;
	bool admin;
	/* The name of the request for the supervisor. */
	u32 place;
	char name[16];
};
/* What the exchange or a test provides. 0 or -EFAULT. */
int ll_user_read(const struct ll_caller *caller, void *to, u64 from, size_t size);
int ll_user_write(const struct ll_caller *caller, u64 to, const void *from, size_t size);
/* A free number, or an error. It stays taken until it is given back or gets its file. */
int ll_fd_reserve(const struct ll_caller *caller, unsigned int flags);
void ll_fd_cancel(const struct ll_caller *caller, unsigned int fd);
/* The descriptor has the caller's reference from now on. */
void ll_fd_install(const struct ll_caller *caller, unsigned int fd, struct file *file);
/* Without a reference of its own. NULL for files of others. */
struct file *ll_fd_find(const struct ll_caller *caller, unsigned int fd);
/* The one with this number, now with one more reference. NULL without memory. */
struct pid *ll_pid(int number);

/* Descriptors of the program behind the current request. */
int get_unused_fd_flags(unsigned int flags);
void put_unused_fd(unsigned int fd);
void fd_install(unsigned int fd, struct file *file);
/* Only a file that this domain made, or NULL. */
struct file *fget(unsigned int fd);
struct fd {
	struct file *file;
};
#define fd_file(fd) ((fd).file)
#define fd_empty(fd) (!(fd).file)
static inline struct fd fdget(unsigned int fd)
{
	return (struct fd){ fget(fd) };
}
static inline void fdput(struct fd fd)
{
	if (fd.file)
		fput(fd.file);
}
typedef struct fd class_fd_t;
static inline struct fd class_fd_constructor(unsigned int fd)
{
	return fdget(fd);
}
static inline void class_fd_destructor(const struct fd *fd)
{
	fdput(*fd);
}
#define CLASS(name, variable) ll_guard_named(name, variable)

struct eventfd_ctx;
/* Events of the native system are not reachable from here: -EOPNOTSUPP. */
struct eventfd_ctx *eventfd_ctx_fdget(int fd);
void eventfd_ctx_put(struct eventfd_ctx *event);
void eventfd_signal(struct eventfd_ctx *event);

/* The number of bytes that were not copied. */
unsigned long copy_from_user(void *to, const void __user *from, unsigned long size);
unsigned long copy_to_user(void __user *to, const void *from, unsigned long size);
unsigned long clear_user(void __user *to, unsigned long size);
#define u64_to_user_ptr(address) ((void __user *)(uintptr_t)(address))
#define access_ok(address, size) ((void)(address), (void)(size), true)
#define get_user(value, from) \
	({ __typeof__(*(from)) read_; const int bad_ = copy_from_user(&read_, from, sizeof(read_)) ? -EFAULT : 0; \
	   (value) = bad_ ? (__typeof__(value))0 : (__typeof__(value))read_; bad_; })
#define put_user(value, to) \
	({ const __typeof__(*(to)) written_ = (__typeof__(*(to)))(value); \
	   copy_to_user(to, &written_, sizeof(written_)) ? -EFAULT : 0; })
void *memdup_user(const void __user *from, size_t size);
/* With a zero behind it. */
void *memdup_user_nul(const void __user *from, size_t size);
char *strndup_user(const char __user *from, long size);
#define memdup_array_user(from, count, size) memdup_user(from, ll_struct_bytes(0, size, count))
#define vmemdup_array_user(from, count, size) memdup_array_user(from, count, size)
#define vmemdup_user(from, size) memdup_user(from, size)

/* The length, or the whole room when there was no end. */
long strncpy_from_user(char *to, const char __user *from, long size);

/* Readiness. The table is told of every queue that can change the answer. */
typedef struct poll_table_struct {
	void (*queue)(struct file *file, wait_queue_head_t *queue, struct poll_table_struct *table);
	__poll_t wanted;
} poll_table;
#define EPOLLIN 1u
#define EPOLLPRI 2u
#define EPOLLOUT 4u
#define EPOLLERR 8u
#define EPOLLHUP 16u
#define EPOLLRDNORM 0x40u
#define EPOLLWRNORM 0x100u
static inline void poll_wait(struct file *file, wait_queue_head_t *queue, poll_table *table)
{
	if (table && table->queue)
		table->queue(file, queue, table);
}
#define poll_does_not_wait(table) (!(table) || !(table)->queue)
#define poll_requested_events(table) ((table) ? (table)->wanted : ~0u)
#define wake_up_poll(at, events) \
	__wake_up(at, TASK_INTERRUPTIBLE | TASK_UNINTERRUPTIBLE, 1, (void *)(uintptr_t)(events))
#define wake_up_interruptible_poll(at, events) __wake_up(at, TASK_INTERRUPTIBLE, 1, (void *)(uintptr_t)(events))
#define wake_up_locked_poll(at, events) wake_up_poll(at, events)

/* Numbers of an ioctl. */
#define _IOC_NRSHIFT 0
#define _IOC_TYPESHIFT 8
#define _IOC_SIZESHIFT 16
#define _IOC_DIRSHIFT 30
#define _IOC_NONE 0u
#define _IOC_WRITE 1u
#define _IOC_READ 2u
#define _IOC(direction, type, number, size) \
	(((direction) << _IOC_DIRSHIFT) | ((type) << _IOC_TYPESHIFT) | ((number) << _IOC_NRSHIFT) | \
	 ((unsigned int)(size) << _IOC_SIZESHIFT))
#define _IO(type, number) _IOC(_IOC_NONE, type, number, 0)
#define _IOR(type, number, record) _IOC(_IOC_READ, type, number, sizeof(record))
#define _IOW(type, number, record) _IOC(_IOC_WRITE, type, number, sizeof(record))
#define _IOWR(type, number, record) _IOC(_IOC_READ | _IOC_WRITE, type, number, sizeof(record))
#define _IOC_DIR(command) ((command) >> _IOC_DIRSHIFT)
#define _IOC_TYPE(command) (((command) >> _IOC_TYPESHIFT) & 0xff)
#define _IOC_NR(command) (((command) >> _IOC_NRSHIFT) & 0xff)
#define _IOC_SIZE(command) (((command) >> _IOC_SIZESHIFT) & 0x3fff)
#define IOC_IN (_IOC_WRITE << _IOC_DIRSHIFT)
#define IOC_OUT (_IOC_READ << _IOC_DIRSHIFT)
#define IOC_INOUT (IOC_IN | IOC_OUT)

/* Who asks. */
struct pid {
	refcount_t count;
	int number;
	struct list_head entry;
};
#define CAP_SYS_ADMIN 21
#define CAP_SYS_NICE 23
bool capable(int capability);
#define perfmon_capable() capable(CAP_SYS_ADMIN)
struct pid *task_tgid(struct task_struct *task);
int task_tgid_vnr(struct task_struct *task);
int task_pid_nr(struct task_struct *task);
#define task_pid_vnr(task) task_pid_nr(task)
#define overflowuid 65534
struct pid *get_pid(struct pid *pid);
void put_pid(struct pid *pid);
static inline int pid_vnr(const struct pid *pid)
{
	return pid ? pid->number : 0;
}
#define pid_nr(pid) pid_vnr(pid)
/* Other programs are not visible. */
#define PIDTYPE_PID 0
#define PIDTYPE_TGID 1
static inline struct task_struct *pid_task(struct pid *pid, int type)
{
	(void)pid, (void)type;
	return NULL;
}

#endif
