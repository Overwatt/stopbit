/* tests/test_poll.c — poll: the only two requests, the schedule, replies, online/offline. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "poll.h"

static const uint8_t COILS[5] = {0x01, 0x00, 0x00, 0x00, 0x58};
static const uint8_t REGS[5]  = {0x03, 0x00, 0x07, 0x00, 0x3B};

static struct { int n; uint8_t unit[64]; uint8_t pdu[64][8]; uint16_t len[64]; uint32_t tag[64]; bool refuse; long total; } F;
static uint8_t configured_unit = 1;

/* Every request poll ever makes is checked here: one of the two reads, to the configured unit. */
static bool f_send(void *ctx, uint8_t unit, const uint8_t *pdu, uint16_t len, uint32_t tag)
{
    (void)ctx;
    assert(len == 5 && (!memcmp(pdu, COILS, 5) || !memcmp(pdu, REGS, 5)));
    assert(unit == configured_unit && unit >= 1 && unit <= 247 && tag != 0);
    F.total++;
    if (F.refuse) return false;
    int i = F.n++ % 64;
    F.unit[i] = unit; memcpy(F.pdu[i], pdu, len); F.len[i] = len; F.tag[i] = tag;
    return true;
}
static uint32_t last_tag(void) { return F.tag[(F.n - 1) % 64]; }
static const uint8_t *last_pdu(void) { return F.pdu[(F.n - 1) % 64]; }

static uint8_t coils_reply[13] = {0x01, 11, 0x81};
static uint8_t regs_reply[120] = {0x03, 118};

static poll_t p;
static uint32_t now = 0xFFFFF000u;            /* wraps during the tests */

static void start(uint8_t unit, uint16_t secs)
{
    memset(&F, 0, sizeof F);
    poll_init(&p, f_send, NULL);
    configured_unit = unit;
    poll_configure(&p, true, unit, secs);
}

/* One good poll: tick, coils reply, tick, registers reply. */
static void good_poll(void)
{
    int n0 = F.n;
    poll_tick(&p, now);
    assert(F.n == n0 + 1 && !memcmp(last_pdu(), COILS, 5));
    poll_reply(&p, last_tag(), 0, coils_reply, sizeof coils_reply, now + 50);
    assert(F.n == n0 + 1);                                    /* nothing sent from inside the reply */
    poll_tick(&p, now + 51);
    assert(F.n == n0 + 2 && !memcmp(last_pdu(), REGS, 5));
    poll_reply(&p, last_tag(), 0, regs_reply, sizeof regs_reply, now + 120);
}

static void failed_poll(int how)
{
    int n0 = F.n;
    poll_tick(&p, now);
    assert(F.n == n0 + 1);
    static const uint8_t ex[2] = {0x81, 0x02}, wrong[13] = {0x02, 11};
    if (how == 0) poll_reply(&p, last_tag(), -1, NULL, 0, now + 1000);          /* timeout */
    else if (how == 1) poll_reply(&p, last_tag(), 0, ex, sizeof ex, now + 30);  /* exception */
    else if (how == 2) poll_reply(&p, last_tag(), 0, wrong, sizeof wrong, now + 30);   /* wrong function */
    else {                                                                      /* bad register count */
        poll_reply(&p, last_tag(), 0, coils_reply, sizeof coils_reply, now + 30);
        poll_tick(&p, now + 31);
        poll_reply(&p, last_tag(), 0, regs_reply, 100, now + 90);
    }
}

static void test_off(void)
{
    memset(&F, 0, sizeof F);
    poll_init(&p, f_send, NULL);
    for (int i = 0; i < 200; i++) poll_tick(&p, now + (uint32_t)i * 1000);    /* never configured on */
    poll_configure(&p, false, 1, 5);
    for (int i = 0; i < 200; i++) poll_tick(&p, now + (uint32_t)i * 1000);
    assert(F.total == 0);
}

static void test_schedule(void)
{
    start(1, 5);
    for (int i = 0; i < 59; i++) regs_reply[2 + 2 * i] = 0, regs_reply[3 + 2 * i] = (uint8_t)i;
    good_poll();
    assert(p.have && p.online && p.seq == 1 && p.fails == 0 && p.snap.coils[0] == 0x81 && p.snap.regs[5] == 5);
    assert(F.unit[0] == 1 && F.unit[1] == 1);
    poll_tick(&p, now + 4999);
    assert(F.n == 2);                                        /* not before the period */
    now += 5000;
    good_poll();
    assert(p.seq == 2 && F.n == 4);
    /* a refused send is tried again at the next tick, and the period counts from when it went */
    now += 5000;
    F.refuse = true; poll_tick(&p, now); assert(F.n == 4);
    F.refuse = false; now += 7; good_poll(); assert(p.seq == 3);
    poll_tick(&p, now + 4999); assert(F.n == 6);
    /* the registers' send refused: tried again */
    now += 5000;
    poll_tick(&p, now);
    poll_reply(&p, last_tag(), 0, coils_reply, sizeof coils_reply, now + 10);
    F.refuse = true; poll_tick(&p, now + 11); assert(F.n == 7);
    F.refuse = false; poll_tick(&p, now + 12); assert(F.n == 8 && !memcmp(last_pdu(), REGS, 5));
    poll_reply(&p, last_tag(), 0, regs_reply, sizeof regs_reply, now + 80);
    assert(p.seq == 4 && p.online);
}

static void test_offline(void)
{
    start(1, 5);
    good_poll();
    assert(p.online);
    for (int how = 0; how < 3; how++) {
        now += 5000;
        failed_poll(how);
        assert(p.fails == how + 1 && p.online == (how < 2) && p.seq == 1);   /* offline after exactly 3 */
    }
    now += 5000; failed_poll(3);
    assert(!p.online && p.fails == 4 && p.failed == 4 && p.have);           /* the old snapshot stays */
    now += 5000; good_poll();
    assert(p.online && p.fails == 0 && p.seq == 2);                          /* online after one good poll */
}

static void test_tags(void)
{
    start(1, 5);
    poll_tick(&p, now);
    uint32_t t = last_tag();
    poll_reply(&p, t + 1, 0, coils_reply, sizeof coils_reply, now + 5);      /* not ours */
    poll_reply(&p, 0, 0, coils_reply, sizeof coils_reply, now + 5);
    poll_tick(&p, now + 6);
    assert(F.n == 1);                                        /* still waiting for the coils */
    poll_reply(&p, t, 0, coils_reply, sizeof coils_reply, now + 7);
    poll_reply(&p, t, 0, coils_reply, sizeof coils_reply, now + 8);          /* a repeat: ignored */
    poll_tick(&p, now + 9);
    assert(F.n == 2);
    /* stuck: no reply for 60 s fails the poll; the late reply is then ignored */
    uint32_t r = last_tag();
    poll_tick(&p, now + 9 + POLL_STUCK_MS - 1); assert(p.fails == 0);
    poll_tick(&p, now + 9 + POLL_STUCK_MS); assert(p.fails == 1);
    poll_reply(&p, r, 0, regs_reply, sizeof regs_reply, now + 9 + POLL_STUCK_MS + 5);
    assert(p.seq == 0 && !p.have);
}

static void test_configure(void)
{
    start(1, 5);
    good_poll();
    poll_configure(&p, true, 1, 10);                         /* period only: keeps the snapshot */
    assert(p.have && p.online && p.period_ms == 10000);
    configured_unit = 9;
    poll_configure(&p, true, 9, 10);                         /* new unit: afresh */
    assert(!p.have && !p.online && p.fails == 0);
    now += 1; good_poll();
    assert(F.unit[(F.n - 1) % 64] == 9 && p.have);
    /* off in the middle of a poll: the reply is ignored and nothing more is sent */
    now += 10000;
    poll_tick(&p, now);
    uint32_t t = last_tag(); long total = F.total;
    poll_configure(&p, false, 9, 10);
    poll_reply(&p, t, 0, coils_reply, sizeof coils_reply, now + 5);
    for (int i = 0; i < 100; i++) poll_tick(&p, now + (uint32_t)i * 1000);
    assert(F.total == total);
}

/* Anything at all, in any order: every request is still one of the two reads (f_send asserts). */
static void test_only_two_reads(void)
{
    srand(941);
    start(1, 1);
    for (long i = 0; i < 200000; i++) {
        now += (uint32_t)(rand() % 700);
        switch (rand() % 8) {
        case 0: case 1: case 2: poll_tick(&p, now); break;
        case 3: {
            uint8_t junk[130]; size_t n = (size_t)(rand() % sizeof junk);
            for (size_t k = 0; k < n; k++) junk[k] = (uint8_t)rand();
            poll_reply(&p, (uint32_t)(rand() % 4 ? p.want : (uint32_t)rand()), rand() % 3 - 1, junk, n, now);
            break;
        }
        case 4: poll_reply(&p, p.want, 0, coils_reply, sizeof coils_reply, now); break;
        case 5: poll_reply(&p, p.want, 0, regs_reply, sizeof regs_reply, now); break;
        case 6: F.refuse = rand() % 4 == 0; break;
        case 7:
            if (rand() % 50 == 0) {
                configured_unit = (uint8_t)(1 + rand() % 247);
                poll_configure(&p, rand() % 5 != 0, configured_unit, (uint16_t)(1 + rand() % 3600));
            }
            break;
        }
    }
    assert(F.total > 1000);
}

int main(void)
{
    test_off(); test_schedule(); test_offline(); test_tags(); test_configure(); test_only_two_reads();
    puts("OK");
    return 0;
}
