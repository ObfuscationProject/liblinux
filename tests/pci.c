// SPDX-License-Identifier: MIT
// Runs an unmodified driver of a PCI card on the runtime in a process. This file plays the supervisor
// and the peer at the other end of the cable. CARD names the model of the card.
#include "liblinux/pci.h"
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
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
static const ll_u8 mac[6] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};
enum
{
    WINDOW = 128 << 10, // more than any BAR of a model
    DEVICE = 9,
    GENERATION = 7,
};

// The peer's side of a test, called at every wait. Zero ends the domain with an orderly stop.
typedef int Step(unsigned turn);

typedef struct Frame
{
    unsigned length;
    int vlan; // The tag that the card takes off, or -1
    ll_u8 data[1522];
} Frame;

static Frame got[64], give[64];
static unsigned got_count, give_count;

// What a test wants from the machine. The rest starts at zero for every run.
static struct
{
    ll_u32 refused;    // vector kinds that the supervisor does not give
    bool verbose, down; // no cable at the start
    unsigned stop_at;  // the shutdown comes with this event instead of a step's answer
} want;

static struct
{
    Step* step;
    ll_u64 now, armed, sequence, event, finished;
    unsigned waits, idle, slice, kind, vectors, coherent;
    ll_u32 pending;
    bool masked, line, told, attached, mapped[6], master;
    struct
    {
        void* memory;
        size_t size;
    } block[32];
    char last_log[128], reason[128];
} d;

// The cable as the tests move it, and a card that takes no more frames.
static struct
{
    bool cable, stuck;
} machine;

static jmp_buf ended;
static _Alignas(65536) unsigned char registers[6][WINDOW];
static unsigned char* heap;
static ll_u64 runs[LL_PCI_HEAP_PAGES / 16];

const ll_u64* ll_host_runs(void)
{
    return runs;
}

ll_net_buffer* ll_host_dma(ll_u32 page)
{
    (void)page;
    abort();
}

void ll_host_log(const char* line)
{
    snprintf(d.last_log, sizeof(d.last_log), "%s", line);
    if (want.verbose)
        fprintf(stderr, "  %s\n", line);
}

_Noreturn void ll_host_end(const char* reason)
{
    snprintf(d.reason, sizeof(d.reason), "%s", reason);
    longjmp(ended, 1);
}

// Bus addresses differ from pointers so that a mix of both is found.
#define BUS 0x100000000000ull

// The memory behind a transfer. Everything outside of what the domain owns is a mistake.
static void* dma(ll_u64 address, size_t size)
{
    CHECK(d.master);
    unsigned char* at = (unsigned char*)(uintptr_t)(address - BUS);
    const size_t heap_size = wire.header.arena_pages * LL_PAGE;
    if (at >= heap && at + size <= heap + heap_size)
    {
        CHECK((size_t)(at - heap) / LL_PCI_RUN == ((size_t)(at - heap) + size - 1) / LL_PCI_RUN);
        return at;
    }
    for (unsigned i = 0; i < 32; ++i)
        if (d.block[i].memory && at >= (unsigned char*)d.block[i].memory
            && at + size <= (unsigned char*)d.block[i].memory + d.block[i].size)
            return at;
    CHECK(!"a transfer into memory of the domain");
    return NULL;
}

/*
 * A model has card_power, card_config, card_bar (its size), card_get, card_put, card_transmit,
 * card_receive, card_cable (after a change) and, with a watchdog, card_resets. It fills got, empties give and sets
 * d.pending or d.line. KINDS are the interrupts it has.
 */
#include CARD

static unsigned bar_of(const volatile void* address, size_t* offset)
{
    const size_t at = (size_t)((const volatile unsigned char*)address - registers[0]);
    CHECK(at < sizeof(registers));
    *offset = at % WINDOW;
    CHECK(d.mapped[at / WINDOW] && *offset < card_bar((unsigned)(at / WINDOW)));
    return (unsigned)(at / WINDOW);
}

ll_u64 ll_host_read(const volatile void* address, unsigned width)
{
    size_t offset;
    const unsigned bar = bar_of(address, &offset);
    return card_get(bar, offset, width);
}

void ll_host_write(volatile void* address, ll_u64 value, unsigned width)
{
    size_t offset;
    const unsigned bar = bar_of(address, &offset);
    card_put(bar, offset, value, width);
}

static void coherent(ll_message* r)
{
    unsigned i = 0;
    while (i < 32 && d.block[i].memory)
        ++i;
    CHECK(i < 32 && r->length && r->value > 0xffffffffull);
    d.block[i].size = r->length;
    d.block[i].memory = aligned_alloc(4096, (r->length + 4095ull) & ~4095ull);
    memset(d.block[i].memory, 0, r->length);
    ++d.coherent;
    r->value = BUS + (uintptr_t)d.block[i].memory;
    r->auxiliary = (uintptr_t)d.block[i].memory;
}

static void coherent_free(const ll_message* r)
{
    for (unsigned i = 0; i < 32; ++i)
        if (d.block[i].memory && (uintptr_t)d.block[i].memory == r->value)
        {
            free(d.block[i].memory);
            d.block[i].memory = NULL;
            --d.coherent;
            return;
        }
    CHECK(!"memory that the domain owns");
}

static void vectors(ll_message* r)
{
    if (!r->length)
    {
        d.kind = d.vectors = 0;
        d.pending = 0;
        return;
    }
    CHECK(!d.vectors && r->flags);
    for (ll_u32 kind = LL_PCI_MSIX; kind; kind >>= 1)
        if (r->flags & kind & ~want.refused & (KINDS))
        {
            d.kind = kind;
            d.vectors = r->length = kind == LL_PCI_MSIX ? r->length : 1;
            r->flags = kind;
            d.masked = false;
            return;
        }
    r->status = LL_UNSUPPORTED;
}

static void next_event(ll_message* event)
{
    // The line reaches the kernel only while it is open.
    if (d.kind == LL_PCI_INTX && d.line && !d.masked)
    {
        d.pending |= 1;
        d.masked = true;
    }
    event->operation = d.pending ? LL_IRQ : net.tx.head != net.tx.tail && d.attached ? LL_NET_WAKE : LL_TIMER;
    event->auxiliary = d.pending;
    d.pending = 0;
    if (event->operation == LL_TIMER)
        d.now += d.armed;
}

static void wait_for_event(const ll_message* r)
{
    ll_message event = {.size = sizeof(event), .generation = GENERATION, .handle = DEVICE};
    CHECK(d.armed && r->value >= d.finished && net.tx.head == net.tx.tail);
    d.finished = r->value;
    d.slice = 0;
    d.attached |= net.link.generation == GENERATION;
    // Frames move only once the driver has said that it is there.
    const int more = d.attached && !d.told ? d.step(d.waits++) : ++d.idle < 10000;
    CHECK(d.idle < 10000);
    card_transmit();
    card_receive();
    next_event(&event);
    if (!d.told && (want.stop_at ? d.event + 1 == want.stop_at : !more))
    {
        event.operation = LL_SHUTDOWN;
        event.auxiliary = 0;
        d.told = true;
    }
    d.armed = 0;
    event.sequence = ++d.event;
    event.value = d.now;
    CHECK(ll_put(&wire.events, &event) == 1);
}

void ll_host_enter(void)
{
    ll_message r;
    CHECK(ll_get(&wire.commands, &r) == 1);
    CHECK(r.size == sizeof(r) && r.generation == GENERATION && r.sequence == ++d.sequence && !r.status);
    CHECK(r.handle == DEVICE && !r.auxiliary && !r.reserved);
    CHECK(++d.slice <= 1024 || r.operation == LL_ABORT);
    switch (r.operation)
    {
        case LL_HELLO:
            CHECK(d.sequence == 1);
            break;
        case LL_CLOCK:
            r.value = d.now * LL_TICK_NS + d.sequence * 20000;
            r.auxiliary = 0;
            break;
        case LL_PCI_BAR:
            CHECK(r.offset < 6);
            r.value = 0xfe000000 + (ll_u64)r.offset * WINDOW;
            r.auxiliary = card_bar(r.offset);
            if (!r.auxiliary)
                r.status = LL_UNSUPPORTED;
            break;
        case LL_PCI_CONFIG:
            CHECK(r.length == 1 || r.length == 2 || r.length == 4);
            CHECK(!(r.offset % r.length) && r.offset + r.length <= 4096);
            if (!r.flags)
                r.value = card_config(r.offset) >> (8 * (r.offset & 3)) & (0xffffffffu >> (32 - 8 * r.length));
            break;
        case LL_PCI_MAP:
            CHECK(r.offset < 6 && !r.value && r.length && r.length == card_bar(r.offset) && !d.mapped[r.offset]);
            d.mapped[r.offset] = true;
            r.value = (uintptr_t)registers[r.offset];
            break;
        case LL_PCI_UNMAP:
        {
            const size_t bar = (size_t)(r.value - (uintptr_t)registers) / WINDOW;
            CHECK(bar < 6 && r.value == (uintptr_t)registers[bar] && d.mapped[bar]);
            d.mapped[bar] = false;
        }
            break;
        case LL_PCI_COHERENT:
            coherent(&r);
            break;
        case LL_PCI_COHERENT_FREE:
            coherent_free(&r);
            break;
        case LL_PCI_VECTORS:
            vectors(&r);
            break;
        case LL_PCI_MASK:
            CHECK(r.offset < d.vectors && r.flags <= 1);
            d.masked = r.flags;
            break;
        case LL_PCI_MASTER:
            d.master = r.flags;
            break;
        case LL_ARM:
            CHECK(!d.armed && r.value && r.value <= 50);
            d.armed = r.value;
            break;
        case LL_WAIT:
            wait_for_event(&r);
            break;
        case LL_ABORT:
            return;
        default:
            CHECK(!"known operation");
    }
    CHECK(ll_put(&wire.replies, &r) == 1);
}

// True after an orderly stop, false when the domain ended itself.
static bool run(const char* test, Step* step, size_t pages)
{
    name = test;
    for (unsigned i = 0; i < 32; ++i)
        free(d.block[i].memory);
    memset(&d, 0, sizeof(d));
    d.step = step;
    memset(&wire, 0, sizeof(wire));
    memset(&net, 0, sizeof(net));
    machine.cable = !want.down;
    machine.stuck = false;
    got_count = give_count = 0;
    card_power();
    wire.header = (ll_header){.magic = LL_MAGIC, .major = LL_MAJOR, .minor = LL_PCI_MINOR, .size = sizeof(ll_exchange),
                              .target = LL_X86_64, .offered = LL_PCI | LL_ETHERNET, .required = LL_PCI | LL_ETHERNET,
                              .generation = GENERATION, .device = DEVICE, .page_size = LL_PAGE,
                              .tick_ns = LL_TICK_NS, .slots = LL_SLOTS, .arena_pages = (ll_u32)pages};
    free(heap);
    // The last run may be only partly granted.
    const size_t count = (pages * LL_PAGE + LL_PCI_RUN - 1) / LL_PCI_RUN;
    heap = aligned_alloc(LL_PCI_RUN, count * LL_PCI_RUN);
    memset(heap, 0xa5, pages * LL_PAGE);
    for (size_t i = 0; i < count; ++i)
        runs[i] = BUS + (uintptr_t)heap + i * LL_PCI_RUN;
    if (setjmp(ended))
        return false;
    ll_main(&wire, &net, heap, pages * LL_PAGE);
    // The driver gave everything back.
    CHECK(!ll_heap_used() && !d.coherent && !d.vectors && !d.master);
    for (unsigned i = 0; i < 6; ++i)
        CHECK(!d.mapped[i]);
    return true;
}

// A driver that is ended in the middle leaves its variables as they are. The next run needs a new process.
static bool run_alone(const char* test, Step* step, size_t pages)
{
    int status;
    fflush(NULL);
    const pid_t child = fork();
    if (!child)
        _exit(run(test, step, pages) ? 0 : 2);
    name = test;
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

static void native_sends(unsigned length, unsigned tag)
{
    ll_u8 data[1514];
    build(data, length, tag);
    CHECK(ll_frame_put(&net.tx, GENERATION, data, length) == 1);
}

static void peer_sends(unsigned length, unsigned tag)
{
    CHECK(give_count < 64);
    give[give_count].length = length;
    give[give_count].vlan = -1;
    build(give[give_count++].data, length, tag);
}

static bool native_receives(unsigned length, unsigned tag)
{
    ll_frame* frame;
    ll_u8 expected[1514];
    const int found = ll_frame_peek(&net.rx, GENERATION, &frame);
    CHECK(found >= 0);
    if (!found)
        return false;
    build(expected, length, tag);
    CHECK(frame->length == length && !memcmp(frame->data, expected, length));
    ll_frame_release(&net.rx);
    return true;
}

// What arrived at the peer. Very short frames come with zeros behind them.
static void peer_receives(const Frame* frame, unsigned length, unsigned tag)
{
    ll_u8 expected[1514];
    build(expected, length, tag);
    CHECK(frame->length == length || (frame->length > length && frame->length <= 60));
    CHECK(!memcmp(frame->data, expected, length));
    for (unsigned i = length; i < frame->length; ++i)
        CHECK(!frame->data[i]);
}

#define TURNS 4000
static unsigned lengths[TURNS * 8], sent, arrived, offered, taken, linked;

static int traffic(unsigned turn)
{
    CHECK(net.link.generation == GENERATION && !memcmp(net.link.mac, mac, 6));
    for (unsigned i = 0; i < got_count; ++i, ++arrived)
        peer_receives(&got[i], lengths[arrived], arrived);
    got_count = 0;
    while (taken < offered && native_receives(lengths[taken], taken + 100))
        ++taken;
    if (!net.link.up)
    {
        CHECK(turn < 1000 && !sent);
        return 1;
    }
    linked += !linked ? turn + 1 : 0;
    if (turn >= TURNS)
        return sent != arrived || taken != offered || d.finished != sent;
    const unsigned busy = sent - (unsigned)d.finished;
    CHECK(busy <= 8);
    for (unsigned i = next_random() % (9 - busy); i; --i, ++sent)
    {
        lengths[sent] = 14 + (sent < 1501 ? sent : next_random() % 1501);
        native_sends(lengths[sent], sent);
    }
    // The ring towards the native side holds eight frames.
    while (offered - taken < 8 && offered < sent && next_random() % 4)
    {
        peer_sends(lengths[offered], offered + 100);
        ++offered;
    }
    return 1;
}

static void test_traffic(const char* test, ll_u32 refused)
{
    sent = arrived = offered = taken = linked = 0;
    want.refused = refused;
    CHECK(run(test, traffic, 1024));
    want.refused = 0;
    CHECK(sent > 8000 && arrived == sent && taken == offered && linked);
    CHECK(net.link.stats.tx_packets == sent && net.link.stats.rx_packets == offered);
    CHECK(!net.link.stats.rx_dropped && !net.link.stats.tx_busy);
}

static bool link_is(bool up)
{
    CHECK(d.now < 6000);
    return net.link.up == up;
}

// The cable comes late, goes with frames on their way and comes back.
static unsigned phase;
static ll_u64 since;
static int cable(unsigned turn)
{
    if (!turn)
        phase = 0, since = d.now;
    switch (phase)
    {
        case 0:
            CHECK(!net.link.up);
            if (d.now - since < 300)
                return 1;
            machine.cable = true;
            card_cable();
            break;
        case 1:
        case 4:
            if (!link_is(true))
                return 1;
            native_sends(60, phase);
            break;
        case 2:
        case 5:
            if (!got_count)
                return 1;
            peer_receives(&got[0], 60, phase - 1);
            got_count = 0;
            if (phase == 5)
                return 0;
            // These are lost, and the native side gets their credit back.
            machine.cable = false;
            card_cable();
            for (unsigned i = 0; i < 6; ++i)
                native_sends(100, i);
            since = 1; // the one that got through
            break;
        case 3:
            if (!link_is(false) || d.finished != since + 6)
                return 1;
            CHECK(!got_count);
            machine.cable = true;
            card_cable();
    }
    ++phase;
    return 1;
}

// The card stops sending. The driver notices, resets it and goes on.
#ifndef NO_WATCHDOG
static int stuck(unsigned turn)
{
    static unsigned before;
    if (!turn)
        phase = 0;
    CHECK(d.now < 20000);
    switch (phase)
    {
        case 0:
            if (!net.link.up)
                return 1;
            machine.stuck = true;
            before = card_resets();
            for (unsigned i = 0; i < 8; ++i)
                native_sends(200, i);
            break;
        case 1:
            if (card_resets() == before)
                return 1;
            machine.stuck = false;
            break;
        case 2:
            if (!net.link.up || d.finished < 8)
                return 1;
            native_sends(300, 3);
            break;
        case 3:
            if (!got_count)
                return 1;
            peer_receives(&got[0], 300, 3);
            return 0;
    }
    ++phase;
    return 1;
}

#endif

// More frames than the native side takes. Losses are counted and the stream goes on.
static int flood(unsigned turn)
{
    if (!turn)
        phase = 0;
    if (!net.link.up)
        return 1;
    if (++phase < 200)
    {
        while (give_count < 40)
            peer_sends(200, phase);
        return 1;
    }
    if (phase == 200)
        give_count = 0;
    if (phase < 210)
        return 1;
    ll_frame* frame;
    if (phase == 210)
    {
        CHECK(net.link.stats.rx_packets == 8 && net.link.stats.rx_dropped > 1000);
        while (ll_frame_peek(&net.rx, GENERATION, &frame) == 1)
            ll_frame_release(&net.rx);
        peer_sends(300, 4242);
        return 1;
    }
    if (phase == 211)
        return 1;
    CHECK(native_receives(300, 4242));
    return 0;
}

// A native side that empties the ring only now and then. The card keeps the rest, and nothing is lost.
static int slow(unsigned turn)
{
    if (!turn)
        phase = taken = offered = 0;
    if (!net.link.up)
        return 1;
    while (offered < 1000 && give_count < 40)
        peer_sends(200, offered++);
    if (++phase % 3)
        return 1;
    while (taken < offered && native_receives(200, taken))
        ++taken;
    CHECK(phase < 3000 && !net.link.stats.rx_dropped);
    return taken < 1000;
}

#ifdef VLAN
// The card takes a tag off, and the native side sees the frame as it was on the cable.
static int tagged(unsigned turn)
{
    ll_frame* frame;
    if (!turn)
        phase = 0;
    if (!net.link.up)
        return 1;
    if (!phase++)
    {
        peer_sends(100, 5);
        give[0].vlan = 0x2123;
        return 1;
    }
    if (ll_frame_peek(&net.rx, GENERATION, &frame) != 1)
        return phase < 100;
    ll_u8 plain[100];
    build(plain, 100, 5);
    CHECK(frame->length == 104 && !memcmp(frame->data, plain, 12));
    CHECK(!memcmp(frame->data + 12, (const ll_u8[]){0x81, 0x00, 0x21, 0x23}, 4));
    CHECK(!memcmp(frame->data + 16, plain + 12, 88));
    phase = 1000;
    return 0;
}

#endif

static int nothing(unsigned turn)
{
    return turn < 40;
}

// Full rings in both directions. Frames may be lost, their credit may not.
static int both_ways(unsigned turn)
{
    static unsigned begun;
    ll_frame* frame;
    if (!turn)
        begun = 0;
    CHECK(turn < 2000);
    while (ll_frame_peek(&net.rx, GENERATION, &frame) == 1)
        ll_frame_release(&net.rx);
    got_count = 0;
    if (!net.link.up)
        return 1;
    if (begun >= 2000)
        return d.finished != begun;
    for (; begun - d.finished < 8; ++begun)
        native_sends(1514, begun);
    while (give_count < 8)
        peer_sends(1514, give_count);
    return 1;
}

static int until_linked(unsigned turn)
{
    CHECK(turn < 1000);
    return !net.link.up;
}

int main(int argc, char** argv)
{
    (void)argv;
    want.verbose = argc > 1;
    CHECK(run("start and stop", until_linked, 1024));
    test_traffic("traffic with MSI-X", 0);
    if ((KINDS)&LL_PCI_MSI)
        test_traffic("traffic with MSI", LL_PCI_MSIX);
    test_traffic("traffic with a line", LL_PCI_MSIX | LL_PCI_MSI);
    want.down = true;
    CHECK(run("cable", cable, 1024));
    want.down = false;
#ifndef NO_WATCHDOG
    CHECK(run("stuck card", stuck, 1024));
#endif
    CHECK(run("flood", flood, 1024));
    CHECK(run("slow reader", slow, 1024));
#ifdef VLAN
    CHECK(run("tagged frame", tagged, 1024) && phase == 1000);
#endif
    // The supervisor may stop the domain at any time, also while the driver sleeps in its probe.
    for (want.stop_at = 1; want.stop_at < 60; ++want.stop_at)
        CHECK(run("early stop", nothing, 1024));
    want.stop_at = 0;
    // Too little memory: either an orderly end by the runtime, or a driver that works with less.
    unsigned refused = 0;
    for (size_t pages = 2; pages <= 512; pages += pages < 16 ? 2 : 16)
        refused += !run_alone("little memory", both_ways, pages);
    CHECK(refused > 0 && refused < 15);
    printf("liblinux scope=hosted driver=" DRIVER " traffic=pass kinds=%u cable=pass flood=pass backlog=pass stop=pass "
           "memory=pass\n", (unsigned)(KINDS));
    return 0;
}
