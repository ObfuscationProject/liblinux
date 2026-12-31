// SPDX-License-Identifier: MIT
// Runs an unmodified driver of a PCI network card on the runtime in a process. This file plays the native
// side of the supervisor and the peer at the other end of the cable.
#include "machine.h"

static ll_net net;
static const ll_u8 mac[6] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};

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

// Where a test is, and what it wants at the start.
static struct
{
    Step* step;
    ll_u64 finished;
    unsigned waits;
    bool attached;
} s;
static bool down; // no cable

// The cable as the tests move it, and a card that takes no more frames.
static struct
{
    bool cable, stuck;
} machine;

ll_net_buffer* ll_host_dma(ll_u32 page)
{
    (void)page;
    abort();
}

static void* service_dma(ll_u64 address, size_t size)
{
    (void)address, (void)size;
    return NULL;
}

// The card also has card_transmit, card_receive, card_cable (after a change) and, with a watchdog,
// card_resets. It fills got and empties give.
#include CARD
static const ll_u32 card_kinds = KINDS;

static int service_turn(const ll_message* wait)
{
    CHECK(wait->value >= s.finished && net.tx.head == net.tx.tail);
    s.finished = wait->value;
    s.attached |= net.link.generation == GENERATION;
    // Frames move only once the driver has said that it is there.
    const int more = s.attached && !d.told ? s.step(s.waits++) : ++d.idle < 10000;
    CHECK(d.idle < 10000);
    card_transmit();
    card_receive();
    return more;
}

static bool service_event(ll_message* event)
{
    if (net.tx.head == net.tx.tail || !s.attached)
        return false;
    event->operation = LL_NET_WAKE;
    return true;
}

static bool service_call(ll_message* r)
{
    (void)r;
    return false;
}

static bool run(const char* test, void* step, size_t pages)
{
    memset(&s, 0, sizeof(s));
    s.step = (Step*)step;
    memset(&net, 0, sizeof(net));
    machine.cable = !down;
    machine.stuck = false;
    got_count = give_count = 0;
    return run_domain(test, &net, LL_ETHERNET, LL_PCI_MINOR, pages);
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
#ifdef RX_PAD
    if (length < 60)
    {
        memset(expected + length, 0, 60 - length);
        length = 60;
    }
#endif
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
    {
#ifdef CHECK_INTERRUPTS
        check_interrupts();
#endif
        return sent != arrived || taken != offered || s.finished != sent;
    }
    const unsigned busy = sent - (unsigned)s.finished;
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
            {
#ifdef CHECK_INTERRUPTS
                check_interrupts();
#endif
                return 0;
            }
            // These are lost, and the native side gets their credit back.
            machine.cable = false;
            card_cable();
            for (unsigned i = 0; i < 6; ++i)
                native_sends(100, i);
            since = 1; // the one that got through
            break;
        case 3:
            if (!link_is(false) || s.finished != since + 6)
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
            if (!net.link.up || s.finished < 8)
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
        return s.finished != begun;
    for (; begun - s.finished < 8; ++begun)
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
#ifdef TEST_AUTO_MASK
    auto_mask = true;
    test_traffic("traffic with MSI-X automatic masking", 0);
    auto_mask = false;
#endif
    if ((KINDS)&LL_PCI_MSI)
        test_traffic("traffic with MSI", LL_PCI_MSIX);
    test_traffic("traffic with a line", LL_PCI_MSIX | LL_PCI_MSI);
    down = true;
    CHECK(run("cable", cable, 1024));
    down = false;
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
        refused += !alone(run, "little memory", both_ways, pages);
    CHECK(refused > 0 && refused < 15);
    printf("liblinux scope=hosted driver=" DRIVER " traffic=pass kinds=%u cable=pass flood=pass backlog=pass stop=pass "
           "memory=pass\n", (unsigned)(KINDS));
    return 0;
}
