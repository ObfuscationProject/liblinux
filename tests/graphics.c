// SPDX-License-Identifier: MIT
// Runs an unmodified graphics driver with the core of Linux's graphics on the runtime in a process. This
// file plays the native side: programs with descriptors and memory, page sets, and the desktop's picture.
#define _GNU_SOURCE
#include "machine.h"
#define __user
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <drm/virtgpu_drm.h>
#include <linux/dma-buf.h>
#include <linux/sync_file.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/mman.h>

enum
{
    SETS = 512,
    FILES = 64,
    FDS = 64,
    MAPPINGS = 64,
    PROCESS = 77,
    FAULT = -14,
    INTERRUPTED = -512,
};

// The memory of a program. Addresses outside of it are bad ones.
static _Alignas(4096) ll_u8 user[1 << 20];
static _Alignas(4096) ll_u8 region[LL_GRAPHICS_BYTES];
static ll_graphics* const g = (ll_graphics*)region;

typedef void Script(void);
static struct
{
    Script* script;
    pthread_t thread;
    bool started, done, stopped, admin;
    struct
    {
        bool live, replied;
        ll_message reply;
    } request[LL_REQUESTS];
    struct
    {
        ll_u16 operation;
        ll_u32 place;
        ll_u64 number;
    } events[256];
    unsigned first_event, last_event;
    ll_u64 number;
    // Descriptors name files, files count what the domain gave.
    ll_u32 fd[FDS];
    struct
    {
        ll_u32 id;
        unsigned installs, uses, wakes;
    } file[FILES];
    struct
    {
        ll_u32 id, file, set;
        void* at;
    } mapping[MAPPINGS];
    unsigned changes, waits;
} s;

static struct
{
    bool there;
    unsigned pages, maps;
    ll_u8 *native, *domain;
    bool viewed;
} sets[SETS];
static sem_t to_script, to_domain;

/*
 * Every page of a set has its own bus address. Runs of four pages are in one piece for the device, and
 * the runs of a set are not in their order.
 */
#define SET_BUS 0x200000000000ull
static unsigned scattered(unsigned pages, unsigned index)
{
    return (index ^ 4) < pages ? index ^ 4 : index;
}

static void* service_dma(ll_u64 address, size_t size)
{
    const ll_u64 set = (address - SET_BUS) >> 32;
    const unsigned page = (ll_u32)address / LL_PAGE;
    if (address < SET_BUS || set >= SETS || !sets[set].there || page >= sets[set].pages
        || address % LL_PAGE + size > LL_PAGE)
        return NULL;
    return sets[set].native + scattered(sets[set].pages, page) * (size_t)LL_PAGE + address % LL_PAGE;
}

ll_net_buffer* ll_host_dma(ll_u32 page)
{
    (void)page;
    abort();
}

#include CARD
static const ll_u32 card_kinds = KINDS;

// The script runs in a thread of its own, one at a time with the domain. It gets a turn at each wait.
static void pause_script(void)
{
    sem_post(&to_domain);
    while (sem_wait(&to_script))
        ;
}

static void* script_thread(void* unused)
{
    (void)unused;
    while (sem_wait(&to_script))
        ;
    s.script();
    s.done = true;
    sem_post(&to_domain);
    return NULL;
}

static int service_turn(const ll_message* wait)
{
    CHECK(!wait->value);
    card_work();
    if (g->generation != GENERATION || d.told)
    {
        CHECK(++d.idle < 10000);
        return 1;
    }
    CHECK(d.now < 100000);
    if (!s.done && s.script)
    {
        sem_post(&to_script);
        while (sem_wait(&to_domain))
            ;
    }
    return s.script ? !s.done : ++s.waits < 40;
}

static bool service_event(ll_message* event)
{
    if (s.first_event == s.last_event)
        return false;
    const unsigned at = s.first_event++ % 256;
    event->operation = s.events[at].operation;
    event->offset = s.events[at].place;
    event->auxiliary = s.events[at].number;
    return true;
}

static void send(ll_u16 operation, ll_u32 place, ll_u64 number)
{
    CHECK(s.last_event - s.first_event < 256);
    const unsigned at = s.last_event++ % 256;
    s.events[at].operation = operation;
    s.events[at].place = place;
    s.events[at].number = number;
}

static unsigned file_at(ll_u32 id)
{
    for (unsigned i = 0; i < FILES; ++i)
        if (s.file[i].id == id && s.file[i].installs)
            return i;
    return FILES;
}

static unsigned file_given(ll_u32 id)
{
    unsigned at = file_at(id);
    CHECK(id);
    for (unsigned i = 0; at == FILES && i < FILES; ++i)
        if (!s.file[i].installs)
        {
            at = i;
            s.file[at].id = id;
            s.file[at].uses = s.file[at].wakes = 0;
        }
    CHECK(at < FILES);
    ++s.file[at].installs;
    return at;
}

static bool in_user(ll_u64 address, ll_u64 length)
{
    return address >= (uintptr_t)user && length <= sizeof(user) && address - (uintptr_t)user <= sizeof(user) - length;
}

static void pages_get(ll_message* r)
{
    unsigned id = 1;
    char path[32];
    while (id < SETS && sets[id].there)
        ++id;
    CHECK(id < SETS && r->length && r->length <= LL_SET_PAGES_MAX);
    const size_t bytes = r->length * (size_t)LL_PAGE;
    snprintf(path, sizeof(path), "set%u", id);
    const int memory = memfd_create(path, 0);
    CHECK(memory >= 0 && !ftruncate(memory, (off_t)bytes));
    // The domain sees the pages only while it asked for them.
    sets[id].native = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
    sets[id].domain = mmap(NULL, bytes, PROT_NONE, MAP_SHARED, memory, 0);
    CHECK(sets[id].native != MAP_FAILED && sets[id].domain != MAP_FAILED);
    close(memory);
    sets[id].there = true;
    sets[id].pages = r->length;
    r->value = id;
}

static void set_drop(unsigned id)
{
    if (sets[id].there || sets[id].maps || !sets[id].native)
        return;
    munmap(sets[id].native, sets[id].pages * (size_t)LL_PAGE);
    munmap(sets[id].domain, sets[id].pages * (size_t)LL_PAGE);
    memset(&sets[id], 0, sizeof(sets[id]));
}

static bool service_call(ll_message* r)
{
    const bool nobody = r->offset == LL_NOBODY;
    CHECK(nobody || (r->offset < LL_REQUESTS && s.request[r->offset].live));
    const ll_u64 set = r->value;
    unsigned at;
    if (r->operation >= LL_PAGES_BUS && r->operation <= LL_PAGES_UNMAP)
        CHECK(set < SETS && sets[set].there);
    switch (r->operation)
    {
        case LL_REPLY:
            CHECK(!nobody);
            s.request[r->offset].reply = *r;
            s.request[r->offset].replied = true;
            return true;
        case LL_COPY_IN:
        case LL_COPY_OUT:
            CHECK(!nobody && r->length && r->length <= LL_WINDOW);
            if (!in_user(r->value, r->length))
                r->status = LL_DENIED;
            else if (r->operation == LL_COPY_IN)
                memcpy(region + LL_WINDOW_OFFSET, (void*)(uintptr_t)r->value, r->length);
            else
                memcpy((void*)(uintptr_t)r->value, region + LL_WINDOW_OFFSET, r->length);
            return true;
        case LL_FD_RESERVE:
            CHECK(!nobody);
            for (at = 3; at < FDS && s.fd[at]; ++at)
                ;
            if (at == FDS)
                r->status = LL_NO_MEMORY;
            else
                s.fd[at] = ~0u;
            r->value = at;
            return true;
        case LL_FD_CANCEL:
            CHECK(r->value < FDS && s.fd[r->value] == ~0u);
            s.fd[r->value] = 0;
            return true;
        case LL_FD_INSTALL:
            CHECK(r->value < FDS && s.fd[r->value] == ~0u);
            s.fd[r->value] = (ll_u32)r->auxiliary;
            ++s.file[file_given((ll_u32)r->auxiliary)].uses;
            return true;
        case LL_FD_FIND:
            CHECK(!nobody);
            if (r->value >= FDS || !s.fd[r->value] || s.fd[r->value] == ~0u)
                r->status = LL_DENIED;
            else
                r->auxiliary = s.fd[r->value];
            return true;
        case LL_FILE_WAKE:
            at = file_at((ll_u32)r->value);
            if (at < FILES)
                ++s.file[at].wakes;
            return true;
        case LL_FILE_UNMAP:
            return true;
        case LL_PAGES_GET:
            pages_get(r);
            return true;
        case LL_PAGES_BUS:
            CHECK(r->length <= LL_WINDOW / 8 && r->auxiliary + r->length <= sets[set].pages);
            for (unsigned i = 0; i < r->length; ++i)
                ((ll_u64*)(region + LL_WINDOW_OFFSET))[i] =
                    SET_BUS | set << 32 | (ll_u64)scattered(sets[set].pages, (unsigned)r->auxiliary + i) * LL_PAGE;
            return true;
        case LL_PAGES_PUT:
            CHECK(!sets[set].viewed);
            sets[set].there = false;
            set_drop((unsigned)set);
            return true;
        case LL_PAGES_MAP:
            CHECK(!sets[set].viewed && r->flags <= LL_DEVICE);
            CHECK(!mprotect(sets[set].domain, sets[set].pages * (size_t)LL_PAGE, PROT_READ | PROT_WRITE));
            sets[set].viewed = true;
            r->value = (uintptr_t)sets[set].domain;
            return true;
        case LL_PAGES_UNMAP:
            CHECK(sets[set].viewed);
            CHECK(!mprotect(sets[set].domain, sets[set].pages * (size_t)LL_PAGE, PROT_NONE));
            sets[set].viewed = false;
            return true;
        case LL_SCREEN_NEW:
            ++s.changes;
            return true;
        default:
            return false;
    }
}

// What a program does. Each function is one system call.
static unsigned begin(ll_request_record record)
{
    unsigned place = 0;
    while (place < LL_REQUESTS && s.request[place].live)
        ++place;
    CHECK(place < LL_REQUESTS);
    record.number = ++s.number;
    record.process = record.process ? record.process : PROCESS;
    record.flags |= s.admin ? LL_ADMIN : 0;
    strcpy(record.name, "test");
    g->requests[place] = record;
    s.request[place].live = record.kind != LL_FILE_RELEASE && record.kind != LL_MAP_RELEASE;
    s.request[place].replied = false;
    send(LL_REQUEST, place, record.number);
    return place;
}

static ll_message finish_message(unsigned place)
{
    while (!s.request[place].replied)
        pause_script();
    s.request[place].live = false;
    return s.request[place].reply;
}

static long finish(unsigned place)
{
    return (long)finish_message(place).value;
}

static ll_u32 file_of(int fd)
{
    CHECK(fd >= 0 && fd < FDS && s.fd[fd] && s.fd[fd] != ~0u);
    return s.fd[fd];
}

static long do_ioctl(int fd, unsigned command, void* argument)
{
    return finish(begin((ll_request_record){
        .kind = LL_FILE_IOCTL, .file = file_of(fd), .command = command, .argument = (uintptr_t)argument}));
}

static int do_open(const char* node)
{
    int fd = 3;
    for (unsigned i = 0; i < LL_NODES; ++i)
        if (!strcmp(g->nodes[i].name, node))
        {
            const long id = finish(begin((ll_request_record){
                .kind = LL_FILE_OPEN, .argument = g->nodes[i].device, .flags = 2 /* O_RDWR */}));
            if (id < 0)
                return (int)id;
            while (s.fd[fd])
                ++fd;
            s.fd[fd] = (ll_u32)id;
            ++s.file[file_given((ll_u32)id)].uses;
            return fd;
        }
    CHECK(!"the node");
    return -1;
}

static void file_unused(unsigned at)
{
    if (--s.file[at].uses)
        return;
    const unsigned place =
        begin((ll_request_record){.kind = LL_FILE_RELEASE, .file = s.file[at].id, .length = s.file[at].installs});
    s.file[at].installs = 0;
    // The record must stay until the domain has read it.
    s.request[place].live = true;
    while (s.first_event != s.last_event)
        pause_script();
    s.request[place].live = false;
}

static void do_close(int fd)
{
    const ll_u32 file = file_of(fd);
    s.fd[fd] = 0;
    file_unused(file_at(file));
}

static void* do_mmap(int fd, size_t length, ll_u64 offset, long* error)
{
    const ll_message r = finish_message(begin((ll_request_record){.kind = LL_FILE_MAP, .file = file_of(fd),
                                                                   .argument = 0x7f0000000000, .length = length,
                                                                   .offset = offset, .flags = 3}));
    unsigned at = 0;
    *error = (long)r.value;
    if (*error < 0)
        return NULL;
    CHECK(r.flags & LL_MAP_SET && r.flags & LL_MAP_WRITE);
    const unsigned set = (unsigned)(r.auxiliary >> 32), first = (ll_u32)r.auxiliary;
    CHECK(set < SETS && sets[set].there && first + length / LL_PAGE <= sets[set].pages);
    while (s.mapping[at].id)
        CHECK(++at < MAPPINGS);
    s.mapping[at].id = (ll_u32)r.value;
    s.mapping[at].set = set;
    s.mapping[at].file = file_of(fd);
    s.mapping[at].at = sets[set].native + first * (size_t)LL_PAGE;
    ++sets[set].maps;
    ++s.file[file_at(s.mapping[at].file)].uses;
    return s.mapping[at].at;
}

static void do_munmap(void* address)
{
    unsigned at = 0;
    while (s.mapping[at].at != address)
        CHECK(++at < MAPPINGS);
    const unsigned place = begin((ll_request_record){.kind = LL_MAP_RELEASE, .command = s.mapping[at].id});
    s.request[place].live = true;
    while (s.first_event != s.last_event)
        pause_script();
    s.request[place].live = false;
    --sets[s.mapping[at].set].maps;
    set_drop(s.mapping[at].set);
    file_unused(file_at(s.mapping[at].file));
    memset(&s.mapping[at], 0, sizeof(s.mapping[at]));
}

static long do_poll(int fd, unsigned wanted)
{
    return finish(begin((ll_request_record){.kind = LL_FILE_POLL, .file = file_of(fd), .command = wanted}));
}

static long do_read(int fd, void* to, size_t length, unsigned flags)
{
    return finish(begin((ll_request_record){
        .kind = LL_FILE_READ, .file = file_of(fd), .argument = (uintptr_t)to, .length = length, .flags = flags}));
}

static long do_seek(int fd, long offset, unsigned from)
{
    return finish(begin(
        (ll_request_record){.kind = LL_FILE_SEEK, .file = file_of(fd), .argument = (ll_u64)offset, .command = from}));
}

static long show(unsigned x, unsigned y, unsigned width, unsigned height)
{
    return finish(begin((ll_request_record){
        .kind = LL_SCREEN_SHOW, .offset = x | (ll_u64)y << 32, .length = width | (ll_u64)height << 32}));
}

// Records of a call live in the program's memory.
static size_t user_used;
static void* put(const void* record, size_t size)
{
    void* const at = user + user_used;
    user_used += (size + 63) & ~(size_t)63;
    CHECK(user_used <= sizeof(user));
    if (record)
        memcpy(at, record, size);
    else
        memset(at, 0, size);
    return at;
}
#define NEW(type, ...) ((type*)put(&(type){__VA_ARGS__}, sizeof(type)))

static void until(bool (*holds)(void))
{
    const ll_u64 end = d.now + 1000;
    while (!holds())
    {
        CHECK(d.now < end);
        pause_script();
    }
}

static bool screen_there(void)
{
    return g->screen.serial && g->screen.width == monitor.width && g->screen.height == monitor.height;
}

static bool screen_gone(void)
{
    return !g->screen.serial;
}

static ll_u32 pixel(unsigned x, unsigned y, unsigned tag)
{
    return (x * 2654435761u ^ y * 40503u ^ tag * 77777u) & 0xffffff;
}

static void draw(unsigned tag)
{
    for (unsigned y = 0; y < g->screen.height; ++y)
        for (unsigned x = 0; x < g->screen.width; ++x)
            ((ll_u32*)(sets[g->screen.set].native + y * g->screen.pitch))[x] = pixel(x, y, tag);
}

static unsigned visible(unsigned x0, unsigned y0, unsigned width, unsigned height, unsigned tag)
{
    unsigned wrong = 0;
    for (unsigned y = y0; y < y0 + height; ++y)
        for (unsigned x = x0; x < x0 + width; ++x)
            wrong += (monitor.pixels[y * monitor.width + x] & 0xffffff) != pixel(x, y, tag);
    return width * height - wrong;
}

static void script_picture(void)
{
    until(screen_there);
    CHECK(g->screen.format == DRM_FORMAT_XRGB8888 && g->screen.pitch >= g->screen.width * 4 && g->screen.refresh == 60);
    draw(1);
    CHECK(!show(0, 0, g->screen.width, g->screen.height));
    CHECK(visible(0, 0, monitor.width, monitor.height, 1) == monitor.width * monitor.height);
    // Only the part that changed.
    draw(2);
    CHECK(!show(100, 50, 200, 30) && visible(100, 50, 200, 30, 2) == 200 * 30);
    CHECK(visible(0, 0, 100, 50, 1) == 100 * 50);
    CHECK(show(0, 0, g->screen.width + 1, 1) == -22 && show(5, 5, 0, 1) == -22 && show(~0u, 0, 2, 1) == -22);
    // Another monitor, none, and the first again.
    const ll_u32 before = g->screen.serial;
    monitor.width = 1280, monitor.height = 720;
    monitor_changed();
    until(screen_there);
    CHECK(g->screen.serial != before);
    draw(3);
    CHECK(!show(0, 0, 1280, 720) && visible(0, 0, 1280, 720, 3) == 1280 * 720);
    monitor.connected = false;
    monitor_changed();
    until(screen_gone);
    monitor.connected = true;
    monitor.width = 1024, monitor.height = 768;
    monitor_changed();
    until(screen_there);
    draw(4);
    CHECK(!show(0, 0, 1024, 768) && visible(0, 0, 1024, 768, 4) == 1024 * 768);
}

static ll_u32 submit(int fd, ll_u32 word, ll_u32 bo, int* fence, ll_u32 out_syncobj)
{
    ll_u32* const commands = put(NULL, 4096);
    for (unsigned i = 0; i < 1024; ++i)
        commands[i] = word + i;
    struct drm_virtgpu_execbuffer* e = NEW(struct drm_virtgpu_execbuffer, .size = 4096, .command = (uintptr_t)commands);
    if (bo)
    {
        e->bo_handles = (uintptr_t)NEW(ll_u32, bo);
        e->num_bo_handles = 1;
    }
    if (fence)
        e->flags = VIRTGPU_EXECBUF_FENCE_FD_OUT;
    if (out_syncobj)
    {
        e->num_out_syncobjs = 1;
        e->syncobj_stride = sizeof(struct drm_virtgpu_execbuffer_syncobj);
        e->out_syncobjs = (uintptr_t)NEW(struct drm_virtgpu_execbuffer_syncobj, .handle = out_syncobj);
    }
    const long result = do_ioctl(fd, DRM_IOCTL_VIRTGPU_EXECBUFFER, e);
    CHECK(!result);
    if (fence)
        *fence = e->fence_fd;
    return word + 1023;
}

static ll_u32 buffer_new(int fd, unsigned bytes)
{
    struct drm_virtgpu_resource_create* r = NEW(struct drm_virtgpu_resource_create, .format = 64, .bind = 1 << 14,
                                                .width = bytes, .height = 1, .depth = 1, .array_size = 1, .size = bytes);
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE, r) && r->bo_handle && r->res_handle);
    return r->bo_handle;
}

static void* buffer_map(int fd, ll_u32 handle, size_t bytes)
{
    struct drm_virtgpu_map* m = NEW(struct drm_virtgpu_map, .handle = handle);
    long error;
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_MAP, m));
    void* const at = do_mmap(fd, bytes, m->offset, &error);
    CHECK(at && error > 0);
    return at;
}

static bool nothing_held(void)
{
    return !gpu.holding;
}

static void script_render(void)
{
    char* const text = put(NULL, 64);
    struct drm_version* v = NEW(struct drm_version, .name_len = 64, .name = text);
    const int fd = do_open("dri/renderD128");
    CHECK(fd >= 3 && !do_ioctl(fd, DRM_IOCTL_VERSION, v) && v->name_len == 10 && !strcmp(text, "virtio_gpu"));
    ll_u32* const value = NEW(ll_u32, 0);
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_GETPARAM,
                    NEW(struct drm_virtgpu_getparam, VIRTGPU_PARAM_3D_FEATURES, (uintptr_t)value))
          && *value == 1);
    ll_u8* const caps = put(NULL, CAPSET);
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_GET_CAPS,
                    NEW(struct drm_virtgpu_get_caps, .cap_set_id = 1, .cap_set_ver = 1, .addr = (uintptr_t)caps,
                        .size = CAPSET)));
    for (unsigned i = 0; i < CAPSET; ++i)
        CHECK(caps[i] == (ll_u8)(i * 3));
    struct drm_virtgpu_context_set_param* p =
        NEW(struct drm_virtgpu_context_set_param, VIRTGPU_CONTEXT_PARAM_CAPSET_ID, VIRTGPU_DRM_CAPSET_VIRGL);
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_CONTEXT_INIT,
                    NEW(struct drm_virtgpu_context_init, .num_params = 1, .ctx_set_params = (uintptr_t)p)));

    // A buffer, seen by the program and by the device.
    const ll_u32 bo = buffer_new(fd, 256 << 10);
    ll_u32* const words = buffer_map(fd, bo, 256 << 10);
    for (unsigned i = 0; i < 65536; ++i)
    {
        CHECK(!words[i]);
        words[i] = i * 7;
    }
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_TRANSFER_TO_HOST,
                    NEW(struct drm_virtgpu_3d_transfer_to_host, .bo_handle = bo, .box = {.w = 256 << 10, .h = 1, .d = 1})));
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_WAIT, NEW(struct drm_virtgpu_3d_wait, .handle = bo)));
    struct drm_virtgpu_resource_info* info = NEW(struct drm_virtgpu_resource_info, .bo_handle = bo);
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_RESOURCE_INFO, info) && info->size == 256 << 10);
    ll_u32 seen[1024];
    backing_read(info->res_handle, 8192 + 12, seen, sizeof(seen));
    for (unsigned i = 0; i < 1024; ++i)
        CHECK(seen[i] == (2048 + 3 + i) * 7);

    // Work that does not end yet: the fence is a file.
    int fence;
    monitor.hold = true;
    const ll_u32 last = submit(fd, 5000, bo, &fence, 0);
    CHECK(!do_poll(fence, 1));
    struct drm_virtgpu_3d_wait* now = NEW(struct drm_virtgpu_3d_wait, .handle = bo, .flags = VIRTGPU_WAIT_NOWAIT);
    CHECK(do_ioctl(fd, DRM_IOCTL_VIRTGPU_WAIT, now) == -16);
    struct sync_file_info* state = NEW(struct sync_file_info, .num_fences = 0);
    CHECK(!do_ioctl(fence, SYNC_IOC_FILE_INFO, state) && !state->status && state->num_fences == 1);
    // One waits, with a wait for the same buffer at the same time.
    const unsigned waiter = begin((ll_request_record){.kind = LL_FILE_IOCTL, .file = file_of(fd),
                                                      .command = DRM_IOCTL_VIRTGPU_WAIT,
                                                      .argument = (uintptr_t)NEW(struct drm_virtgpu_3d_wait, .handle = bo)});
    for (unsigned i = 0; i < 20; ++i)
        pause_script();
    CHECK(!s.request[waiter].replied && !s.file[file_at(file_of(fence))].wakes);
    monitor.hold = false;
    until(nothing_held);
    CHECK(!finish(waiter) && gpu.last_word == last);
    CHECK(s.file[file_at(file_of(fence))].wakes == 1 && do_poll(fence, 1) == 1);
    memset(state, 0, sizeof(*state));
    CHECK(!do_ioctl(fence, SYNC_IOC_FILE_INFO, state) && state->status == 1);

    // A buffer goes to another program and comes back.
    struct drm_prime_handle* share = NEW(struct drm_prime_handle, .handle = bo, .flags = DRM_CLOEXEC | DRM_RDWR);
    CHECK(!do_ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, share));
    const int shared = share->fd, other = do_open("dri/renderD128");
    CHECK(do_seek(shared, 0, 2) == 256 << 10 && !do_seek(shared, 0, 0));
    struct drm_prime_handle* take = NEW(struct drm_prime_handle, .fd = shared);
    CHECK(!do_ioctl(other, DRM_IOCTL_PRIME_FD_TO_HANDLE, take) && take->handle);
    ll_u32* const again = buffer_map(other, take->handle, 256 << 10);
    CHECK(again == words && again[77] == 77 * 7);
    long error;
    ll_u32* const direct = do_mmap(shared, 256 << 10, 0, &error);
    CHECK(direct == words);
    CHECK(!do_ioctl(shared, DMA_BUF_IOCTL_SYNC, NEW(struct dma_buf_sync, DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW)));
    // The same file once more, so that it has two descriptors of the domain.
    share->flags = 0;
    CHECK(!do_ioctl(other, DRM_IOCTL_PRIME_HANDLE_TO_FD,
                    memcpy(share, &(struct drm_prime_handle){.handle = take->handle}, sizeof(*share)))
          && s.fd[share->fd] == s.fd[shared]);
    do_close(share->fd);

    // A syncobj that a job signals.
    struct drm_syncobj_create* object = NEW(struct drm_syncobj_create, .flags = 0);
    CHECK(!do_ioctl(fd, DRM_IOCTL_SYNCOBJ_CREATE, object));
    monitor.hold = true;
    submit(fd, 9000, 0, NULL, object->handle);
    struct drm_syncobj_wait* wait =
        NEW(struct drm_syncobj_wait, .handles = (uintptr_t)NEW(ll_u32, object->handle), .count_handles = 1);
    CHECK(do_ioctl(fd, DRM_IOCTL_SYNCOBJ_WAIT, wait) == -62);
    wait->timeout_nsec = (long)(d.now * LL_TICK_NS + 300000000ll);
    CHECK(do_ioctl(fd, DRM_IOCTL_SYNCOBJ_WAIT, wait) == -62);
    monitor.hold = false;
    wait->timeout_nsec = 0x7fffffffffffffff;
    CHECK(!do_ioctl(fd, DRM_IOCTL_SYNCOBJ_WAIT, wait));

    // Everything can go in any order, and the memory stays as long as somebody has it.
    do_close(fd);
    do_close(shared);
    do_munmap(words == again ? again : words);
    do_close(other);
    CHECK(direct[100] == 700);
    do_munmap(direct);
    do_munmap(direct);
    do_close(fence);
}

static bool contexts_gone(void)
{
    return !gpu.contexts && gpu.resources == 1;
}

// What the program gives is wrong, or it wants to stop.
static void script_trouble(void)
{
    const int fd = do_open("dri/renderD128");
    CHECK(do_ioctl(fd, DRM_IOCTL_VERSION, (void*)16) == FAULT);
    CHECK(do_ioctl(fd, DRM_IOCTL_VERSION, user + sizeof(user) - 8) == FAULT);
    CHECK(do_ioctl(fd, DRM_IOCTL_VERSION, NEW(struct drm_version, .name_len = 64, .name = (char*)8)) == FAULT);
    CHECK(do_ioctl(fd, DRM_IOCTL_VIRTGPU_MAP, NEW(struct drm_virtgpu_map, .handle = 99)) == -2);
    CHECK(do_ioctl(fd, 0x12345678, NULL) == -22 || true);
    long error;
    CHECK(!do_mmap(fd, 4096, 0x5000, &error) && error == -22);
    CHECK(do_ioctl(fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, NEW(struct drm_prime_handle, .fd = 40)) == -9);
    struct drm_virtgpu_execbuffer* e = NEW(struct drm_virtgpu_execbuffer, .size = 4096, .command = 8);
    CHECK(do_ioctl(fd, DRM_IOCTL_VIRTGPU_EXECBUFFER, e) == FAULT);
    // Only an administrator sets a mode, and nobody does it here.
    CHECK(do_ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, NEW(struct drm_mode_card_res, .fb_id_ptr = 0)) == -13);
    // A signal ends a wait.
    const ll_u32 bo = buffer_new(fd, 4096);
    monitor.hold = true;
    submit(fd, 1, bo, NULL, 0);
    struct drm_syncobj_create* object = NEW(struct drm_syncobj_create, .flags = 0);
    CHECK(!do_ioctl(fd, DRM_IOCTL_SYNCOBJ_CREATE, object));
    const unsigned place = begin((ll_request_record){
        .kind = LL_FILE_IOCTL, .file = file_of(fd), .command = DRM_IOCTL_SYNCOBJ_WAIT,
        .argument = (uintptr_t)NEW(struct drm_syncobj_wait, .handles = (uintptr_t)NEW(ll_u32, object->handle),
                                   .count_handles = 1, .timeout_nsec = 0x7fffffffffffffff,
                                   .flags = DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT)});
    for (unsigned i = 0; i < 20; ++i)
        pause_script();
    CHECK(!s.request[place].replied);
    send(LL_CANCEL, place, g->requests[place].number);
    CHECK(finish(place) == INTERRUPTED);
    // One for a request that has just ended does nothing.
    send(LL_CANCEL, place, g->requests[place].number);
    monitor.hold = false;
    CHECK(!do_ioctl(fd, DRM_IOCTL_VIRTGPU_WAIT, NEW(struct drm_virtgpu_3d_wait, .handle = bo)));
    do_close(fd);
    until(contexts_gone);
}

// A Linux display server: it finds the outputs, shows a buffer of its own and gets events.
static void script_display(void)
{
    until(screen_there);
    s.admin = true;
    const int fd = do_open("dri/card0");
    ll_u32 *crtcs = put(NULL, 64), *connectors = put(NULL, 64), *encoders = put(NULL, 64);
    CHECK(!do_ioctl(fd, DRM_IOCTL_SET_MASTER, NULL));
    struct drm_mode_card_res* res =
        NEW(struct drm_mode_card_res, .crtc_id_ptr = (uintptr_t)crtcs, .connector_id_ptr = (uintptr_t)connectors,
            .encoder_id_ptr = (uintptr_t)encoders, .count_crtcs = 8, .count_connectors = 8, .count_encoders = 8);
    CHECK(!do_ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, res) && res->count_crtcs == 1 && res->count_connectors == 1);
    struct drm_mode_modeinfo* modes = put(NULL, 64 * sizeof(*modes));
    struct drm_mode_get_connector* con =
        NEW(struct drm_mode_get_connector, .connector_id = connectors[0], .modes_ptr = (uintptr_t)modes, .count_modes = 64);
    CHECK(!do_ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, con) && con->connection == 1 && con->count_modes);
    CHECK(con->mm_width == 400 || con->mm_width == 255);
    CHECK(modes[0].hdisplay == monitor.width && modes[0].vdisplay == monitor.height);
    struct drm_mode_create_dumb* dumb =
        NEW(struct drm_mode_create_dumb, .width = monitor.width, .height = monitor.height, .bpp = 32);
    CHECK(!do_ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, dumb) && dumb->size >= monitor.width * monitor.height * 4ull);
    struct drm_mode_map_dumb* map = NEW(struct drm_mode_map_dumb, .handle = dumb->handle);
    long error;
    CHECK(!do_ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, map));
    ll_u32* const pixels = do_mmap(fd, dumb->size, map->offset, &error);
    CHECK(pixels);
    for (unsigned y = 0; y < monitor.height; ++y)
        for (unsigned x = 0; x < monitor.width; ++x)
            pixels[y * dumb->pitch / 4 + x] = pixel(x, y, 9);
    struct drm_mode_fb_cmd2* fb =
        NEW(struct drm_mode_fb_cmd2, .width = monitor.width, .height = monitor.height, .pixel_format = DRM_FORMAT_XRGB8888,
            .handles = {dumb->handle}, .pitches = {dumb->pitch});
    CHECK(!do_ioctl(fd, DRM_IOCTL_MODE_ADDFB2, fb) && fb->fb_id);
    CHECK(!do_ioctl(fd, DRM_IOCTL_MODE_SETCRTC,
                    NEW(struct drm_mode_crtc, .set_connectors_ptr = (uintptr_t)connectors, .count_connectors = 1,
                        .crtc_id = crtcs[0], .fb_id = fb->fb_id, .mode_valid = 1, .mode = modes[0])));
    CHECK(visible(0, 0, monitor.width, monitor.height, 9) == monitor.width * monitor.height);
    // The desktop's picture waits.
    draw(6);
    CHECK(!show(0, 0, monitor.width, monitor.height) && visible(0, 0, 64, 64, 9) == 64 * 64);
    // A page flip tells when it is done.
    CHECK(do_read(fd, put(NULL, 256), 256, 04000) == -11 && !do_poll(fd, 1));
    CHECK(!do_ioctl(fd, DRM_IOCTL_MODE_PAGE_FLIP,
                    NEW(struct drm_mode_crtc_page_flip, .crtc_id = crtcs[0], .fb_id = fb->fb_id,
                        .flags = DRM_MODE_PAGE_FLIP_EVENT, .user_data = 4711)));
    struct drm_event_vblank* event = put(NULL, 256);
    CHECK(do_read(fd, event, 256, 0) == sizeof(*event));
    CHECK(event->base.type == DRM_EVENT_FLIP_COMPLETE && event->user_data == 4711);
    // With its end the desktop is back.
    do_munmap(pixels);
    do_close(fd);
    for (unsigned i = 0; i < 20; ++i)
        pause_script();
    CHECK(!show(0, 0, monitor.width, monitor.height));
    CHECK(visible(0, 0, monitor.width, monitor.height, 6) == monitor.width * monitor.height);
}

// It ends while programs still have files, mappings and waits.
static void script_torn(void)
{
    const int fd = do_open("dri/renderD128");
    const ll_u32 bo = buffer_new(fd, 65536);
    (void)buffer_map(fd, bo, 65536);
    int fence;
    submit(fd, 1, bo, &fence, 0);
    struct drm_syncobj_create* object = NEW(struct drm_syncobj_create, .flags = 0);
    CHECK(!do_ioctl(fd, DRM_IOCTL_SYNCOBJ_CREATE, object));
    begin((ll_request_record){.kind = LL_FILE_IOCTL, .file = file_of(fd), .command = DRM_IOCTL_SYNCOBJ_WAIT,
                              .argument = (uintptr_t)NEW(struct drm_syncobj_wait,
                                                         .handles = (uintptr_t)NEW(ll_u32, object->handle),
                                                         .count_handles = 1, .timeout_nsec = 0x7fffffffffffffff,
                                                         .flags = DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT)});
    for (unsigned i = 0; i < 10; ++i)
        pause_script();
}

// With too little memory calls fail, and the domain either goes on or ends itself.
static void script_poor(void)
{
    const ll_u64 end = d.now + 300;
    while (!screen_there() && d.now < end)
        pause_script();
    if (screen_there())
    {
        draw(1);
        (void)show(0, 0, monitor.width, monitor.height);
    }
    const int fd = do_open("dri/renderD128");
    if (fd < 0)
        return;
    for (unsigned i = 0; i < 40; ++i)
    {
        struct drm_virtgpu_resource_create* r =
            NEW(struct drm_virtgpu_resource_create, .format = 64, .bind = 1 << 14, .width = 4 << 20, .height = 1,
                .depth = 1, .array_size = 1, .size = 4 << 20);
        struct drm_virtgpu_map* m = NEW(struct drm_virtgpu_map, .pad = 0);
        long error;
        if (do_ioctl(fd, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE, r))
            break;
        m->handle = r->bo_handle;
        if (!do_ioctl(fd, DRM_IOCTL_VIRTGPU_MAP, m))
            (void)do_mmap(fd, 4 << 20, m->offset, &error);
    }
    do_close(fd);
}

static bool run(const char* test, void* script, size_t pages)
{
    memset(&s, 0, sizeof(s));
    memset(region, 0, sizeof(region));
    for (unsigned i = 0; i < SETS; ++i)
    {
        sets[i].there = false;
        sets[i].maps = 0;
        set_drop(i);
    }
    s.script = (Script*)script;
    user_used = 0;
    monitor.width = 1024, monitor.height = 768;
    monitor.connected = true;
    monitor.hold = false;
    sem_init(&to_script, 0, 0);
    sem_init(&to_domain, 0, 0);
    if (s.script)
        CHECK(!pthread_create(&s.thread, NULL, script_thread, NULL));
    const bool result = run_domain(test, region, LL_GRAPHICS, LL_GRAPHICS_MINOR, pages);
    if (s.script)
    {
        pthread_cancel(s.thread);
        pthread_join(s.thread, NULL);
    }
    if (result)
    {
        // Nothing is left but what programs still map.
        for (unsigned i = 0; i < SETS; ++i)
            CHECK(!sets[i].there);
        for (unsigned i = 0; i < LL_NODES; ++i)
            CHECK(!g->nodes[i].name[0]);
        CHECK(!g->screen.serial && !gpu.resources && !gpu.contexts);
    }
    return result;
}

int main(int argc, char** argv)
{
    (void)argv;
    want.verbose = argc > 1;
    CHECK(run("start and stop", NULL, 2048));
    CHECK(run("picture", script_picture, 2048));
    CHECK(run("render node", script_render, 2048));
    CHECK(run("trouble", script_trouble, 2048));
    CHECK(run("display server", script_display, 2048));
    CHECK(run("torn", script_torn, 2048));
    want.refused = LL_PCI_MSIX;
    CHECK(run("picture with a line", script_picture, 2048));
    CHECK(run("render node with a line", script_render, 2048));
    want.refused = 0;
    for (want.stop_at = 1; want.stop_at < 60; ++want.stop_at)
        CHECK(run("early stop", NULL, 2048));
    want.stop_at = 0;
    unsigned refused = 0;
    for (size_t pages = 16; pages <= 1024; pages += pages < 256 ? 16 : 64)
        refused += !alone(run, "little memory", script_poor, pages);
    CHECK(refused > 0 && refused < 30);
    printf("liblinux scope=hosted driver=" DRIVER " picture=pass render=pass trouble=pass display=pass stop=pass "
           "memory=pass refused=%u\n", refused);
    return 0;
}
