// SPDX-License-Identifier: MIT
// A virtio network device, from the Virtio 1.2 specification.
#define DRIVER "virtio_net_pci"
// The driver only counts a queue that does not move.
#define NO_WATCHDOG
#define VIRTIO_DEVICE 1u
#define VIRTIO_CLASS 0x020000
// The offloads and the control queue are there and must not be chosen.
#define OFFERED \
    (1ull << 32 | 1u << 0 | 1u << 1 | 1u << 5 | 1u << 11 | 1u << 15 | 1u << 16 | 1u << 17 | 1ull << 29)
// Exactly the version, the address and the link state.
#define WANTED (1ull << 32 | 1u << 5 | 1u << 16)
#define QUEUES 2
#define SPECIFIC_BYTES 12
#include "card_virtio.h"

static bool link_up;

static void device_reset(void)
{
    link_up = machine.cable;
}

static ll_u64 device_get(size_t offset, unsigned width)
{
    ll_u8 fields[SPECIFIC_BYTES] = {0};
    ll_u64 value = 0;
    memcpy(fields, mac, 6);
    fields[6] = link_up;
    memcpy(&value, fields + offset, width);
    return value;
}

static void device_put(size_t offset, ll_u64 value, unsigned width)
{
    (void)offset, (void)value, (void)width;
    CHECK(!"a field that the driver may write");
}

static void card_transmit(void)
{
    ll_u8 bytes[12 + 1522];
    Chain chain;
    if (!card.queue[1].kicked)
        return;
    card.queue[1].kicked = false;
    while (chain_take(1, &chain))
    {
        CHECK(!chain.in && chain.out >= 12 + 14 && chain.out <= 12 + 1514 && got_count < 64);
        chain_copy(&chain, false, 0, bytes, chain.out);
        for (unsigned i = 0; i < 12; ++i)
            CHECK(!bytes[i]);
        chain_give(1, &chain, 0);
        if (!link_up)
            continue;
        got[got_count].length = chain.out - 12;
        memcpy(got[got_count++].data, bytes + 12, chain.out - 12);
    }
}

static void card_receive(void)
{
    ll_u8 bytes[12 + 1522] = {0};
    unsigned done = 0;
    Chain chain;
    while (link_up && done < give_count && chain_take(0, &chain))
    {
        const unsigned length = 12 + give[done].length;
        memcpy(bytes + 12, give[done].data, give[done].length);
        bytes[10] = 1; // one buffer
        CHECK(!chain.out && chain_copy(&chain, true, 0, bytes, length) == length);
        chain_give(0, &chain, length);
        ++done;
    }
    memmove(give, give + done, (give_count - done) * sizeof(*give));
    give_count -= done;
}

static void card_cable(void)
{
    if (link_up == machine.cable)
        return;
    link_up = machine.cable;
    card_changed();
}
