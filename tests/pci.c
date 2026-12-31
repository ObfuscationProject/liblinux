// SPDX-License-Identifier: MIT
// Runs the unmodified e1000e driver on the runtime in a process. This file plays the supervisor,
// an 82574L card as its public datasheet describes it, and the peer at the other end of the cable.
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
    BAR_BYTES = 128 << 10,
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
    bool masked, line, told, attached, mapped, master;
    struct
    {
        void* memory;
        size_t size;
    } block[32];
    char last_log[128], reason[128];
} d;

// The card.
static struct
{
    ll_u32 reg[BAR_BYTES / 4];
    ll_u16 phy[32];
    ll_u32 icr, ims;
    bool cable, stuck, link;
    unsigned resets, sent;
    Frame part;
} card;

enum
{
    CTRL = 0,
    STATUS = 0x8,
    EECD = 0x10,
    EERD = 0x14,
    CTRL_EXT = 0x18,
    MDIC = 0x20,
    ICR = 0xc0,
    ICS = 0xc8,
    IMS = 0xd0,
    IMC = 0xd8,
    EIAC = 0xdc,
    IVAR = 0xe4,
    RCTL = 0x100,
    TCTL = 0x400,
    EXTCNF = 0xf00,
    EEMNGCTL = 0x1010,
    RDBAL = 0x2800,
    RDLEN = 0x2808,
    RDH = 0x2810,
    RDT = 0x2818,
    TDBAL = 0x3800,
    TDLEN = 0x3808,
    TDH = 0x3810,
    TDT = 0x3818,
    SWSM = 0x5b50,
    LSC = 4,
    RXQ0 = 1 << 20,
    TXQ0 = 1 << 22,
    OTHER = 1 << 24,
};
#define R(offset) card.reg[(offset) / 4]

static jmp_buf ended;
static _Alignas(65536) unsigned char registers[BAR_BYTES];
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

// Turns causes into the vectors that the driver chose, or into the line.
static void raise_interrupts(void)
{
    const ll_u32 on = card.icr & card.ims;
    if (!on)
    {
        d.line = false;
        return;
    }
    if (d.kind == LL_PCI_MSIX)
    {
        const ll_u32 cause[3] = {RXQ0, TXQ0, OTHER};
        for (unsigned i = 0; i < 3; ++i)
        {
            const ll_u32 entry = R(IVAR) >> (8 * i);
            if (!(on & cause[i]) || !(entry & 8))
                continue;
            CHECK((entry & 7) < d.vectors);
            d.pending |= 1u << (entry & 7);
            // Sending the message clears and masks what EIAC names.
            card.icr &= ~(cause[i] & R(EIAC));
            card.ims &= ~(cause[i] & R(EIAC));
            if (cause[i] == OTHER)
                card.ims &= ~OTHER;
        }
    }
    else if (d.kind == LL_PCI_MSI)
        d.pending |= 1;
    else
        d.line = true;
}

static void cause(ll_u32 bits)
{
    if (bits & (LSC | 0x40))
        bits |= OTHER;
    card.icr |= bits;
    raise_interrupts();
}

static void show_link(bool changed)
{
    const bool link = card.cable && !(card.phy[0] & 0x0800);
    card.phy[1] = 0x7949 | (link ? 0x24 : 0);
    card.phy[5] = link ? 0xc5e1 : 0;
    card.phy[10] = link ? 0x3c00 : 0;
    card.phy[17] = link ? 0xac08 : 0;
    R(STATUS) = 0x280 | (link ? 3 : 0);
    changed |= link != card.link;
    card.link = link;
    if (changed)
        cause(LSC);
}

static void reset_card(void)
{
    ++card.resets;
    memset(card.reg, 0, sizeof(card.reg));
    card.icr = card.ims = 0;
    card.part.length = 0;
    d.line = false;
    R(EECD) = 0x300 | 1 << 11; // present, loaded, 2048 words
    R(EEMNGCTL) = 1 << 18;
    memcpy(&R(0x5400), mac, 6);
    R(0x5404) |= 1u << 31;
    show_link(false);
}

static ll_u16 eeprom(unsigned word)
{
    ll_u16 sum = 0;
    if (word < 3)
        return (ll_u16)(mac[2 * word] | mac[2 * word + 1] << 8);
    if (word == 3)
        return 0x0400; // the checksum is valid
    if (word != 0x3f)
        return 0;
    for (unsigned i = 0; i < 0x3f; ++i)
        sum += eeprom(i);
    return (ll_u16)(0xbaba - sum);
}

static void transmit(void)
{
    if (card.stuck || !card.link || !(R(TCTL) & 2))
        return;
    const ll_u32 count = R(TDLEN) / 16;
    bool any = false;
    while (count && R(TDH) != R(TDT))
    {
        const ll_u64 ring = R(TDBAL) | (ll_u64)R(TDBAL + 4) << 32;
        ll_u32* item = dma(ring + 16 * R(TDH), 16);
        CHECK(R(TDT) < count);
        const bool context = (item[2] >> 29 & 1) && !(item[2] >> 20 & 15);
        if (!context)
        {
            const unsigned size = item[2] & (item[2] >> 29 & 1 ? 0xfffff : 0xffff);
            const void* data = dma(item[0] | (ll_u64)item[1] << 32, size);
            CHECK(size && card.part.length + size <= 1514);
            memcpy(card.part.data + card.part.length, data, size);
            card.part.length += size;
        }
        if (item[2] >> 24 & 1)
        {
            CHECK(got_count < 64 && card.part.length >= 17);
            got[got_count++] = card.part;
            card.part.length = 0;
            ++card.sent;
        }
        if (item[2] >> 27 & 1)
        {
            item[3] |= 1;
            any = true;
        }
        R(TDH) = (R(TDH) + 1) % count;
    }
    if (any)
        cause(1 | TXQ0);
}

static void receive(void)
{
    const ll_u32 count = R(RDLEN) / 16;
    unsigned done = 0;
    if (!(R(RCTL) & 2) || !card.link || !count)
        return;
    while (done < give_count && R(RDH) != R(RDT))
    {
        const ll_u64 ring = R(RDBAL) | (ll_u64)R(RDBAL + 4) << 32;
        ll_u32* item = dma(ring + 16 * R(RDH), 16);
        const Frame* frame = &give[done++];
        const bool stripped = frame->vlan >= 0 && (R(CTRL) >> 30 & 1);
        // The checksum of Ethernet stays unless the driver has it cut off.
        const unsigned length = frame->length + (R(RCTL) >> 26 & 1 ? 0 : 4);
        ll_u8* data = dma(item[0] | (ll_u64)item[1] << 32, length);
        memcpy(data, frame->data, frame->length);
        memset(data + frame->length, 0xee, length - frame->length);
        item[0] = 0;
        item[1] = 0;
        item[2] = 7 | (stripped ? 8 : 0);
        item[3] = length | (stripped ? (ll_u32)frame->vlan << 16 : 0);
        R(RDH) = (R(RDH) + 1) % count;
    }
    if (done)
        cause(0x80 | RXQ0);
    memmove(give, give + done, (give_count - done) * sizeof(*give));
    give_count -= done;
}

static ll_u32 card_read(ll_u32 offset)
{
    ll_u32 value;
    switch (offset)
    {
        case ICR:
            value = card.icr ? card.icr | (card.icr & card.ims ? 1u << 31 : 0) : 0;
            // Reading clears, and masks when the driver asked for that.
            if (R(CTRL_EXT) >> 27 & 1 && value >> 31)
                card.ims &= ~R(0xe0);
            card.icr = 0;
            raise_interrupts();
            return value;
        case IMS:
            return card.ims;
        case STATUS:
            // The driver waits for the end of transfers after it forbade them.
            return R(STATUS) | (R(CTRL) >> 2 & 1 ? 0 : 1 << 19);
        default:
            return R(offset);
    }
}

static void card_write(ll_u32 offset, ll_u32 value)
{
    switch (offset)
    {
        case CTRL:
            R(CTRL) = value & ~(1u << 26 | 1u << 31);
            if (value >> 26 & 1)
                reset_card();
            else if (value >> 31)
                show_link(true);
            return;
        case STATUS:
        case ICR:
            return;
        case EERD:
            R(EERD) = value & 1 ? (ll_u32)eeprom(value >> 2 & 0x3fff) << 16 | 2 : value;
            return;
        case MDIC:
        {
            const unsigned at = value >> 16 & 31;
            CHECK((value >> 21 & 31) == 1);
            if (value >> 26 & 1)
            {
                card.phy[at] = (ll_u16)value;
                if (!at && value & 0x8200)
                {
                    card.phy[0] &= (ll_u16)~0x8200;
                    show_link(true);
                }
                R(MDIC) = value | 1u << 28;
            }
            else
                R(MDIC) = (value & 0xffff0000) | card.phy[at] | 1u << 28;
            return;
        }
        case ICS:
            card.icr |= value;
            raise_interrupts();
            return;
        case IMS:
            card.ims |= value;
            raise_interrupts();
            return;
        case IMC:
            card.ims &= ~value;
            raise_interrupts();
            return;
        default:
            R(offset) = value;
            if (offset == TDT)
                transmit();
    }
}

ll_u64 ll_host_read(const volatile void* address, unsigned width)
{
    const size_t offset = (size_t)((const volatile unsigned char*)address - registers);
    CHECK(d.mapped && width == 4 && offset < BAR_BYTES && !(offset & 3));
    return card_read((ll_u32)offset);
}

void ll_host_write(volatile void* address, ll_u64 value, unsigned width)
{
    const size_t offset = (size_t)((volatile unsigned char*)address - registers);
    CHECK(d.mapped && width == 4 && offset < BAR_BYTES && !(offset & 3));
    card_write((ll_u32)offset, (ll_u32)value);
}

// The configuration space as the kernel lets the domain see it: an endpoint with its PCI Express capability.
static ll_u32 config(ll_u32 offset)
{
    switch (offset & ~3u)
    {
        case 0:
            return 0x10d38086;
        case 4:
            return 0x00100006;
        case 8:
            return 0x02000000;
        case 0x2c:
            return 0x00008086;
        case 0x34:
            return 0xe0;
        case 0xe0:
            return 0x00010010;
        case 0xf0:
            return 0x10110000; // link status: one lane of 2.5 GT/s
        default:
            return 0;
    }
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
        if (r->flags & kind & ~want.refused)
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
    transmit();
    receive();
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
            if (r.offset)
                r.status = LL_UNSUPPORTED;
            r.value = 0xfe000000;
            r.auxiliary = BAR_BYTES;
            break;
        case LL_PCI_CONFIG:
            CHECK(r.length == 1 || r.length == 2 || r.length == 4);
            CHECK(!(r.offset % r.length) && r.offset + r.length <= 4096);
            if (!r.flags)
                r.value = config(r.offset) >> (8 * (r.offset & 3)) & (0xffffffffu >> (32 - 8 * r.length));
            break;
        case LL_PCI_MAP:
            CHECK(!r.offset && !r.value && r.length == BAR_BYTES && !d.mapped);
            d.mapped = true;
            r.value = (uintptr_t)registers;
            break;
        case LL_PCI_UNMAP:
            CHECK(d.mapped && r.value == (uintptr_t)registers);
            d.mapped = false;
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
    memset(&card, 0, sizeof(card));
    card.cable = !want.down;
    card.phy[0] = 0x1140;
    card.phy[2] = 0x0141;
    card.phy[3] = 0x0cb1;
    card.phy[15] = 0x3000;
    reset_card();
    card.resets = 0;
    got_count = give_count = 0;
    wire.header = (ll_header){.magic = LL_MAGIC, .major = LL_MAJOR, .minor = LL_PCI_MINOR, .size = sizeof(ll_exchange),
                              .target = LL_X86_64, .offered = LL_PCI | LL_ETHERNET, .required = LL_PCI | LL_ETHERNET,
                              .generation = GENERATION, .device = DEVICE, .page_size = LL_PAGE,
                              .tick_ns = LL_TICK_NS, .slots = LL_SLOTS, .arena_pages = (ll_u32)pages};
    free(heap);
    heap = aligned_alloc(LL_PCI_RUN, pages * LL_PAGE);
    memset(heap, 0xa5, pages * LL_PAGE);
    for (size_t i = 0; i < pages / 16; ++i)
        runs[i] = BUS + (uintptr_t)heap + i * LL_PCI_RUN;
    if (setjmp(ended))
        return false;
    ll_main(&wire, &net, heap, pages * LL_PAGE);
    // The driver gave everything back.
    CHECK(!ll_heap_used() && !d.coherent && !d.vectors && !d.mapped && !d.master);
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
            card.cable = true;
            show_link(false);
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
            card.cable = false;
            show_link(false);
            for (unsigned i = 0; i < 6; ++i)
                native_sends(100, i);
            since = 1; // the one that got through
            break;
        case 3:
            if (!link_is(false) || d.finished != since + 6)
                return 1;
            CHECK(!got_count);
            card.cable = true;
            show_link(false);
    }
    ++phase;
    return 1;
}

// The card stops sending. The driver notices, resets it and goes on.
static int stuck(unsigned turn)
{
    if (!turn)
        phase = 0;
    CHECK(d.now < 20000);
    switch (phase)
    {
        case 0:
            if (!net.link.up)
                return 1;
            card.stuck = true;
            card.resets = 0;
            for (unsigned i = 0; i < 8; ++i)
                native_sends(200, i);
            break;
        case 1:
            if (!card.resets)
                return 1;
            card.stuck = false;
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
    test_traffic("traffic with MSI", LL_PCI_MSIX);
    test_traffic("traffic with a line", LL_PCI_MSIX | LL_PCI_MSI);
    want.down = true;
    CHECK(run("cable", cable, 1024));
    want.down = false;
    CHECK(run("stuck card", stuck, 1024));
    CHECK(run("flood", flood, 1024));
    CHECK(run("slow reader", slow, 1024));
    CHECK(run("tagged frame", tagged, 1024) && phase == 1000);
    // The supervisor may stop the domain at any time, also while the driver sleeps in its probe.
    for (want.stop_at = 1; want.stop_at < 60; ++want.stop_at)
        CHECK(run("early stop", nothing, 1024));
    want.stop_at = 0;
    // Too little memory: either an orderly end by the runtime, or a driver that works with less.
    unsigned refused = 0;
    for (size_t pages = 16; pages <= 512; pages += 16)
        refused += !run_alone("little memory", both_ways, pages);
    CHECK(refused > 0 && refused < 8);
    printf("liblinux scope=hosted driver=e1000e traffic=pass msi=pass line=pass cable=pass hang=pass flood=pass "
           "backlog=pass vlan=pass stop=pass memory=pass\n");
    return 0;
}
