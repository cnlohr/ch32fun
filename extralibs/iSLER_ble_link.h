/* Legacy LE 1M connection parameters and channel selection. No radio or OS
 * dependency. The caller owns packet CRC, address policy and timing.
 */
#ifndef CH32FUN_ISLER_BLE_LINK_H
#define CH32FUN_ISLER_BLE_LINK_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    uint32_t access, crc;
    uint16_t offset, interval, latency, timeout;
    uint8_t window, map[5], hop, sca, used;
} iSLERBleLink;

static inline unsigned iSLERBleLe16(const uint8_t *p)
{
    return p[0] | ((unsigned)p[1] << 8);
}

static inline int iSLERBleAccessValid(uint32_t aa)
{
    uint32_t diff = aa ^ 0x8e89bed6u;
    if (!(diff & (diff-1u)) || aa == (aa & 255u)*0x01010101u) return 0;
    unsigned run = 1, transitions = 0, high = 0;
    for (unsigned i = 1; i < 32; ++i) {
        if (((aa >> i) ^ (aa >> (i-1))) & 1) {
            ++transitions;
            if (i >= 27) ++high;
            run = 1;
        } else if (++run > 6) return 0;
    }
    return high >= 2 && transitions <= 24;
}

static inline int iSLERBleUsed(const iSLERBleLink *l, unsigned ch)
{
    return ch < 37 && ((l->map[ch >> 3] >> (ch & 7)) & 1);
}

typedef struct {
    iSLERBleLink link;
    uint8_t initiator[6], random, csa2;
} iSLERBleIncoming;

// Parse a CRC-checked legacy CONNECT_IND addressed to our ADV_IND.
// Does not authorize the central or resolve private addresses. Check peer
// policy before starting a link. Never enable CSA #2 unless advertised.
static inline int iSLERBleParseIncoming(iSLERBleIncoming *out, const uint8_t *p, size_t size,
                                       const uint8_t *advertiser, unsigned adv_random,
                                       unsigned offered_csa2)
{
    if (!out || !p || !advertiser || size != 36 ||
        adv_random > 1 || offered_csa2 > 1 || p[1] != 34 ||
        (p[0] & 0x8f) != (5u | (adv_random << 7)) ||
        ((p[0] & 0x20) && !offered_csa2) || memcmp(p+8,advertiser,6)) return 0;
    iSLERBleLink l = {0};
    l.access = iSLERBleLe16(p+14) | ((uint32_t)iSLERBleLe16(p+16) << 16);
    l.crc = iSLERBleLe16(p+18) | ((uint32_t)p[20] << 16);
    l.window = p[21];
    l.offset = iSLERBleLe16(p+22);
    l.interval = iSLERBleLe16(p+24);
    l.latency = iSLERBleLe16(p+26);
    l.timeout = iSLERBleLe16(p+28);
    memcpy(l.map, p+30, 5);
    l.hop = p[35] & 31;
    l.sca = p[35] >> 5;
    if (!iSLERBleAccessValid(l.access) || l.interval < 6 || l.interval > 3200 ||
        !l.window || l.window > 8 || l.window >= l.interval || l.offset > l.interval ||
        l.latency > 499 || l.timeout < 10 || l.timeout > 3200 ||
        (unsigned)l.timeout * 4 <= (1u+l.latency)*l.interval ||
        l.hop < 5 || l.hop > 16 || (l.map[4] & 0xe0)) return 0;
    for (unsigned ch=0; ch<37; ++ch) l.used += iSLERBleUsed(&l,ch);
    if (l.used < 2) return 0;
    iSLERBleIncoming incoming = {0};
    incoming.link = l;
    memcpy(incoming.initiator,p+2,6);
    incoming.random = (p[0] >> 6) & 1;
    incoming.csa2 = (p[0] >> 5) & 1;
    *out = incoming;
    return 1;
}

// Existing directed fixtures require an exact peer and CSA #1.
static inline int iSLERBleConnect(iSLERBleLink *out, const uint8_t *p, size_t size,
                                 const uint8_t *initiator, const uint8_t *advertiser,
                                 unsigned init_random, unsigned adv_random)
{
    iSLERBleIncoming incoming;
    if (!out || !initiator ||
        !iSLERBleParseIncoming(&incoming,p,size,advertiser,adv_random,0) ||
        incoming.random != init_random || memcmp(incoming.initiator,initiator,6)) return 0;
    *out = incoming.link;
    return 1;
}

// Keep unmapped state separately, even when the radio missed a whole event.
static inline unsigned iSLERBleNextChannel(const iSLERBleLink *l, uint8_t *last)
{
    if (!l || !last || l->used < 2) return 37;
    *last = (*last + l->hop) % 37;
    if (iSLERBleUsed(l,*last)) return *last;
    unsigned index = *last % l->used;
    for (unsigned ch=0; ch<37; ++ch)
        if (iSLERBleUsed(l,ch) && index-- == 0) return ch;
    return 37;
}

typedef struct { uint8_t sn, nesn; } iSLERBleSequence;

// Core Vol 6, Part B, 4.5.8.3. ACL events only. The connection event
// counter starts at zero, advances even on a missed anchor and wraps at 16 bits.
static inline unsigned iSLERBleChannel2(const iSLERBleLink *l, uint16_t event)
{
    if (!l || l->used < 2 || l->used > 37) return 37;
    uint16_t id = (uint16_t)(l->access ^ (l->access >> 16));
    uint16_t r = event ^ id;
    for (unsigned i = 0; i < 3; ++i) {
        // Reverse bits separately in each octet, then multiply-add modulo 65536.
        r = ((r & 0xaaaa) >> 1) | ((r & 0x5555) << 1);
        r = ((r & 0xcccc) >> 2) | ((r & 0x3333) << 2);
        r = ((r & 0xf0f0) >> 4) | ((r & 0x0f0f) << 4);
        r = (uint16_t)(17u*r + id);
    }
    r ^= id;
    unsigned ch = r % 37;
    if (iSLERBleUsed(l,ch)) return ch;
    unsigned index = ((uint32_t)l->used*r) >> 16;
    for (ch=0; ch<37; ++ch)
        if (iSLERBleUsed(l,ch) && index-- == 0) return ch;
    return 37;
}

static inline unsigned iSLERBleDataHeader(const iSLERBleSequence *seq, unsigned llid)
{
    return llid | (seq->sn << 3) | (seq->nesn << 2);
}

// Call only after CRC, header and buffer checks. A duplicate can still ACK.
static inline int iSLERBleAccept(iSLERBleSequence *seq, unsigned header)
{
    seq->sn = (header >> 2) & 1;
    if (((header >> 3) & 1) != seq->nesn) return 0;
    seq->nesn ^= 1;
    return 1;
}
#endif
