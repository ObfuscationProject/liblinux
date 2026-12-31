/* SPDX-License-Identifier: MIT */
/* Requests of programs for the files of the driver. Each one runs in a thread of its own. */
#include <ll/file.h>
#include <ll/misc.h>
#include <ll/model.h>

#include "runtime.h"

const u32 ll_service = LL_GRAPHICS;
u64 ll_generation;

struct request {
	struct ll_caller caller;
	ll_request_record record;
	/* NULL when the place is free. */
	struct task_struct *task;
	/* What goes with the result of LL_FILE_MAP. */
	u64 where;
	u32 how;
};
struct mapping {
	struct list_head entry;
	struct vm_area_struct area;
	struct work_struct work;
	u32 id;
};

static ll_graphics *shared;
static u8 *window;
static struct request requests[LL_REQUESTS];
static unsigned int running;
static DECLARE_WAIT_QUEUE_HEAD(finished);
#define BUCKETS 64
static struct list_head files[BUCKETS], mappings;
static u32 last_file, last_mapping;

void ll_service_init(void *region)
{
	shared = region;
	window = (u8 *)region + LL_WINDOW_OFFSET;
	memset(requests, 0, sizeof(requests));
	running = 0;
	last_file = last_mapping = 0;
	for (unsigned int i = 0; i < BUCKETS; ++i)
		INIT_LIST_HEAD(&files[i]);
	INIT_LIST_HEAD(&mappings);
	init_waitqueue_head(&finished);
}

void ll_service_start(void)
{
	bool any = false;

	for (unsigned int i = 0; i < LL_NODES; ++i)
		any |= shared->nodes[i].name[0] != 0;
	if (!any)
		ll_panic("the driver did not take the device");
	__atomic_store_n(&shared->generation, ll_generation, __ATOMIC_RELEASE);
}

void ll_service_park(void)
{
}

bool ll_service_run(void)
{
	return false;
}

bool ll_service_waiting(void)
{
	return false;
}

int ll_service_budget(int weight)
{
	return weight;
}

/* The supervisor counts frames of a network card with it. */
u64 ll_bus_completed(void)
{
	return 0;
}

void ll_service_log(const char *line)
{
	if (shared)
		memcpy(shared->text, line, sizeof(shared->text));
}

/* A call that belongs to a request, or to nobody. */
static u32 call(ll_message *message, const struct ll_caller *caller)
{
	message->handle = ll_device;
	message->offset = caller ? caller->place : LL_NOBODY;
	return ll_request(message);
}

/* A refusal of something that the supervisor never refuses ends the domain. */
static void tell(ll_message message, const struct ll_caller *caller)
{
	if (call(&message, caller))
		ll_panic("the supervisor refused an operation");
}

int ll_user_read(const struct ll_caller *caller, void *to, u64 from, size_t size)
{
	while (size) {
		const u32 part = (u32)min(size, (size_t)LL_WINDOW);
		ll_message message = { .operation = LL_COPY_IN, .value = from, .length = part };

		if (call(&message, caller))
			return -EFAULT;
		memcpy(to, window, part);
		to = (u8 *)to + part;
		from += part;
		size -= part;
	}
	return 0;
}

int ll_user_write(const struct ll_caller *caller, u64 to, const void *from, size_t size)
{
	while (size) {
		const u32 part = (u32)min(size, (size_t)LL_WINDOW);
		ll_message message = { .operation = LL_COPY_OUT, .value = to, .length = part };

		memcpy(window, from, part);
		if (call(&message, caller))
			return -EFAULT;
		from = (const u8 *)from + part;
		to += part;
		size -= part;
	}
	return 0;
}

static struct file *file_of(u32 id)
{
	struct file *file;

	list_for_each_entry(file, &files[id % BUCKETS], known)
		if (file->id == id)
			return file;
	return NULL;
}

/* One more reference that the supervisor holds. */
static u32 name_file(struct file *file)
{
	if (!file->installed++) {
		do
			++last_file;
		while (!last_file || last_file > INT_MAX || file_of(last_file));
		file->id = last_file;
		list_add(&file->known, &files[file->id % BUCKETS]);
	}
	return file->id;
}

static void release_file(u32 id, u32 times)
{
	struct file *const file = file_of(id);

	if (!file || !times || times > file->installed)
		ll_panic("the supervisor released an unknown file");
	file->installed -= times;
	if (!file->installed) {
		list_del_init(&file->known);
		file->id = 0;
	}
	while (times--)
		fput(file);
}

int ll_fd_reserve(const struct ll_caller *caller, unsigned int flags)
{
	ll_message message = { .operation = LL_FD_RESERVE, .flags = flags };

	return call(&message, caller) ? -EMFILE : (int)message.value;
}

void ll_fd_cancel(const struct ll_caller *caller, unsigned int fd)
{
	tell((ll_message){ .operation = LL_FD_CANCEL, .value = fd }, caller);
}

void ll_fd_install(const struct ll_caller *caller, unsigned int fd, struct file *file)
{
	tell((ll_message){ .operation = LL_FD_INSTALL, .value = fd, .auxiliary = name_file(file), .flags = file->f_flags },
	     caller);
}

struct file *ll_fd_find(const struct ll_caller *caller, unsigned int fd)
{
	ll_message message = { .operation = LL_FD_FIND, .value = fd };

	return call(&message, caller) ? NULL : file_of((u32)message.auxiliary);
}

void ll_file_changed(struct file *file)
{
	if (file->installed)
		tell((ll_message){ .operation = LL_FILE_WAKE, .value = file->id }, NULL);
}

void ll_unmap_programs(struct address_space *space, loff_t from, loff_t size)
{
	(void)space;
	tell((ll_message){ .operation = LL_FILE_UNMAP, .value = (u64)from, .auxiliary = (u64)size }, NULL);
}

int ll_pages_get(struct ll_buffer *buffer)
{
	ll_message message = { .operation = LL_PAGES_GET, .length = (u32)buffer->count };

	if (call(&message, current->caller))
		return -ENOMEM;
	if (message.value >= LL_SET_MAX)
		ll_panic("a page set with a strange number");
	buffer->id = (u32)message.value;
	for (unsigned long first = 0; first < buffer->count; first += LL_WINDOW / 8) {
		const u32 count = (u32)min(buffer->count - first, (unsigned long)LL_WINDOW / 8);

		tell((ll_message){ .operation = LL_PAGES_BUS, .value = buffer->id, .auxiliary = first, .length = count },
		     NULL);
		memcpy(buffer->bus + first, window, count * sizeof(u64));
	}
	return 0;
}

void ll_pages_put(struct ll_buffer *buffer)
{
	tell((ll_message){ .operation = LL_PAGES_PUT, .value = buffer->id }, NULL);
}

void *ll_pages_map(struct ll_buffer *buffer, unsigned int type)
{
	ll_message message = { .operation = LL_PAGES_MAP, .value = buffer->id, .flags = type };

	return call(&message, NULL) ? NULL : (void *)(uintptr_t)message.value;
}

void ll_pages_unmap(struct ll_buffer *buffer)
{
	tell((ll_message){ .operation = LL_PAGES_UNMAP, .value = buffer->id }, NULL);
}

static void close_mapping(struct work_struct *work)
{
	struct mapping *const mapping = container_of(work, struct mapping, work);
	struct vm_area_struct *const area = &mapping->area;

	if (area->vm_ops && area->vm_ops->close)
		area->vm_ops->close(area);
	fput(area->vm_file);
	kfree(mapping);
}

static void release_mapping(u32 id)
{
	struct mapping *mapping;

	list_for_each_entry(mapping, &mappings, entry) {
		if (mapping->id != id)
			continue;
		list_del(&mapping->entry);
		schedule_work(&mapping->work);
		return;
	}
	ll_panic("the supervisor released an unknown mapping");
}

/* Asks the driver for all pages at once, because no fault of a program comes here later. */
static long map(struct request *request, struct file *file)
{
	const ll_request_record *const record = &request->record;
	const unsigned long pages = record->length >> PAGE_SHIFT;
	struct vm_area_struct *area;
	struct mapping *mapping;
	long error;

	if (!pages || pages > LL_SET_PAGES_MAX || record->length % PAGE_SIZE || record->offset % PAGE_SIZE)
		return -EINVAL;
	if (!file->f_op->mmap)
		return -ENODEV;
	mapping = kzalloc(sizeof(*mapping), GFP_KERNEL);
	if (!mapping)
		return -ENOMEM;
	INIT_WORK(&mapping->work, close_mapping);
	area = &mapping->area;
	area->vm_start = record->argument;
	area->vm_end = record->argument + record->length;
	area->vm_pgoff = record->offset >> PAGE_SHIFT;
	area->vm_flags = VM_SHARED | VM_MAYREAD | VM_MAYWRITE | (record->flags & (VM_READ | VM_WRITE));
	area->vm_file = get_file(file);
	error = file->f_op->mmap(file, area);
	if (error) {
		fput(area->vm_file);
		kfree(mapping);
		return error;
	}
	while (area->ll_count < pages && area->vm_ops && area->vm_ops->fault) {
		struct vm_fault fault = { .vma = area, .address = area->vm_start + (area->ll_count << PAGE_SHIFT),
					  .pgoff = area->vm_pgoff + area->ll_count };
		const unsigned long before = area->ll_count;

		if (area->vm_ops->fault(&fault) != VM_FAULT_NOPAGE || area->ll_count == before)
			break;
		cond_resched();
	}
	if (area->ll_count != pages) {
		schedule_work(&mapping->work);
		return -EIO;
	}
	request->how = area->vm_page_prot.type | (area->vm_flags & VM_WRITE ? LL_MAP_WRITE : 0);
	if (area->ll_frame & LL_FRAME_SET) {
		request->how |= LL_MAP_SET;
		request->where = (area->ll_frame & ~LL_FRAME_SET) >> LL_FRAME_PAGES << 32 |
				 (area->ll_frame & ((1ul << LL_FRAME_PAGES) - 1));
	} else {
		request->where = (u64)area->ll_frame << PAGE_SHIFT;
	}
	do
		++last_mapping;
	while (!last_mapping || last_mapping > INT_MAX);
	mapping->id = last_mapping;
	list_add(&mapping->entry, &mappings);
	return mapping->id;
}

static long answer(struct request *request)
{
	const ll_request_record *const record = &request->record;
	struct file *file;

	if (record->kind == LL_FILE_OPEN) {
		file = ll_file_open(MKDEV((u32)record->argument >> MINORBITS, MINOR((u32)record->argument)),
				    record->flags & ~LL_ADMIN);
		return IS_ERR(file) ? PTR_ERR(file) : (long)name_file(file);
	}
	if (record->kind == LL_SCREEN_SHOW)
		return ll_screen_show((u32)record->offset, (u32)(record->offset >> 32), (u32)record->length,
				      (u32)(record->length >> 32));
	file = file_of(record->file);
	if (!file)
		return -EBADF;
	switch (record->kind) {
	case LL_FILE_IOCTL:
		return file->f_op->unlocked_ioctl ?
			       file->f_op->unlocked_ioctl(file, record->command, record->argument) : -ENOTTY;
	case LL_FILE_READ:
		file->f_flags = (file->f_flags & ~O_NONBLOCK) | (record->flags & O_NONBLOCK);
		return file->f_op->read ? file->f_op->read(file, (void __user *)record->argument, record->length,
							   &file->f_pos) : -EINVAL;
	case LL_FILE_SEEK:
		return file->f_op->llseek ? file->f_op->llseek(file, (loff_t)record->argument, (int)record->command) :
					    -ESPIPE;
	case LL_FILE_POLL:
		return ll_file_poll(file, record->command);
	case LL_FILE_MAP:
		return map(request, file);
	default:
		return -EINVAL;
	}
}

static void reply(struct request *request, long result)
{
	const struct ll_caller caller = request->caller;
	const ll_message message = { .operation = LL_REPLY, .value = (u64)result, .auxiliary = request->where,
				     .flags = request->how };

	put_pid(request->caller.pid);
	request->task = NULL;
	--running;
	/* The place may be taken by the next request as soon as the supervisor knows. */
	tell(message, &caller);
	wake_up_all(&finished);
}

static void serve(void *data)
{
	struct request *const request = data;

	current->caller = &request->caller;
	reply(request, answer(request));
}

static void begin(u32 place, u64 number)
{
	struct request *const request = &requests[place];
	ll_request_record *const record = &request->record;

	if (request->task)
		ll_panic("a request in a taken place");
	memset(request, 0, sizeof(*request));
	*record = shared->requests[place];
	if (record->number != number)
		ll_panic("a request that is not there");
	if (record->kind == LL_FILE_RELEASE) {
		release_file(record->file, (u32)record->length);
		return;
	}
	if (record->kind == LL_MAP_RELEASE) {
		release_mapping(record->command);
		return;
	}
	request->caller = (struct ll_caller){ .pid = ll_pid((int)record->process), .admin = record->flags & LL_ADMIN,
					      .place = place };
	memcpy(request->caller.name, record->name, sizeof(record->name));
	request->caller.name[sizeof(record->name) - 1] = 0;
	++running;
	request->task = request->caller.pid ? ll_thread_create(serve, request, request->caller.name) : NULL;
	if (!request->task)
		reply(request, -ENOMEM);
}

static void interrupt(struct request *request)
{
	request->task->signalled = true;
	(void)wake_up_state(request->task, TASK_INTERRUPTIBLE);
}

bool ll_service_event(const ll_message *event)
{
	if (event->offset >= LL_REQUESTS)
		return false;
	switch (event->operation) {
	case LL_REQUEST:
		begin(event->offset, event->auxiliary);
		return true;
	case LL_CANCEL:
		/* It may have ended in the meantime. */
		if (requests[event->offset].task && requests[event->offset].record.number == event->auxiliary)
			interrupt(&requests[event->offset]);
		return true;
	default:
		return false;
	}
}

void ll_service_stop(void)
{
	struct mapping *mapping, *next;
	struct file *file;

	for (unsigned int i = 0; i < LL_REQUESTS; ++i)
		if (requests[i].task)
			interrupt(&requests[i]);
	if (!wait_event_timeout(finished, !running, 3 * HZ))
		ll_panic("a request does not end");
	list_for_each_entry_safe(mapping, next, &mappings, entry) {
		list_del(&mapping->entry);
		schedule_work(&mapping->work);
	}
	for (unsigned int i = 0; i < BUCKETS; ++i)
		while (!list_empty(&files[i])) {
			file = list_first_entry(&files[i], struct file, known);
			release_file(file->id, file->installed);
		}
	flush_workqueue(system_wq);
}

void ll_node_add(const char *name, u32 device)
{
	for (unsigned int i = 0; i < LL_NODES; ++i) {
		if (shared->nodes[i].name[0])
			continue;
		shared->nodes[i].device = device;
		(void)strscpy(shared->nodes[i].name, name, sizeof(shared->nodes[i].name));
		return;
	}
	ll_panic("too many nodes");
}

void ll_node_remove(u32 device)
{
	for (unsigned int i = 0; i < LL_NODES; ++i)
		if (shared->nodes[i].name[0] && shared->nodes[i].device == device)
			memset(&shared->nodes[i], 0, sizeof(shared->nodes[i]));
}

void ll_screen_new(const ll_screen *screen)
{
	static u32 serial;

	shared->screen = *screen;
	if (screen->width)
		shared->screen.serial = ++serial ? serial : ++serial;
	tell((ll_message){ .operation = LL_SCREEN_NEW }, NULL);
}

void ll_device_changed(char *const texts[])
{
	(void)texts;
	tell((ll_message){ .operation = LL_SCREEN_NEW }, NULL);
}
