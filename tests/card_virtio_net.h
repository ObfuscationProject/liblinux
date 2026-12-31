// SPDX-License-Identifier: MIT
// A virtio network device behind modern PCI registers, from the Virtio 1.2 specification.
#define DRIVER "virtio_net_pci"
#define KINDS (LL_PCI_MSIX | LL_PCI_INTX)
// The driver only counts a queue that does not move.
#define NO_WATCHDOG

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
    ll_u64 offered, chosen;
    ll_u32 offered_word, chosen_word;
    ll_u16 vector, selected;
    ll_u8 status, generation, isr;
    bool link;
    struct
    {
        ll_u64 address[3];
        ll_u16 size, vector, enabled, seen;
        bool kicked;
    } queue[2];
} card;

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

static void card_reset(void)
{
    memset(&card, 0, sizeof(card));
    card.vector = NONE;
    card.link = machine.cable;
    // The offloads and the control queue are there and must not be chosen.
    card.offered = 1ull << 32 | 1u << 0 | 1u << 1 | 1u << 5 | 1u << 11 | 1u << 15 | 1u << 16 | 1u << 17 | 1ull << 29;
    for (unsigned i = 0; i < 2; ++i)
    {
        card.queue[i].size = 256;
        card.queue[i].vector = NONE;
    }
    d.line = false;
}

static ll_u64 common_get(size_t offset, unsigned width)
{
    const unsigned at = card.selected;
    CHECK(at < 2);
    switch (offset)
    {
        case 4:
            CHECK(width == 4 && card.offered_word < 2);
            return (ll_u32)(card.offered >> (32 * card.offered_word));
        case 16:
            CHECK(width == 2);
            return card.vector;
        case 18:
            return 3;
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
            // Exactly the version, the address and the link state.
            CHECK(!(value & 8) || card.chosen == (1ull << 32 | 1u << 5 | 1u << 16));
            CHECK(!(value & 4) || (value & 8 && card.queue[0].enabled && card.queue[1].enabled));
            card.status = (ll_u8)value;
            return;
        case 22:
            CHECK(value < 2);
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
    ll_u64 value = 0;
    CHECK(bar == 4);
    if (offset < COMMON + 56)
        return common_get(offset, width);
    if (offset == ISR)
    {
        CHECK(width == 1);
        value = card.isr;
        card.isr = 0;
        d.line = false;
        return value;
    }
    CHECK(offset >= SPECIFIC && offset + width <= SPECIFIC + 12);
    ll_u8 fields[12] = {0};
    memcpy(fields, mac, 6);
    fields[6] = card.link;
    memcpy(&value, fields + offset - SPECIFIC, width);
    return value;
}

static void card_put(unsigned bar, size_t offset, ll_u64 value, unsigned width)
{
    CHECK(bar == 4);
    if (offset < COMMON + 56)
    {
        common_put(offset, value, width);
        return;
    }
    CHECK(width == 2 && value < 2 && offset == NOTIFY + (value + 1) * STEP && card.status & 4);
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
                 length[6] = {0, 56, 1, 12, 0x1000, 56};
    offset &= ~3u;
    switch (offset)
    {
        case 0:
            return 0x10411af4;
        case 4:
            return 0x00100006;
        case 8:
            return 0x02000001;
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

typedef struct Piece
{
    ll_u64 address;
    ll_u32 length;
    ll_u16 flags, next;
} Piece;

// The next chain that the driver offers, or none. Its pieces are copied in or out of the frame with its header.
static bool chain(unsigned index, ll_u8* bytes, unsigned* length)
{
    const unsigned size = card.queue[index].size;
    ll_u64* const address = card.queue[index].address;
    if (!(card.status & 4) || !card.queue[index].enabled || !d.master)
        return false;
    const ll_u16* available = dma(address[1], 6 + 2 * size);
    if (available[1] == card.queue[index].seen)
        return false;
    CHECK((ll_u16)(available[1] - card.queue[index].seen) <= size);
    const unsigned head = available[2 + card.queue[index].seen++ % size];
    const Piece* table = dma(address[0], 16 * size);
    unsigned at = head, done = 0, pieces = 0;
    for (;;)
    {
        CHECK(at < size && ++pieces <= size && table[at].length && !(table[at].flags & 4));
        CHECK((table[at].flags >> 1 & 1) == !index);
        void* data = dma(table[at].address, table[at].length);
        if (index)
        {
            CHECK(done + table[at].length <= 12 + 1522);
            memcpy(bytes + done, data, table[at].length);
            done += table[at].length;
        }
        else
        {
            const unsigned part = *length - done < table[at].length ? *length - done : table[at].length;
            memcpy(data, bytes + done, part);
            done += part;
        }
        if (!(table[at].flags & 1))
            break;
        at = table[at].next;
    }
    CHECK(index || done == *length);
    ll_u32* used = dma(address[2], 4 + 8 * size);
    const ll_u16 next = (ll_u16)(used[0] >> 16);
    used[1 + 2 * (next % size)] = head;
    used[2 + 2 * (next % size)] = index ? 0 : done;
    used[0] = (ll_u32)(ll_u16)(next + 1) << 16;
    *length = done;
    if (!(available[0] & 1))
        card_interrupt(card.queue[index].vector, 1);
    return true;
}

static void card_transmit(void)
{
    ll_u8 bytes[12 + 1522];
    unsigned length = 0;
    if (!card.queue[1].kicked)
        return;
    card.queue[1].kicked = false;
    while (chain(1, bytes, &length))
    {
        for (unsigned i = 0; i < 12; ++i)
            CHECK(!bytes[i]);
        CHECK(length >= 12 + 14 && length <= 12 + 1514 && got_count < 64);
        if (!card.link)
            continue;
        got[got_count].length = length - 12;
        memcpy(got[got_count++].data, bytes + 12, length - 12);
    }
}

static void card_receive(void)
{
    ll_u8 bytes[12 + 1522] = {0};
    unsigned done = 0;
    while (card.link && done < give_count)
    {
        unsigned length = 12 + give[done].length;
        memcpy(bytes + 12, give[done].data, give[done].length);
        bytes[10] = 1; // one buffer
        if (!chain(0, bytes, &length))
            break;
        ++done;
    }
    memmove(give, give + done, (give_count - done) * sizeof(*give));
    give_count -= done;
}

static void card_cable(void)
{
    if (card.link == machine.cable)
        return;
    card.link = machine.cable;
    ++card.generation;
    if (card.status & 4)
        card_interrupt(card.vector, 2);
}

static void card_power(void)
{
    card_reset();
}
