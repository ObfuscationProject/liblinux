// SPDX-License-Identifier: MIT
// The modern PCI registers and split queues of a virtio device, from the Virtio 1.2 specification. The
// card that includes this file defines VIRTIO_DEVICE, VIRTIO_CLASS, OFFERED, WANTED (the features that the
// driver must choose), QUEUES and SPECIFIC_BYTES, and has device_reset, device_get and device_put for its
// own configuration.
#define KINDS (LL_PCI_MSIX | LL_PCI_INTX)

enum
{
    COMMON = 0,
    ISR = 0x1000,
    SPECIFIC = 0x2000,
    NOTIFY = 0x3000,
    BAR_BYTES = 0x4000,
    STEP = 4,
    NONE = 0xffff,
};

static struct
{
    ll_u64 chosen;
    ll_u32 offered_word, chosen_word;
    ll_u16 vector, selected;
    ll_u8 status, generation, isr;
    struct
    {
        ll_u64 address[3];
        ll_u16 size, vector, enabled, seen;
        bool kicked;
    } queue[QUEUES];
} card;

static void device_reset(void);
static ll_u64 device_get(size_t offset, unsigned width);
static void device_put(size_t offset, ll_u64 value, unsigned width);

static void card_interrupt(ll_u16 vector, ll_u8 reason)
{
    if (d.kind == LL_PCI_MSIX)
    {
        if (vector != NONE)
            d.pending |= 1u << vector;
        return;
    }
    card.isr |= reason;
    d.line = true;
}

// The device changed its own configuration.
static void card_changed(void)
{
    ++card.generation;
    if (card.status & 4)
        card_interrupt(card.vector, 2);
}

static void card_reset(void)
{
    memset(&card, 0, sizeof(card));
    card.vector = NONE;
    for (unsigned i = 0; i < QUEUES; ++i)
    {
        card.queue[i].size = 256;
        card.queue[i].vector = NONE;
    }
    d.line = false;
    device_reset();
}

static ll_u64 common_get(size_t offset, unsigned width)
{
    const unsigned at = card.selected;
    CHECK(at < QUEUES);
    switch (offset)
    {
        case 4:
            CHECK(width == 4 && card.offered_word < 2);
            return (ll_u32)((OFFERED) >> (32 * card.offered_word));
        case 16:
            CHECK(width == 2);
            return card.vector;
        case 18:
            return QUEUES + 1;
        case 20:
            CHECK(width == 1);
            return card.status;
        case 21:
            CHECK(width == 1);
            return card.generation;
        case 24:
            CHECK(width == 2);
            return card.queue[at].size;
        case 26:
            return card.queue[at].vector;
        case 28:
            return card.queue[at].enabled;
        case 30:
            return at + 1;
        default:
            CHECK(!"a register that the driver reads");
            return 0;
    }
}

static void common_put(size_t offset, ll_u64 value, unsigned width)
{
    const unsigned at = card.selected;
    CHECK(offset == 20 || card.status & 2 || !value);
    switch (offset)
    {
        case 0:
            card.offered_word = (ll_u32)value;
            return;
        case 8:
            card.chosen_word = (ll_u32)value;
            return;
        case 12:
            CHECK(width == 4 && card.chosen_word < 2 && !(card.status & 8));
            card.chosen |= value << (32 * card.chosen_word);
            return;
        case 16:
            CHECK(value < d.vectors);
            card.vector = (ll_u16)value;
            return;
        case 20:
            CHECK(width == 1);
            if (!value)
            {
                card_reset();
                return;
            }
            CHECK((value & card.status) == card.status);
            CHECK(!(value & 8) || card.chosen == (WANTED));
            CHECK(!(value & 4) || value & 8);
            for (unsigned i = 0; i < QUEUES; ++i)
                CHECK(!(value & 4) || card.queue[i].enabled);
            card.status = (ll_u8)value;
            return;
        case 22:
            CHECK(value < QUEUES);
            card.selected = (ll_u16)value;
            return;
        case 24:
            CHECK(value && value <= card.queue[at].size && !(value & (value - 1)) && !card.queue[at].enabled);
            card.queue[at].size = (ll_u16)value;
            return;
        case 26:
            CHECK(value < d.vectors);
            card.queue[at].vector = (ll_u16)value;
            return;
        case 28:
            CHECK(value == 1 && card.status & 8 && !(card.status & 4));
            for (unsigned i = 0; i < 3; ++i)
                CHECK(card.queue[at].address[i] && !(card.queue[at].address[i] & (i == 0 ? 15 : i == 1 ? 1 : 3)));
            card.queue[at].enabled = 1;
            return;
        default:
            CHECK(width == 4 && offset >= 32 && offset < 56 && !card.queue[at].enabled);
            card.queue[at].address[(offset - 32) / 8] |= value << (offset & 4 ? 32 : 0);
    }
}

static ll_u64 card_get(unsigned bar, size_t offset, unsigned width)
{
    CHECK(bar == 4);
    if (offset < COMMON + 56)
        return common_get(offset, width);
    if (offset == ISR)
    {
        CHECK(width == 1);
        const ll_u64 value = card.isr;
        card.isr = 0;
        d.line = false;
        return value;
    }
    CHECK(offset >= SPECIFIC && offset + width <= SPECIFIC + SPECIFIC_BYTES);
    return device_get(offset - SPECIFIC, width);
}

static void card_put(unsigned bar, size_t offset, ll_u64 value, unsigned width)
{
    CHECK(bar == 4);
    if (offset < COMMON + 56)
    {
        common_put(offset, value, width);
        return;
    }
    if (offset >= SPECIFIC && offset + width <= SPECIFIC + SPECIFIC_BYTES)
    {
        device_put(offset - SPECIFIC, value, width);
        return;
    }
    CHECK(width == 2 && value < QUEUES && offset == NOTIFY + (value + 1) * STEP && card.status & 4);
    card.queue[value].kicked = true;
}

static size_t card_bar(unsigned index)
{
    // The second one has the vectors, which the kernel keeps.
    return index == 4 ? BAR_BYTES : index == 1 ? 4096 : 0;
}

static ll_u32 card_config(ll_u32 offset)
{
    // Vendor capabilities at 0x40 and every 0x14 bytes: kind, next, BAR, offset, length. Another kind comes first.
    const ll_u32 kind[6] = {5, 1, 3, 4, 2, 1}, where[6] = {0, COMMON, ISR, SPECIFIC, NOTIFY, 0x3f00},
                 length[6] = {0, 56, 1, SPECIFIC_BYTES, 0x1000 - 0x100, 56};
    offset &= ~3u;
    switch (offset)
    {
        case 0:
            return 0x1af4 | (0x1040u + VIRTIO_DEVICE) << 16;
        case 4:
            return 0x00100006;
        case 8:
            return (ll_u32)VIRTIO_CLASS << 8 | 1;
        case 0x2c:
            return 0x11001af4;
        case 0x34:
            return 0x40;
    }
    if (offset < 0x40 || offset >= 0x40 + 6 * 0x14)
        return 0;
    const unsigned i = (offset - 0x40) / 0x14;
    switch ((offset - 0x40) % 0x14)
    {
        case 0:
            return 9 | (i < 5 ? 0x40 + (i + 1) * 0x14 : 0) << 8 | 0x10u << 16 | kind[i] << 24;
        case 4:
            return 4;
        case 8:
            return where[i];
        case 12:
            return length[i];
        default:
            return kind[i] == 2 ? STEP : 0;
    }
}

static void card_power(void)
{
    card_reset();
}

typedef struct Piece
{
    ll_u64 address;
    ll_u32 length;
    ll_u16 flags, next;
} Piece;

// A chain that the driver offered: what the device reads comes before what it writes.
typedef struct Chain
{
    unsigned head, count, readable, in, out;
    struct
    {
        ll_u8* data;
        unsigned length;
    } piece[256];
} Chain;

static bool chain_take(unsigned index, Chain* chain)
{
    const unsigned size = card.queue[index].size;
    ll_u64* const address = card.queue[index].address;
    if (!(card.status & 4) || !card.queue[index].enabled || !d.master)
        return false;
    const ll_u16* available = dma(address[1], 6 + 2 * size);
    if (available[1] == card.queue[index].seen)
        return false;
    CHECK((ll_u16)(available[1] - card.queue[index].seen) <= size);
    const Piece* table = dma(address[0], 16 * size);
    memset(chain, 0, offsetof(Chain, piece));
    chain->head = available[2 + card.queue[index].seen++ % size];
    for (unsigned at = chain->head;; at = table[at].next)
    {
        CHECK(at < size && chain->count < size && table[at].length && !(table[at].flags & 4));
        const bool writes = table[at].flags >> 1 & 1;
        CHECK(writes || chain->readable == chain->count);
        chain->piece[chain->count].data = dma(table[at].address, table[at].length);
        chain->piece[chain->count++].length = table[at].length;
        chain->readable += !writes;
        *(writes ? &chain->in : &chain->out) += table[at].length;
        if (!(table[at].flags & 1))
            return true;
    }
}

// Copies out of the first part, or into the second. The number of bytes that there was room for.
static unsigned chain_copy(const Chain* chain, bool in, unsigned from, void* bytes, unsigned length)
{
    unsigned at = 0, done = 0;
    for (unsigned i = in ? chain->readable : 0; i < (in ? chain->count : chain->readable); ++i)
    {
        const unsigned piece = chain->piece[i].length, skip = from > at ? from - at : 0;
        if (skip < piece && done < length)
        {
            const unsigned part = piece - skip < length - done ? piece - skip : length - done;
            if (in)
                memcpy(chain->piece[i].data + skip, (ll_u8*)bytes + done, part);
            else
                memcpy((ll_u8*)bytes + done, chain->piece[i].data + skip, part);
            done += part;
        }
        at += piece;
    }
    return done;
}

static void chain_give(unsigned index, const Chain* chain, unsigned written)
{
    const unsigned size = card.queue[index].size;
    ll_u32* used = dma(card.queue[index].address[2], 4 + 8 * size);
    const ll_u16* available = dma(card.queue[index].address[1], 6 + 2 * size);
    const ll_u16 next = (ll_u16)(used[0] >> 16);
    CHECK(written <= chain->in);
    used[1 + 2 * (next % size)] = chain->head;
    used[2 + 2 * (next % size)] = written;
    used[0] = (ll_u32)(ll_u16)(next + 1) << 16;
    if (!(available[0] & 1))
        card_interrupt(card.queue[index].vector, 1);
}
