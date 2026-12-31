// SPDX-License-Identifier: MIT
// Intel 82576EB, copper port 0. PCI identity, reset values and PHY follow QEMU's igb.
// The register and descriptor formats are those of the 82576EB datasheet.
#define DRIVER "igb"
#define KINDS (LL_PCI_MSIX | LL_PCI_MSI | LL_PCI_INTX)
#define VLAN
#define RX_PAD
#define TEST_AUTO_MASK
#define CHECK_INTERRUPTS
#define BAR_BYTES (128 << 10)

static bool auto_mask;

enum
{
    CTRL = 0, STATUS = 8, EECD = 0x10, EERD = 0x14, MDIC = 0x20,
    ICR = 0xc0, ICS = 0xc8, IMS = 0xd0, IMC = 0xd8, IAM = 0xe0,
    RCTL = 0x100, TCTL = 0x400, EEMNGCTL = 0x1010,
    GPIE = 0x1514, EICS = 0x1520, EIMS = 0x1524, EIMC = 0x1528,
    EIAC = 0x152c, EIAM = 0x1530, EICR = 0x1580, EITR = 0x1680,
    IVAR = 0x1700, IVAR_MISC = 0x1740, RXPBS = 0x2404,
    RX = 0x2800, TX = 0x3800, SRRCTL = RX + 12,
    LENGTH = 8, HEAD = 16, TAIL = 24, QUEUE_CONTROL = 40, ENABLE = 1 << 25,
    RAL = 0x5400, RAH = 0x5404, SWSM = 0x5b50,
    TXDW = 1, LSC = 4, RXT0 = 0x80, MSIX_MODE = 0x10, VECTORS = 10,
    ADVANCED_DATA = 0x20300000, EOP = 1 << 24, IFCS = 1 << 25, REPORT = 1 << 27,
};

static struct
{
    ll_u32 reg[BAR_BYTES / 4];
    ll_u16 phy[32], nvm[256];
    ll_u64 next[VECTORS];
    ll_u32 fired, throttles, deferred;
    unsigned resets;
    bool link;
} card;
#define R(offset) card.reg[(offset) / 4]

static void route(ll_u32 entry)
{
    if (entry & 0x80)
    {
        const unsigned vector = entry & 31;
        CHECK(vector < VECTORS);
        R(EICR) |= 1u << vector;
    }
}

static void interrupts(void)
{
    const ll_u32 active = R(ICR) & R(IMS);
    if (!(R(GPIE) & MSIX_MODE))
    {
        d.line = active && d.kind == LL_PCI_INTX;
        if (active && d.kind == LL_PCI_MSI)
            d.pending |= 1;
        return;
    }

    // Queue events already have vector numbers. Link changes go through the ordinary mask first.
    if (active)
        route(R(IVAR_MISC) >> 8);
    const ll_u64 now = machine_clock();
    for (unsigned i = 0; i < VECTORS; ++i)
    {
        const ll_u32 bit = 1u << i;
        if (!(R(EICR) & R(EIMS) & bit))
            continue;
        if (now < card.next[i])
        {
            card.deferred |= bit;
            continue;
        }
        CHECK(d.kind == LL_PCI_MSIX && i < d.vectors);
        d.pending |= bit;
        card.fired |= bit;
        card.next[i] = now + 256 * (R(EITR + 4 * i) & 0x7ffc);
        R(EICR) &= ~(bit & R(EIAC));
        if (auto_mask && (R(GPIE) & (1u << 30)))
            R(EIMS) &= ~(bit & R(EIAM));
    }
}

static void completed(unsigned queue)
{
    const ll_u32 entry = R(IVAR) >> (queue == TX ? 8 : 0);
    if (queue == TX && !(entry & 0x80))
        return;
    R(ICR) |= queue == TX ? TXDW : RXT0;
    if (R(GPIE) & MSIX_MODE)
        route(entry);
    interrupts();
}

static void card_cable(void)
{
    const bool up = machine.cable && !(card.phy[0] & 0x800);
    card.phy[1] = 0x7949 | (up ? 0x24 : 0);
    card.phy[5] = up ? 0x47e0 : 0;
    card.phy[10] = up ? 0x3c00 : 0;
    card.phy[17] = up ? 0xc000 : 0;
    R(STATUS) = 0x80000481 | (up ? 2 : 0);
    if (up != card.link)
    {
        card.link = up;
        R(ICR) |= LSC;
        interrupts();
    }
}

static void reset_card(void)
{
    ++card.resets;
    memset(card.reg, 0, sizeof(card.reg));
    memset(card.next, 0, sizeof(card.next));
    d.line = false;
    R(CTRL) = 0x100209;
    R(EECD) = 0x1110;
    R(EEMNGCTL) = 0x80000000;
    R(TCTL) = 0xa40400f8;
    R(RXPBS) = 64;
    R(RX + QUEUE_CONTROL) = ENABLE | 0x10000;
    R(TX + QUEUE_CONTROL) = ENABLE;
    memcpy(&R(RAL), mac, 6);
    R(RAH) |= 1u << 31;
    card_cable();
}

static void card_power(void)
{
    memset(&card, 0, sizeof(card));
    // Only identification and configuration words for this port, with a valid NVM checksum.
    memcpy(card.nvm, mac, 6);
    card.nvm[0x0b] = card.nvm[0x0d] = 0x10c9;
    card.nvm[0x0c] = 0x8086;
    card.nvm[0x0f] = 0x70c3;
    card.nvm[0x3f] = 0xbaba;
    for (unsigned i = 0; i < 0x3f; ++i)
        card.nvm[0x3f] -= card.nvm[i];
    card.phy[0] = 0x1140;
    card.phy[2] = 0x02a8;
    card.phy[3] = 0x0391;
    card.phy[4] = 0x0de1;
    card.phy[9] = 0x0f00;
    card.phy[15] = 0x3000;
    card.phy[16] = 0x0120;
    reset_card();
}

static unsigned card_resets(void)
{
    return card.resets;
}

static ll_u64 address(const ll_u32* pair)
{
    return pair[0] | (ll_u64)pair[1] << 32;
}

// The tail is the first descriptor the card must leave alone.
static ll_u32* descriptor(unsigned queue)
{
    if (!(R(queue + QUEUE_CONTROL) & ENABLE) || R(queue + HEAD) == R(queue + TAIL))
        return NULL;
    const unsigned count = R(queue + LENGTH) / 16;
    const ll_u64 base = address(&R(queue));
    CHECK(!(base & 15) && !(count & 7) && R(queue + HEAD) < count && R(queue + TAIL) < count);
    return dma(base + 16 * R(queue + HEAD), 16);
}

static void advance(unsigned queue)
{
    R(queue + HEAD) = (R(queue + HEAD) + 1) % (R(queue + LENGTH) / 16);
}

static void card_transmit(void)
{
    ll_u32* item;
    bool written = false;
    // A throttled vector can become due even if there is no new work.
    interrupts();
    if (machine.stuck || !card.link || !(R(TCTL) & 2))
        return;
    while ((item = descriptor(TX)))
    {
        // The native side sends linear frames without checksum or segmentation requests.
        const ll_u32 command = item[2];
        const unsigned length = command & 0xffff;
        CHECK((command & 0xfff00000) == (ADVANCED_DATA | EOP | IFCS | REPORT));
        CHECK(item[3] == length << 14 && length >= 14 && length <= 1514 && got_count < 64);
        Frame* frame = &got[got_count++];
        frame->length = length;
        memcpy(frame->data, dma(address(item), length), length);
        item[3] |= 1;
        written = true;
        advance(TX);
    }
    if (written)
        completed(TX);
}

static void card_receive(void)
{
    ll_u32* item;
    unsigned done = 0;
    if (!card.link || !(R(RCTL) & 2))
        return;
    while (done < give_count && (item = descriptor(RX)))
    {
        const Frame* frame = &give[done++];
        const bool tagged = frame->vlan >= 0;
        CHECK(!tagged || (R(CTRL) & (1u << 30)));
        CHECK((R(SRRCTL) & 0x0e000000) == 0x02000000 && (R(RCTL) & (1 << 26)));
        CHECK(frame->length <= (R(SRRCTL) & 127) * 1024);
        memcpy(dma(address(item), frame->length), frame->data, frame->length);
        // Advanced one-buffer write-back replaces both addresses. Publish length last.
        item[0] = item[1] = 0;
        item[2] = 3 | (tagged ? 8 : 0);
        item[3] = frame->length | (tagged ? (ll_u32)frame->vlan << 16 : 0);
        advance(RX);
    }
    if (done)
    {
        give_count -= done;
        memmove(give, give + done, give_count * sizeof(*give));
        completed(RX);
    }
}

static ll_u32 card_config(ll_u32 offset)
{
    switch (offset & ~3u)
    {
        case 0: return 0x10c98086;
        case 4: return 0x00100006;
        case 8: return 0x02000001;
        case 0x2c: return 0x11001af4;
        case 0x34: return 0x40;
        case 0x40: return 0x225001;
        case 0x50: return 0x01807005;
        case 0x70: return 0x0009a011;
        case 0x74: return 3;
        case 0x78: return 0x2003;
        case 0xa0: return 0x00920010;
        case 0xb0: return 0x00110000;
        default: return 0;
    }
}

static size_t card_bar(unsigned index)
{
    return index < 2 ? BAR_BYTES : index == 3 ? 16384 : 0;
}

static ll_u64 card_get(unsigned bar, size_t offset, unsigned width)
{
    CHECK(!bar && width == 4 && !(offset & 3));
    ll_u32 value = R(offset);
    switch (offset)
    {
        case STATUS:
            if (!(R(CTRL) & 4))
                value |= 1 << 19;
            break;
        case SWSM:
            R(SWSM) |= 1;
            break;
        case ICR:
            if (value & R(IMS))
            {
                value |= 1u << 31;
                R(IMS) &= ~R(IAM);
            }
            R(ICR) = 0;
            interrupts();
            break;
        case EICR:
            R(EICR) = 0;
            break;
    }
    return value;
}

static void card_put(unsigned bar, size_t offset, ll_u64 data, unsigned width)
{
    CHECK(!bar && width == 4 && !(offset & 3));
    const ll_u32 value = (ll_u32)data;
    switch (offset)
    {
        case CTRL:
            if (value & (1 << 26))
                reset_card();
            else
                R(CTRL) = value & 0x7fffffff;
            return;
        case STATUS:
            return;
        case EERD:
            CHECK((value >> 2) < 256);
            R(EERD) = value & 1 ? (ll_u32)card.nvm[value >> 2] << 16 | 2 : value;
            return;
        case MDIC:
        {
            const unsigned reg = value >> 16 & 31;
            CHECK((value >> 21 & 31) == 1);
            R(MDIC) = value | (1 << 28);
            if (value & (1 << 27))
                R(MDIC) = (R(MDIC) & 0xffff0000) | card.phy[reg];
            else
            {
                CHECK(value & (1 << 26));
                card.phy[reg] = (ll_u16)value;
                if (!reg)
                {
                    card.phy[0] &= ~0x8200;
                    card_cable();
                }
            }
            return;
        }
        case ICR: R(ICR) &= ~value; break;
        case ICS: R(ICR) |= value; break;
        case IMS: R(IMS) |= value; break;
        case IMC: R(IMS) &= ~value; break;
        // QEMU 8.2 accumulates inverted EIAM writes and leaves EIMS set on delivery.
        // A second pass uses the chip's automatic masking to exercise rearming.
        case EIAM:
            R(EIAM) = auto_mask ? value : R(EIAM) | ~value;
            return;
        case EIAC:
            if (R(GPIE) & MSIX_MODE)
                R(EIAC) = auto_mask ? value : R(EIAC) | (value & 0x1ffffff);
            return;
        case EICR: R(EICR) &= ~value; break;
        case EICS: R(EICR) |= value; break;
        case EIMS: R(EIMS) |= value; break;
        case EIMC: R(EIMS) &= ~value; break;
        default:
            if (offset >= EITR && offset < EITR + 4 * VECTORS)
            {
                const unsigned vector = (offset - EITR) / 4;
                R(offset) = value & 0x7fffffff;
                if (!(value >> 31))
                    card.next[vector] = 0;
                if (value & 0x7ffc)
                    card.throttles |= 1u << vector;
                return;
            }
            R(offset) = value;
            if (offset == TX + TAIL)
                card_transmit();
            return;
    }
    interrupts();
}

// Check routing before the driver resets the card on close.
static void check_interrupts(void)
{
    if (want.refused & LL_PCI_MSIX)
    {
        CHECK(d.kind == (want.refused & LL_PCI_MSI ? LL_PCI_INTX : LL_PCI_MSI));
        return;
    }
    CHECK(d.kind == LL_PCI_MSIX && d.vectors == 3);
    CHECK((R(IVAR_MISC) & 0xff00) == 0x8000 && (R(IVAR) & 0xffff) == 0x8281);
    CHECK((R(EIAC) & 7) == 7);
    if (auto_mask)
        CHECK((R(EIAM) & 7) == 7);
    if (down)
        CHECK(card.fired & 1);
    else
        CHECK((card.fired & 6) == 6 && card.throttles == 6 && card.deferred);
}
