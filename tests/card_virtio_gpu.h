// SPDX-License-Identifier: MIT
// A virtio graphics device with a picture in memory and a renderer that only counts, from the Virtio 1.2
// specification. The commands have their records in the driver's own description of the interface.
#include <linux/virtio_gpu.h>
#define DRIVER "virtio_gpu"
#define VIRTIO_DEVICE 16u
#define VIRTIO_CLASS 0x038000
#define FEATURES \
    (1ull << 32 | 1u << VIRTIO_GPU_F_VIRGL | 1u << VIRTIO_GPU_F_EDID | 1u << VIRTIO_GPU_F_CONTEXT_INIT)
// The rings have only what every device must have.
#define OFFERED (FEATURES | 1u << 28 | 1u << 29)
#define WANTED FEATURES
#define QUEUES 2
#define SPECIFIC_BYTES 16
#include "card_virtio.h"

enum
{
    RESOURCES = 256,
    CONTEXTS = 16,
    HELD = 16,
    CAPSET = 308,
};

// What stays when the device is reset: the monitor.
static struct
{
    unsigned width, height;
    bool connected;
    // Fenced work of the renderer does not end.
    bool hold;
    ll_u32 pixels[2048 * 1200];
} monitor;

static struct
{
    ll_u32 events;
    struct
    {
        bool there;
        unsigned width, height, entries;
        struct virtio_gpu_mem_entry* backing;
        ll_u32* pixels; // only of a two-dimensional one
        ll_u32 contexts;
    } resource[RESOURCES];
    bool context[CONTEXTS];
    unsigned scanout, resources, contexts, submits, words, cursors;
    ll_u32 last_word;
    Chain held[HELD];
    unsigned holding;
} gpu;

static void resource_drop(unsigned id)
{
    CHECK(id < RESOURCES && gpu.resource[id].there);
    free(gpu.resource[id].backing);
    free(gpu.resource[id].pixels);
    memset(&gpu.resource[id], 0, sizeof(gpu.resource[id]));
    --gpu.resources;
}

static void device_reset(void)
{
    for (unsigned i = 0; i < RESOURCES; ++i)
        if (gpu.resource[i].there)
            resource_drop(i);
    memset(&gpu, 0, sizeof(gpu));
}

static ll_u64 device_get(size_t offset, unsigned width)
{
    const ll_u32 fields[4] = {gpu.events, 0, 1, 1};
    CHECK(width == 4 && !(offset & 3));
    return fields[offset / 4];
}

static void device_put(size_t offset, ll_u64 value, unsigned width)
{
    CHECK(offset == 4 && width == 4);
    gpu.events &= ~(ll_u32)value;
}

static void monitor_changed(void)
{
    gpu.events |= VIRTIO_GPU_EVENT_DISPLAY;
    card_changed();
}

// One base block with the preferred mode in its first detailed timing.
static void edid(ll_u8* e)
{
    const unsigned w = monitor.width, h = monitor.height, blank_w = 160, blank_h = 30;
    const unsigned clock = (w + blank_w) * (h + blank_h) * 60 / 10000;
    const ll_u8 timing[18] = {clock & 255, clock >> 8, w & 255, blank_w, (w >> 8) << 4, h & 255, blank_h,
                              (h >> 8) << 4, 48, 32, 3 << 4 | 6, 0, 255, 200, 0, 0, 0, 0x1a};
    unsigned sum = 0;
    memset(e, 0, 128);
    memset(e + 1, 0xff, 6);
    e[8] = 0x3d, e[9] = 0xf0, e[18] = 1, e[19] = 4, e[20] = 0xa5, e[21] = 40, e[22] = 25, e[23] = 120, e[24] = 6;
    for (unsigned i = 38; i < 54; ++i)
        e[i] = 1;
    memcpy(e + 54, timing, 18);
    for (unsigned i = 1; i < 4; ++i)
        e[54 + 18 * i + 3] = 0x10;
    for (unsigned i = 0; i < 127; ++i)
        sum += e[i];
    e[127] = (ll_u8)-sum;
}

// Bytes of a resource in the memory that the driver attached to it.
static void backing_read(unsigned id, size_t offset, void* to, size_t length)
{
    for (unsigned i = 0; i < gpu.resource[id].entries; ++i)
    {
        const struct virtio_gpu_mem_entry* entry = &gpu.resource[id].backing[i];
        if (offset < entry->length && length)
        {
            const size_t part = length < entry->length - offset ? length : entry->length - offset;
            for (size_t done = 0; done < part;)
            {
                const ll_u64 at = entry->addr + offset + done;
                const size_t step = part - done < LL_PAGE - at % LL_PAGE ? part - done : LL_PAGE - at % LL_PAGE;
                memcpy((ll_u8*)to + done, dma(at, step), step);
                done += step;
            }
            to = (ll_u8*)to + part;
            length -= part;
            offset = 0;
        }
        else
            offset -= entry->length;
    }
    CHECK(!length);
}

typedef union Reply
{
    struct virtio_gpu_ctrl_hdr hdr;
    struct virtio_gpu_resp_display_info display;
    struct virtio_gpu_resp_edid edid;
    struct virtio_gpu_resp_capset_info capset_info;
    ll_u8 bytes[sizeof(struct virtio_gpu_ctrl_hdr) + CAPSET];
} Reply;

typedef union Command
{
    struct virtio_gpu_ctrl_hdr hdr;
    struct virtio_gpu_resource_create_2d create;
    struct virtio_gpu_resource_create_3d create_3d;
    struct virtio_gpu_resource_unref unref;
    struct virtio_gpu_set_scanout scanout;
    struct virtio_gpu_resource_flush flush;
    struct virtio_gpu_transfer_to_host_2d transfer;
    struct virtio_gpu_transfer_host_3d transfer_3d;
    struct virtio_gpu_resource_attach_backing attach;
    struct virtio_gpu_ctx_create context;
    struct virtio_gpu_ctx_resource member;
    struct virtio_gpu_cmd_submit submit;
} Command;

static unsigned resource(unsigned id)
{
    CHECK(id && id < RESOURCES && gpu.resource[id].there);
    return id;
}

static void resource_new(unsigned id, unsigned width, unsigned height)
{
    CHECK(id && id < RESOURCES && !gpu.resource[id].there);
    ++gpu.resources;
    gpu.resource[id].there = true;
    gpu.resource[id].width = width;
    gpu.resource[id].height = height;
}

static unsigned execute(const Chain* chain, const Command* c, Reply* reply)
{
    unsigned size = sizeof(reply->hdr);
    unsigned id;
    reply->hdr.type = VIRTIO_GPU_RESP_OK_NODATA;
    switch (c->hdr.type)
    {
        case VIRTIO_GPU_CMD_GET_DISPLAY_INFO:
            reply->hdr.type = VIRTIO_GPU_RESP_OK_DISPLAY_INFO;
            reply->display.pmodes[0].r.width = monitor.width;
            reply->display.pmodes[0].r.height = monitor.height;
            reply->display.pmodes[0].enabled = monitor.connected;
            return sizeof(reply->display);
        case VIRTIO_GPU_CMD_GET_EDID:
            reply->hdr.type = VIRTIO_GPU_RESP_OK_EDID;
            reply->edid.size = 128;
            edid(reply->edid.edid);
            return sizeof(reply->edid);
        case VIRTIO_GPU_CMD_GET_CAPSET_INFO:
            reply->hdr.type = VIRTIO_GPU_RESP_OK_CAPSET_INFO;
            reply->capset_info.capset_id = VIRTIO_GPU_CAPSET_VIRGL;
            reply->capset_info.capset_max_version = 1;
            reply->capset_info.capset_max_size = CAPSET;
            return sizeof(reply->capset_info);
        case VIRTIO_GPU_CMD_GET_CAPSET:
            reply->hdr.type = VIRTIO_GPU_RESP_OK_CAPSET;
            for (unsigned i = 0; i < CAPSET; ++i)
                reply->bytes[size + i] = (ll_u8)(i * 3);
            return size + CAPSET;
        case VIRTIO_GPU_CMD_RESOURCE_CREATE_2D:
            resource_new(c->create.resource_id, c->create.width, c->create.height);
            gpu.resource[c->create.resource_id].pixels = calloc(c->create.width * c->create.height, 4);
            return size;
        case VIRTIO_GPU_CMD_RESOURCE_CREATE_3D:
            resource_new(c->create_3d.resource_id, c->create_3d.width, c->create_3d.height);
            return size;
        case VIRTIO_GPU_CMD_RESOURCE_UNREF:
            CHECK(!gpu.resource[resource(c->unref.resource_id)].entries || true);
            resource_drop(c->unref.resource_id);
            return size;
        case VIRTIO_GPU_CMD_SET_SCANOUT:
            CHECK(!c->scanout.scanout_id);
            gpu.scanout = c->scanout.resource_id ? resource(c->scanout.resource_id) : 0;
            CHECK(!gpu.scanout || (c->scanout.r.width == monitor.width && c->scanout.r.height == monitor.height));
            return size;
        case VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D:
            id = resource(c->transfer.resource_id);
            CHECK(gpu.resource[id].pixels && c->transfer.r.x + c->transfer.r.width <= gpu.resource[id].width
                  && c->transfer.r.y + c->transfer.r.height <= gpu.resource[id].height);
            for (unsigned y = 0; y < c->transfer.r.height; ++y)
                backing_read(id, c->transfer.offset + y * gpu.resource[id].width * 4ull,
                             gpu.resource[id].pixels + (y + c->transfer.r.y) * gpu.resource[id].width + c->transfer.r.x,
                             c->transfer.r.width * 4ull);
            return size;
        case VIRTIO_GPU_CMD_RESOURCE_FLUSH:
            id = resource(c->flush.resource_id);
            if (id == gpu.scanout && gpu.resource[id].pixels)
                for (unsigned y = c->flush.r.y; y < c->flush.r.y + c->flush.r.height; ++y)
                    memcpy(monitor.pixels + y * monitor.width + c->flush.r.x,
                           gpu.resource[id].pixels + y * gpu.resource[id].width + c->flush.r.x, c->flush.r.width * 4ull);
            return size;
        case VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING:
        {
            id = resource(c->attach.resource_id);
            const size_t bytes = c->attach.nr_entries * sizeof(struct virtio_gpu_mem_entry);
            CHECK(!gpu.resource[id].entries && bytes && chain->out == sizeof(c->attach) + bytes);
            gpu.resource[id].entries = c->attach.nr_entries;
            gpu.resource[id].backing = malloc(bytes);
            CHECK(chain_copy(chain, false, sizeof(c->attach), gpu.resource[id].backing, (unsigned)bytes) == bytes);
            return size;
        }
        case VIRTIO_GPU_CMD_RESOURCE_DETACH_BACKING:
            id = resource(c->unref.resource_id);
            free(gpu.resource[id].backing);
            gpu.resource[id].backing = NULL;
            gpu.resource[id].entries = 0;
            return size;
        case VIRTIO_GPU_CMD_CTX_CREATE:
            CHECK(c->hdr.ctx_id && c->hdr.ctx_id < CONTEXTS && !gpu.context[c->hdr.ctx_id]);
            gpu.context[c->hdr.ctx_id] = true;
            ++gpu.contexts;
            return size;
        case VIRTIO_GPU_CMD_CTX_DESTROY:
            CHECK(c->hdr.ctx_id < CONTEXTS && gpu.context[c->hdr.ctx_id]);
            gpu.context[c->hdr.ctx_id] = false;
            --gpu.contexts;
            return size;
        case VIRTIO_GPU_CMD_CTX_ATTACH_RESOURCE:
        case VIRTIO_GPU_CMD_CTX_DETACH_RESOURCE:
            CHECK(c->hdr.ctx_id < CONTEXTS && gpu.context[c->hdr.ctx_id]);
            resource(c->member.resource_id);
            return size;
        case VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D:
        case VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_3D:
            resource(c->transfer_3d.resource_id);
            return size;
        case VIRTIO_GPU_CMD_SUBMIT_3D:
        {
            CHECK(c->hdr.ctx_id < CONTEXTS && gpu.context[c->hdr.ctx_id]);
            CHECK(c->submit.size && !(c->submit.size & 3) && chain->out == sizeof(c->submit) + c->submit.size);
            CHECK(chain_copy(chain, false, sizeof(c->submit) + c->submit.size - 4, &gpu.last_word, 4) == 4);
            gpu.words += c->submit.size / 4;
            ++gpu.submits;
            return size;
        }
        default:
            fprintf(stderr, "command %#x\n", c->hdr.type);
            CHECK(!"a command of the driver");
            return 0;
    }
}

static void answer(const Chain* chain, const Command* command)
{
    Reply reply;
    memset(&reply, 0, sizeof(reply));
    unsigned size = execute(chain, command, &reply);
    if (command->hdr.flags & VIRTIO_GPU_FLAG_FENCE)
    {
        reply.hdr.flags = command->hdr.flags;
        reply.hdr.fence_id = command->hdr.fence_id;
        reply.hdr.ctx_id = command->hdr.ctx_id;
        reply.hdr.ring_idx = command->hdr.ring_idx;
    }
    size = size < chain->in ? size : chain->in;
    if (chain->in)
        CHECK(chain_copy(chain, true, 0, &reply, size) == size);
    chain_give(0, chain, chain->in ? size : 0);
}

static void card_work(void)
{
    static Chain chain;
    Command command;
    if (!monitor.hold)
    {
        for (unsigned i = 0; i < gpu.holding; ++i)
        {
            memset(&command, 0, sizeof(command));
            chain_copy(&gpu.held[i], false, 0, &command, sizeof(command));
            answer(&gpu.held[i], &command);
        }
        gpu.holding = 0;
    }
    while (card.queue[0].kicked && chain_take(0, &chain))
    {
        memset(&command, 0, sizeof(command));
        CHECK(chain_copy(&chain, false, 0, &command, sizeof(command)) >= sizeof(command.hdr));
        if (monitor.hold && command.hdr.type == VIRTIO_GPU_CMD_SUBMIT_3D)
        {
            CHECK(gpu.holding < HELD);
            gpu.held[gpu.holding++] = chain;
            continue;
        }
        answer(&chain, &command);
    }
    card.queue[0].kicked = false;
    while (chain_take(1, &chain))
    {
        CHECK(!chain.in && chain.out == sizeof(struct virtio_gpu_update_cursor));
        ++gpu.cursors;
        chain_give(1, &chain, 0);
    }
}
