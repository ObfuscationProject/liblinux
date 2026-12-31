// SPDX-License-Identifier: MIT
// An 82574L as its public datasheet describes it.
#define DRIVER "e1000e"
#define VLAN
#define KINDS (LL_PCI_MSIX | LL_PCI_MSI | LL_PCI_INTX)
#define BAR_BYTES (128 << 10)

static struct
{
    ll_u32 reg[BAR_BYTES / 4];
    ll_u16 phy[32];
    ll_u32 icr, ims;
    bool link;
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
    const bool link = machine.cable && !(card.phy[0] & 0x0800);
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

static void card_transmit(void)
{
    if (machine.stuck || !card.link || !(R(TCTL) & 2))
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

static void card_receive(void)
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
                card_transmit();
    }
}

// The configuration space as the kernel lets the domain see it: an endpoint with its PCI Express capability.
static ll_u32 card_config(ll_u32 offset)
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

static size_t card_bar(unsigned index)
{
    return index ? 0 : BAR_BYTES;
}

static ll_u64 card_get(unsigned bar, size_t offset, unsigned width)
{
    CHECK(!bar && width == 4 && !(offset & 3));
    return card_read((ll_u32)offset);
}

static void card_put(unsigned bar, size_t offset, ll_u64 value, unsigned width)
{
    CHECK(!bar && width == 4 && !(offset & 3));
    card_write((ll_u32)offset, (ll_u32)value);
}

static void card_cable(void)
{
    show_link(false);
}

static unsigned card_resets(void)
{
    return card.resets;
}

static void card_power(void)
{
    memset(&card, 0, sizeof(card));
    card.phy[0] = 0x1140;
    card.phy[2] = 0x0141;
    card.phy[3] = 0x0cb1;
    card.phy[15] = 0x3000;
    reset_card();
    card.resets = 0;
}
