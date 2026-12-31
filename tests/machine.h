// SPDX-License-Identifier: MIT
// The supervisor's side of a domain with a PCI function, for a driver that runs in a process of its own.
// The test that includes this file has the service, CARD names the model of the card.
#include "liblinux/graphics.h"
#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

void ll_main(ll_exchange* exchange, void* shared, void* heap, size_t heap_size);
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
enum
{
    WINDOW = 128 << 10, // more than any BAR of a model
    DEVICE = 9,
    GENERATION = 7,
};

// What a test wants from the machine. The rest starts at zero for every run.
static struct
{
    ll_u32 refused;    // vector kinds that the supervisor does not give
    bool verbose;
    unsigned stop_at;  // the shutdown comes with this event instead of a step's answer
} want;

static struct
{
    ll_u64 now, armed, sequence, event;
    unsigned idle, slice, kind, vectors, coherent;
    ll_u32 pending;
    bool masked, line, told, mapped[6], master;
    struct
    {
        void* memory;
        size_t size;
    } block[32];
    char last_log[128], reason[128];
} d;

static ll_u64 machine_clock(void)
{
    return d.now * LL_TICK_NS + d.sequence * 20000;
}

static jmp_buf ended;
static _Alignas(65536) unsigned char registers[6][WINDOW];
static unsigned char* heap;
static ll_u64 runs[LL_PCI_HEAP_PAGES / 16];

const ll_u64* ll_host_runs(void)
{
    return runs;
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

// The memory of the service that has this bus address, or NULL.
static void* service_dma(ll_u64 address, size_t size);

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
    void* const other = service_dma(address, size);
    CHECK(other && "a transfer into memory of the domain");
    return other;
}

/*
 * A model of a card has these five. It sets d.pending or d.line. KINDS are the interrupts it has. The
 * rest is between it and the service.
 */
static void card_power(void);
static ll_u32 card_config(ll_u32 offset);
static size_t card_bar(unsigned index);
static ll_u64 card_get(unsigned bar, size_t offset, unsigned width);
static void card_put(unsigned bar, size_t offset, ll_u64 value, unsigned width);

// The service: what happens while the domain is parked, zero when the test is over,
static int service_turn(const ll_message* wait);
// an event of its own when no interrupt is there,
static bool service_event(ll_message* event);
// and its operations. False for an unknown one.
static bool service_call(ll_message* r);
// The kinds of interrupts that the card has.
static const ll_u32 card_kinds;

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
        if (r->flags & kind & ~want.refused & card_kinds)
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
    if (!d.pending && service_event(event))
        return;
    event->operation = d.pending ? LL_IRQ : LL_TIMER;
    event->auxiliary = d.pending;
    if (!d.pending)
        d.now += d.armed;
    d.pending = 0;
}

static void wait_for_event(const ll_message* r)
{
    ll_message event = {.size = sizeof(event), .generation = GENERATION, .handle = DEVICE};
    CHECK(d.armed);
    d.slice = 0;
    const int more = service_turn(r);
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
    CHECK(r.handle == DEVICE && !r.reserved);
    CHECK(++d.slice <= 1024 || r.operation == LL_ABORT);
    switch (r.operation)
    {
        case LL_HELLO:
            CHECK(d.sequence == 1);
            break;
        case LL_CLOCK:
            r.value = machine_clock();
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
            CHECK(service_call(&r) && "known operation");
    }
    CHECK(ll_put(&wire.replies, &r) == 1);
}

// True after an orderly stop, false when the domain ended itself.
static bool run_domain(const char* test, void* shared, ll_u32 service, ll_u16 minor, size_t pages)
{
    name = test;
    for (unsigned i = 0; i < 32; ++i)
        free(d.block[i].memory);
    memset(&d, 0, sizeof(d));
    memset(&wire, 0, sizeof(wire));
    card_power();
    wire.header = (ll_header){.magic = LL_MAGIC, .major = LL_MAJOR, .minor = minor, .size = sizeof(ll_exchange),
                              .target = LL_X86_64, .offered = LL_PCI | service, .required = LL_PCI | service,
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
    ll_main(&wire, shared, heap, pages * LL_PAGE);
    // The driver gave everything back.
    CHECK(!ll_heap_used() && !d.coherent && !d.vectors && !d.master);
    for (unsigned i = 0; i < 6; ++i)
        CHECK(!d.mapped[i]);
    return true;
}

// A driver that is ended in the middle leaves its variables as they are. The next run needs a new process.
static bool alone(bool (*run)(const char* test, void* step, size_t pages), const char* test, void* step,
                  size_t pages)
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
