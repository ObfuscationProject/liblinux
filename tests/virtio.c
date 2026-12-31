// SPDX-License-Identifier: MIT
// Runs the unmodified driver on the runtime in a process. This file plays the supervisor,
// the device and the peer at the other end of the cable.
#include "liblinux/split_net.h"
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

void ll_main(ll_exchange* exchange, ll_net* net, void* heap, size_t heap_size);
size_t ll_heap_used(void);

#define CHECK(condition) \
    do \
        if (!(condition)) \
        { \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, name, #condition); \
            exit(1); \
        } \
    while (0)

static const char* name;
static ll_exchange wire;
static ll_net net;
static _Alignas(4096) unsigned char pages[16][4096];
static ll_u8 mac[6] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};

// The peer's side of a test, called at every wait. Zero ends the domain with an orderly stop.
typedef int Step(unsigned turn);

static struct
{
    Step* step;
    bool silent, reorder, up, acknowledge, verbose;
    ll_u64 now, armed, sequence, event;
    unsigned waits, calls, slice;
    ll_u16 available[2], used[2];
    unsigned posted[2], sent_page[8], sent_length[8], sending;
    unsigned completed_tx;
    unsigned stream, configs, flap; // frames that arrive during the slices, config read that sees a change
    bool link;                      // what the last config read answered
    char last_log[128], reason[128];
} d;

static jmp_buf ended;
static unsigned flap;

// What the peer received, and what it wants to send.
typedef struct Frame
{
    unsigned length;
    ll_u8 data[1514];
} Frame;

static Frame got[64], give[64];
static unsigned got_count, give_count;
static void peer_sends(unsigned length, unsigned tag);
static void device_runs(void);

ll_net_buffer* ll_host_dma(ll_u32 page)
{
    CHECK(page < 16);
    return (ll_net_buffer*)pages[page];
}

void ll_host_log(const char* line)
{
    snprintf(d.last_log, sizeof(d.last_log), "%s", line);
    if (d.verbose)
        fprintf(stderr, "  %s\n", line);
}

_Noreturn void ll_host_end(const char* reason)
{
    snprintf(d.reason, sizeof(d.reason), "%s", reason);
    longjmp(ended, 1);
}

static ll_u64 lease(unsigned q)
{
    return 0x1000 + q;
}

static ll_u64 address(unsigned q)
{
    return 0x7000000ull + q * 0x100000ull;
}

static ll_u64 config(void)
{
    ll_u64 value = 0;
    for (int i = 0; i < 6; ++i)
        value |= (ll_u64)mac[i] << (8 * i);
    return value | (ll_u64)d.up << 48;
}

static void complete(unsigned q, unsigned page, unsigned length)
{
    ll_net_queue* ring = &net.queue[q];
    ring->used[d.used[q]++ % LL_NET_COUNT] = (ll_used){page, length};
    d.posted[q] &= ~(1u << page);
}

// Device work between two entries: finish transmissions, fill receive pages.
static void device_runs(void)
{
    unsigned order[8], count = d.sending;
    for (unsigned i = 0; i < count; ++i)
        order[i] = d.reorder ? count - 1 - i : i;
    for (unsigned i = 0; i < count; ++i)
    {
        complete(1, d.sent_page[order[i]], 0);
        ++d.completed_tx;
    }
    d.sending = 0;
    unsigned done = 0;
    while (done < give_count && d.posted[0])
    {
        // Pages come back in the order the device likes.
        const unsigned page = d.reorder ? 31 - (unsigned)__builtin_clz(d.posted[0])
                                        : (unsigned)__builtin_ctz(d.posted[0]);
        ll_net_buffer* buffer = (ll_net_buffer*)pages[page];
        memset(buffer, 0, sizeof(*buffer));
        buffer->buffers = page & 1; // Real devices differ in this field.
        memcpy(buffer->frame, give[done].data, give[done].length);
        complete(0, page, 12 + give[done].length);
        ++done;
    }
    memmove(give, give + done, (give_count - done) * sizeof(*give));
    give_count -= done;
}

static bool notify(unsigned q)
{
    ll_net_queue* ring = &net.queue[q];
    CHECK((ll_u16)(ring->available - d.available[q]) <= LL_NET_COUNT);
    for (; d.available[q] != ring->available; ++d.available[q])
    {
        const unsigned page = ring->heads[d.available[q] % LL_NET_COUNT];
        CHECK(page < LL_NET_COUNT && !(d.posted[q] & (1u << page)));
        const ll_descriptor item = ring->descriptors[page];
        CHECK(item.address == address(q) + page * LL_PAGE && !item.next);
        d.posted[q] |= 1u << page;
        if (!q)
        {
            CHECK(item.length == sizeof(ll_net_buffer) && item.flags == 2);
            continue;
        }
        CHECK(item.length >= 26 && item.length <= sizeof(ll_net_buffer) && item.flags == 0);
        const ll_net_buffer* buffer = (ll_net_buffer*)pages[8 + page];
        for (int i = 0; i < 12; ++i)
            CHECK(!((const ll_u8*)buffer)[i]);
        CHECK(got_count < 64);
        got[got_count].length = item.length - 12;
        memcpy(got[got_count++].data, buffer->frame, item.length - 12);
        d.sent_page[d.sending] = page;
        d.sent_length[d.sending++] = item.length;
    }
    return true;
}

void ll_host_enter(void)
{
    ll_message r;
    CHECK(ll_get(&wire.commands, &r) == 1);
    CHECK(r.size == sizeof(r) && r.generation == 7 && r.sequence == ++d.sequence && !r.status);
    CHECK(!d.acknowledge || r.operation == LL_IRQ_ACK || r.operation == LL_ABORT);
    CHECK(++d.slice <= 64 || r.operation == LL_ABORT);
    ++d.calls;
    switch (r.operation)
    {
        case LL_HELLO:
            break;
        case LL_NET_FEATURES_READ:
            r.value = LL_NET_FEATURES | 0xff;
            break;
        case LL_NET_NEGOTIATE:
            CHECK(r.value == LL_NET_FEATURES);
            break;
        case LL_DMA:
            CHECK(r.offset < 2 && r.value == LL_NET_COUNT);
            r.handle = lease(r.offset);
            r.value = address(r.offset);
            break;
        case LL_BIND_QUEUE:
            CHECK(r.handle == lease(r.offset));
            break;
        case LL_NET_READY:
            break;
        case LL_NET_CONFIG:
            if (d.flap && ++d.configs == d.flap)
                d.up = !d.up;
            r.value = config();
            d.link = d.up;
            break;
        case LL_NET_POLL:
            CHECK(r.handle == lease(r.offset));
            // A fast peer: the device completes frames while the driver runs.
            if (d.stream && !r.offset)
            {
                --d.stream;
                peer_sends(200, 0);
                device_runs();
            }
            net.queue[r.offset].consumed = d.used[r.offset];
            break;
        case LL_NOTIFY:
            CHECK(r.handle == lease(r.offset) && notify(r.offset));
            break;
        case LL_IRQ_ACK:
            CHECK(d.acknowledge && r.value == d.event);
            d.acknowledge = false;
            break;
        case LL_ARM:
            CHECK(!d.armed && r.value && r.value <= 50);
            d.armed = r.value;
            break;
        case LL_WAIT:
        {
            CHECK(d.armed && d.posted[0] == 255 && net.tx.head == net.tx.tail && net.link.up == d.link);
            d.slice = 0;
            const int more = d.step(d.waits++);
            const bool work = d.sending || give_count;
            device_runs();
            d.now += work && !d.silent ? 0 : d.armed;
            d.armed = 0;
            ll_message event = {.size = sizeof(event), .generation = 7, .sequence = ++d.event, .handle = 9, .value = d.now};
            event.operation = !more                        ? LL_SHUTDOWN
                              : work && !d.silent          ? LL_IRQ
                              : net.tx.head != net.tx.tail ? LL_NET_WAKE
                                                           : LL_TIMER;
            d.acknowledge = event.operation == LL_IRQ;
            CHECK(ll_put(&wire.events, &event) == 1);
            break;
        }
        case LL_ABORT:
            return;
        default:
            CHECK(!"known operation");
    }
    CHECK(ll_put(&wire.replies, &r) == 1);
}

// True after an orderly stop, false when the domain ended itself.
static bool run(const char* test, Step* step, size_t heap)
{
    static unsigned char* memory;
    name = test;
    const bool silent = d.silent, reorder = d.reorder, verbose = d.verbose;
    memset(&d, 0, sizeof(d));
    d.silent = silent, d.reorder = reorder, d.verbose = verbose, d.up = true, d.step = step, d.flap = flap;
    memset(&wire, 0, sizeof(wire));
    memset(&net, 0, sizeof(net));
    got_count = give_count = 0;
    wire.header = (ll_header){.magic = LL_MAGIC, .major = LL_MAJOR, .minor = LL_NET_MINOR, .size = sizeof(ll_exchange),
                              .target = LL_X86_64, .offered = LL_SPLIT_NET, .required = LL_SPLIT_NET, .generation = 7,
                              .device = 9, .page_size = LL_PAGE, .tick_ns = LL_TICK_NS, .slots = LL_SLOTS,
                              .arena_pages = LL_HEAP_PAGES};
    free(memory);
    memory = malloc(heap);
    memset(memory, 0xa5, heap);
    if (setjmp(ended))
        return false;
    ll_main(&wire, &net, memory, heap);
    // A page of small blocks may stay for the shared receive fragment. Nothing else does.
    CHECK(ll_heap_used() <= 4 * 4096);
    return true;
}

// A driver that is ended in the middle leaves its variables as they are. The next run needs a new process.
static bool run_alone(const char* test, Step* step, size_t heap)
{
    int status;
    fflush(NULL);
    const pid_t child = fork();
    if (!child)
        _exit(run(test, step, heap) ? 0 : 2);
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) != 1);
    return !WEXITSTATUS(status);
}

static unsigned random_state = 1;

static unsigned next_random(void)
{
    random_state = random_state * 1103515245u + 12345u;
    return random_state >> 8;
}

static void build(ll_u8* data, unsigned length, unsigned tag)
{
    memset(data, 0xff, 6);
    memcpy(data + 6, mac, 6);
    data[12] = 0x88, data[13] = 0xb5;
    for (unsigned i = 14; i < length; ++i)
        data[i] = (ll_u8)(tag * 7 + i * 13);
}

static bool native_sends(unsigned length, unsigned tag)
{
    ll_u8 data[1514];
    build(data, length, tag);
    const int put = ll_frame_put(&net.tx, 7, data, length);
    CHECK(put >= 0);
    return put;
}

static void peer_sends(unsigned length, unsigned tag)
{
    CHECK(give_count < 64);
    give[give_count].length = length;
    build(give[give_count++].data, length, tag);
}

static bool native_receives(unsigned length, unsigned tag)
{
    ll_frame* frame;
    ll_u8 expected[1514];
    const int found = ll_frame_peek(&net.rx, 7, &frame);
    CHECK(found >= 0);
    if (!found)
        return false;
    build(expected, length, tag);
    CHECK(frame->length == length && !memcmp(frame->data, expected, length));
    ll_frame_release(&net.rx);
    return true;
}

// Frames of every length in both directions, at most eight under way as the native side keeps it.
#define TURNS 4000
static unsigned lengths[TURNS * 8], sent, arrived, offered, taken;

static int traffic(unsigned turn)
{
    CHECK(net.link.generation == 7 && !memcmp(net.link.mac, mac, 6) && net.link.up);
    for (unsigned i = 0; i < got_count; ++i, ++arrived)
    {
        ll_u8 expected[1514];
        build(expected, lengths[arrived], arrived);
        CHECK(got[i].length == lengths[arrived] && !memcmp(got[i].data, expected, got[i].length));
    }
    got_count = 0;
    while (taken < offered && native_receives(lengths[taken], taken + 100))
        ++taken;
    CHECK(taken == offered || d.reorder);
    if (turn >= TURNS)
        return sent != arrived || taken != offered || d.sending;
    const unsigned busy = sent - d.completed_tx;
    CHECK(busy <= 8);
    for (unsigned i = next_random() % (9 - busy); i; --i, ++sent)
    {
        lengths[sent] = 14 + (sent < 1501 ? sent : next_random() % 1501);
        CHECK(native_sends(lengths[sent], sent));
    }
    for (unsigned i = next_random() % 9; i && offered < sent; --i, ++offered)
        peer_sends(lengths[offered], offered + 100);
    return 1;
}

static void test_traffic(const char* test, bool silent)
{
    sent = arrived = offered = taken = 0;
    d.silent = silent;
    CHECK(run(test, traffic, 1 << 20));
    d.silent = false;
    CHECK(sent > 8000 && arrived == sent && taken == offered);
    CHECK(net.link.stats.tx_packets == sent && net.link.stats.rx_packets == offered);
    CHECK(!net.link.stats.rx_dropped && !net.link.stats.tx_busy);
}

static int link_changes(unsigned turn)
{
    if (turn == 0)
        CHECK(net.link.up);
    if (turn == 1)
        d.up = false;
    if (turn == 3)
        CHECK(!net.link.up);
    if (turn == 4)
        d.up = true;
    if (turn == 6)
        CHECK(net.link.up && native_sends(60, 1));
    if (turn == 7)
        CHECK(got_count == 1 && got[0].length == 60);
    return turn < 9;
}

// The peer sends more than the native side takes. Losses are counted and the stream goes on.
static int flood(unsigned turn)
{
    static unsigned tag;
    if (!turn)
        tag = 0;
    if (turn < 200)
    {
        while (give_count < 20)
            peer_sends(200, tag++);
        return 1;
    }
    if (turn == 200)
    {
        ll_frame* frame;
        CHECK(net.link.stats.rx_packets == 8 && net.link.stats.rx_dropped > 1000);
        while (ll_frame_peek(&net.rx, 7, &frame) == 1)
            ll_frame_release(&net.rx);
        give_count = 0;
        return 1;
    }
    if (turn == 201)
        return 1;
    if (turn == 202)
    {
        ll_frame* frame;
        while (ll_frame_peek(&net.rx, 7, &frame) == 1)
            ll_frame_release(&net.rx);
        peer_sends(300, 4242);
        return 1;
    }
    CHECK(native_receives(300, 4242));
    return 0;
}

// Frames keep arriving in the middle of the driver's work. None is lost while the native side keeps up.
static int stream(unsigned turn)
{
    ll_frame* frame;
    if (!turn)
        d.stream = 2000;
    while (ll_frame_peek(&net.rx, 7, &frame) == 1)
        ll_frame_release(&net.rx);
    if (d.stream || turn < 4)
        return 1;
    CHECK(net.link.stats.rx_packets == 2000 && !net.link.stats.rx_dropped);
    return 0;
}

// The cable is pulled with a frame on its way, and put back.
static int pulled(unsigned turn)
{
    if (turn == 3 || turn == 4 || turn == 10)
        CHECK(native_sends(60, turn));
    if (turn == 3)
        d.up = false;
    if (turn == 8)
        d.up = true;
    if (turn == 14)
        CHECK(got_count == 3 && net.link.up);
    return turn < 14;
}

static int both_ways(unsigned turn)
{
    static unsigned begun;
    ll_frame* frame;
    if (!turn)
        begun = 0;
    while (ll_frame_peek(&net.rx, 7, &frame) == 1)
        ll_frame_release(&net.rx);
    got_count = 0;
    for (; begun - d.completed_tx < 8; ++begun)
        native_sends(1514, begun);
    for (unsigned i = 0; i < 8; ++i)
        peer_sends(1514, i);
    return turn < 200;
}

static int nothing(unsigned turn)
{
    return turn < 14;
}

// Completions out of order: every frame arrives once, unchanged.
static int reordered(unsigned turn)
{
    static bool seen[8];
    if (turn % 2 == 0)
    {
        memset(seen, 0, sizeof(seen));
        for (unsigned i = 0; i < 8; ++i)
        {
            CHECK(native_sends(100 + i, i));
            peer_sends(100 + i, i);
        }
        return turn < 100;
    }
    ll_frame* frame;
    CHECK(got_count == 8);
    got_count = 0;
    for (unsigned count = 0; count < 8; ++count)
    {
        CHECK(ll_frame_peek(&net.rx, 7, &frame) == 1);
        const unsigned i = frame->length - 100u;
        ll_u8 expected[1514];
        CHECK(i < 8 && !seen[i]);
        seen[i] = true;
        build(expected, 100 + i, i);
        CHECK(!memcmp(frame->data, expected, 100 + i));
        ll_frame_release(&net.rx);
    }
    return 1;
}

int main(int argc, char** argv)
{
    (void)argv;
    d.verbose = argc > 1;
    CHECK(run("start and stop", nothing, 1 << 20));
    test_traffic("traffic", false);
    test_traffic("traffic without interrupts", true);
    CHECK(run("link changes", link_changes, 1 << 20));
    CHECK(run("flood", flood, 1 << 20));
    d.reorder = true;
    CHECK(run("reordered completions", reordered, 1 << 20));
    d.reorder = false;
    // Too little memory: either an orderly end by the runtime, or a driver that works with less.
    unsigned refused = 0;
    for (size_t heap = 8 * 4096; heap <= 64 * 4096; heap += 4096)
        refused += !run("little memory", nothing, heap);
    CHECK(refused > 0 && refused < 56);
    refused = 0;
    for (size_t heap = 9 * 4096; heap <= 24 * 4096; heap += 4096)
        refused += !run_alone("little memory both ways", both_ways, heap);
    CHECK(refused > 0 && refused < 12);
    CHECK(run("stream", stream, 1 << 20));
    CHECK(run("cable pulled", pulled, 1 << 20));
    for (unsigned at = 2; at < 12; ++at)
    {
        flap = at;
        CHECK(run("link change within a slice", nothing, 1 << 20));
    }
    printf("liblinux scope=hosted driver=virtio_net traffic=pass silence=pass link=pass flood=pass order=pass memory=pass "
           "stream=pass\n");
    return 0;
}
