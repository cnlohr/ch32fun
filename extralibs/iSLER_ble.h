/* Experimental legacy LE 1M scannable advertiser. Include after ch32fun.h in
 * one translation unit. Call iSLERInit once. Requires exclusive ownership of
 * the radio, a running SysTick and bounded interrupt latency during the event.
 * No connection requests, scanning, privacy or pairing are implemented here.
 */
#ifndef CH32FUN_ISLER_BLE_H
#define CH32FUN_ISLER_BLE_H

#include "iSLER.h"

#if !(defined(CH591_CH592) || defined(CH570_CH572)) || MCU_PACKAGE != 2
#error "This advertising path has been tested on CH592 and CH572 only"
#endif
#if defined(ISLER_CALLBACK_RX) || defined(ISLER_CALLBACK_TX)
#error "The advertiser owns LLE completion events"
#endif

#define ISLER_BLE_AA 0x8e89bed6u
#define ISLER_BLE_ADV_MAX 31
#define ISLER_BLE_CHANNELS 7u
// HCLK/8 may be a fractional number of ticks per microsecond.
#define ISLER_BLE_TICKS(us) ((Ticks_from_Ms(1) * (uint32_t)(us) + 999u) / 1000u)

typedef struct {
	uint8_t address[6]; // wire order, least significant octet first
	uint8_t random;     // 0 public, 1 static random
	uint8_t adv_len, rsp_len;
	uint8_t adv[ISLER_BLE_ADV_MAX], rsp[ISLER_BLE_ADV_MAX];
	uint8_t restrict_scan, scanner_random;
	uint8_t scanner[6]; // optional single peer, also in wire order
} iSLERBleAdvertiser;

typedef enum {
	ISLER_BLE_INVALID,
	ISLER_BLE_TIMEOUT,
	ISLER_BLE_ADVERTISED,
	ISLER_BLE_IGNORED,
	ISLER_BLE_RESPONDED,
	ISLER_BLE_PENDING
} iSLERBleResult;

static inline int iSLERBleValid(const iSLERBleAdvertiser *a)
{
	if(!a || a->random > 1 || a->adv_len > 31 || a->rsp_len > 31 ||
	   (a->restrict_scan && a->scanner_random > 1)) return 0;
	if(!a->random) return 1;
	if((a->address[5] & 0xc0) != 0xc0) return 0;
	unsigned ones = a->address[5] & 63, zeros = ~a->address[5] & 63;
	for(unsigned i = 0; i < 5; ++i) {
		ones |= a->address[i];
		zeros |= ~a->address[i] & 255;
	}
	return ones && zeros;
}

static inline void iSLERBleFrame(uint8_t *out, const iSLERBleAdvertiser *a, int response)
{
	out[0] = (a->random << 6) | (response ? 4 : 6);
	out[1] = 6 + (response ? a->rsp_len : a->adv_len);
	memcpy(out + 2, a->address, 6);
	memcpy(out + 8, response ? a->rsp : a->adv, out[1] - 6);
}

// Ignore RFU header bits. By default accept all scanners addressing this AdvA.
static inline int iSLERBleRequested(const iSLERBleAdvertiser *a, const uint8_t *p)
{
	if((p[0] & 0x8f) != (3u | ((unsigned)a->random << 7)) || p[1] != 12) return 0;
	for(unsigned i = 0; i < 6; ++i)
		if(p[8+i] != a->address[i]) return 0;
	if(a->restrict_scan) {
		if(((p[0] >> 6) & 1u) != a->scanner_random) return 0;
		for(unsigned i = 0; i < 6; ++i)
			if(p[2+i] != a->scanner[i]) return 0;
	}
	return 1;
}

typedef struct {
	uint32_t enabled;
#ifdef ISLER_CH592_ADV_POWER
	iSLERAdvertisingPower power;
#endif
#ifdef CH570_CH572
	uint32_t timing;
#elif defined(ISLER_BLE_TIMED) && !defined(ISLER_BLE_NATIVE_RF15)
	uint32_t rx_trim;
#endif
} iSLERBleSaved;

#ifdef ISLER_BLE_TIMED
// Experimental polling alternative. Calibrated with a 60 MHz HCLK and
// free-running SysTick on the two CH572/CH592 test boards only.
#if (FUNCONF_SYSTEM_CORE_CLOCK != 60000000 && !defined(ISLER_BLE_TEST_CLOCK)) || !FUNCONF_SYSTICK_USE_HCLK
#error "Timed BLE requires a 60 MHz core and SysTick at HCLK"
#endif
static unsigned isler_ble_step;
static uint32_t isler_ble_rx_end;
#endif

static __HIGH_CODE void iSLERBleBegin(iSLERBleSaved *saved, uint8_t ch, uint8_t *frame)
{
	saved->enabled = NVIC_GetStatusIRQ(LLE_IRQn);
#ifdef ISLER_CH592_ADV_POWER
	saved->power.active = 0;
#endif
	NVIC_DisableIRQ(LLE_IRQn);
	iSLERStop();
	LL->LLSTATUS = 15;
#ifdef CH570_CH572
	BB->BB16 = 1u << 5;
	saved->timing = BB->BB14;
#ifndef ISLER_BLE_TIMED
	// With the reset values the CH572 turns around 24 us too early.
	BB->BB14 = saved->timing | 0x71fu;
#endif
#else
	BB->BB14 = 1u << 5;
#if defined(ISLER_BLE_TIMED) && !defined(ISLER_BLE_NATIVE_RF15)
	// On CH592F, the observed field of 9 loses packets when explicitly
	// re-arming RX after TX. WCH uses 5. Leave other trims untouched
	// and scope this change to the 60 MHz software turnaround path.
	saved->rx_trim = RF->RF15 & 0xf000u;
	if(saved->rx_trim == 0x9000u)
		RF->RF15 = (RF->RF15 & ~0xf000u) | 0x5000u;
#endif
#endif
#ifdef ISLER_BLE_TIMED
	isler_ble_step = 0;
	iSLERLinkConfig(ISLER_BLE_AA, ch, PHY_1M, frame, 0);
#else
	iSLERLinkConfig(ISLER_BLE_AA, ch, PHY_1M, frame, 1);
#endif
}

// The scanner and connected data paths use iSLERBleBegin directly.
static inline void iSLERBleBeginAdvertising(iSLERBleSaved *saved, uint8_t ch, uint8_t *frame)
{
	iSLERBleBegin(saved, ch, frame);
#ifdef ISLER_CH592_ADV_POWER
	iSLERBeginAdvertisingPower(&saved->power);
#endif
}

static __HIGH_CODE void iSLERBleEnd(iSLERBleSaved *saved)
{
	LL->LL1 &= ~LL_AUTO;
	iSLERStop();
#ifdef ISLER_CH592_ADV_POWER
	iSLEREndAdvertisingPower(&saved->power);
#endif
	LL->LLSTATUS = 15;
#ifdef CH570_CH572
	BB->BB14 = saved->timing;
#elif defined(ISLER_BLE_TIMED) && !defined(ISLER_BLE_NATIVE_RF15)
	if(saved->rx_trim == 0x9000u)
		RF->RF15 = (RF->RF15 & ~0xf000u) | saved->rx_trim;
#endif
	gs_iSLERLink.is_open = 0;
	NVIC_ClearPendingIRQ(LLE_IRQn);
	if(saved->enabled) NVIC_EnableIRQ(LLE_IRQn);
}

static __HIGH_CODE unsigned iSLERBleWait(uint32_t ticks)
{
	uint32_t start = funSysTick32();
	do {
		uint32_t flags = LL->LLSTATUS;
		unsigned status = flags & 15;
		if(status) {
#ifdef ISLER_BLE_TIMED
			isler_ble_rx_end = funSysTick32();
#endif
#ifdef ISLER_BLE_SAMPLE
			ISLER_BLE_SAMPLE(2);
#endif
			LL->LLSTATUS = status;
			BB->CTRL_TX = (BB->CTRL_TX & ~3u) | 1u;
			__asm__ volatile("fence" ::: "memory");
#ifdef ISLER_BLE_SAMPLE
			ISLER_BLE_SAMPLE(3);
#endif
#ifdef ISLER_BLE_TIMED
			// Translate single-packet completions to the phase codes
			// used by the polling state machines. Only arm RX after TX.
			unsigned step = ++isler_ble_step;
			if(status == LL_RX) return step == 2 ? 2 : 4;
			if(status != LL_TX) return 16 | status;
			if(step < 3) {
#ifdef ISLER_BLE_BEFORE_REPLY_RX
				if(step == 2) ISLER_BLE_BEFORE_REPLY_RX();
#endif
				iSLERLinkRX();
#ifdef ISLER_BLE_SAMPLE
				ISLER_BLE_SAMPLE(4);
#endif
			}
			return step == 2 ? 1 : 8;
#else
			return status;
#endif
		}
#ifdef ISLER_BLE_WATCH
		ISLER_BLE_WATCH(flags);
#endif
	} while(TimeElapsed32u(funSysTick32(), start) < ticks);
#ifdef ISLER_BLE_SAMPLE
	ISLER_BLE_SAMPLE(6);
#endif
	return 0;
}

static inline int iSLERBleCRC(void)
{
#ifdef CH570_CH572
	if(BB->BB16 & (1u << 5)) return 0;
#else
	if(BB->BB14 & (1u << 5)) return 0;
#endif
	return iSLERCRCOK() == 1;
}

#ifdef ISLER_BLE_TIMED
static __HIGH_CODE int iSLERBlePublish(void)
{
	// Warm turnaround only. The normal cold TX path's 100 us RF poll
	// would miss the reply deadline. Keep the radio idle on a late call.
	iSLERStop();
	iSLERSetMode(DEVMODE_TX);
#ifdef CH591_CH592
	BB->CTRL_CFG = CTRL_CFG_PHY_1M;
	const unsigned ticks = (475u * (FUNCONF_SYSTEM_CORE_CLOCK / 1000000u) + 5u) / 10u;
#else
	const unsigned ticks = (472u * (FUNCONF_SYSTEM_CORE_CLOCK / 1000000u) + 5u) / 10u;
#endif
	const unsigned latest = ticks + FUNCONF_SYSTEM_CORE_CLOCK / 1000000u;
	BB->CTRL_CFG |= CTRL_CFG_START_TX;
	BB->CTRL_TX &= ~3u;
	__asm__ volatile("fence" ::: "memory");
	uint32_t elapsed;
	do {
		elapsed = (uint32_t)(funSysTick32() - isler_ble_rx_end);
	} while(elapsed < ticks);
	if(elapsed <= latest) LL->LL0 = LL_TX;
	else iSLERStop();
#ifdef ISLER_BLE_SAMPLE
	ISLER_BLE_SAMPLE(5);
#endif
	return elapsed <= latest;
}
#else
static inline int iSLERBlePublish(void)
{
	// AUTO switches direction. A second LL0 write would start a new event.
	__asm__ volatile("fence" ::: "memory");
	BB->CTRL_CFG |= CTRL_CFG_START_TX;
	BB->CTRL_TX &= ~3u;
#ifdef ISLER_BLE_SAMPLE
	ISLER_BLE_SAMPLE(5);
#endif
	return 1;
}
#endif

static inline int iSLERBleCanReply(const iSLERBleAdvertiser *a, unsigned phase, uint32_t end_tx)
{
	uint32_t elapsed = TimeElapsed32u(funSysTick32(), end_tx);
	if(phase != 2 || !iSLERBleCRC() || !iSLERBleRequested(a, (const uint8_t *)LLE_BUF)) return 0;
	// RX completion includes 176 us for a 12-octet SCAN_REQ at 1M.
	if(elapsed < ISLER_BLE_TICKS(310) || elapsed > ISLER_BLE_TICKS(345) ||
	   TimeElapsed32u(funSysTick32(), end_tx) > ISLER_BLE_TICKS(400)) {
#ifdef ISLER_BLE_TIMING_REJECT
		ISLER_BLE_TIMING_REJECT(elapsed);
#endif
		return 0;
	}
	return 1;
}

// One ADV_SCAN_IND on a single primary channel. The caller schedules events.
// Only a valid, correctly addressed SCAN_REQ can release the prepared reply.
static __HIGH_CODE iSLERBleResult iSLERBleAdvertise(const iSLERBleAdvertiser *a, uint8_t ch)
{
	static ISLER_BUF_ATTR uint8_t frame[44], reply[44];
	if(ch < 37 || ch > 39 || !iSLERBleValid(a)) return ISLER_BLE_INVALID;
	iSLERBleFrame(frame, a, 0);
	iSLERBleFrame(reply, a, 1);
	iSLERBleSaved saved;
	iSLERBleBeginAdvertising(&saved, ch, frame);
	iSLERBleResult result = ISLER_BLE_TIMEOUT;
	iSLERLinkTX();
#ifdef ISLER_BLE_SAMPLE
	ISLER_BLE_SAMPLE(1);
#endif
	uint32_t end_tx = 0;
	unsigned phase = iSLERBleWait(Ticks_from_Ms(2));
	if(phase != 8) goto stop;
	end_tx = funSysTick32();
	LL->TXBUF = (uintptr_t)reply;
	phase = iSLERBleWait(ISLER_BLE_TICKS(400));
	if(!phase) { result = ISLER_BLE_ADVERTISED; goto stop; }
	result = ISLER_BLE_IGNORED;
	if(!iSLERBleCanReply(a, phase, end_tx)) goto stop;
	iSLERBlePublish();
	phase = iSLERBleWait(ISLER_BLE_TICKS(800));
	result = phase == 8 ? ISLER_BLE_RESPONDED : ISLER_BLE_TIMEOUT;
stop:
#ifdef ISLER_BLE_ADV_RESULT
	// Observe only after the decision and any response TX have finished.
	ISLER_BLE_ADV_RESULT(a, ch, result, phase, end_tx);
#endif
	iSLERBleEnd(&saved);
	return result;
}

// Bits 0..2 select channels 37..39. Report the most significant outcome
// across the event, aborting immediately on configuration or radio failure.
static inline iSLERBleResult iSLERBleEvent(const iSLERBleAdvertiser *a, unsigned mask)
{
	if(!mask || (mask & ~ISLER_BLE_CHANNELS)) return ISLER_BLE_INVALID;
	iSLERBleResult best = ISLER_BLE_ADVERTISED;
	for(unsigned i = 0; i < 3; ++i) {
		if(!(mask & (1u << i))) continue;
		iSLERBleResult r = iSLERBleAdvertise(a, 37 + i);
		if(r == ISLER_BLE_INVALID || r == ISLER_BLE_TIMEOUT) return r;
		if(r > best) best = r;
	}
	return best;
}
#endif
