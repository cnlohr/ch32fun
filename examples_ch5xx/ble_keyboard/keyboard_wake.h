/* Bare-metal CH572 / CH592. Exclusive LLE, TMR1 and foreground sleep.
 * The LLE IRQ already snapshots and acknowledges LLSTATUS in iSLER.h. */
#ifndef KEYBOARD_WAKE_H
#define KEYBOARD_WAKE_H
#include <stdint.h>

enum { ALARM24=1u<<16, ALARM25=1u<<17, LL_ALARMS=ALARM24|ALARM25 };
static volatile unsigned wake_flags;
static inline int keyboard_ll_irq(unsigned flags)
{
    if (!(flags & LL_ALARMS)) return 0;
    wake_flags|=flags & LL_ALARMS;
    return 1;
}
#define ISLER_CALLBACK_LLE keyboard_ll_irq
#include "iSLER_ble.h"

#ifdef CH570_CH572
#define R8_TMR1_CTRL_MOD R8_TMR_CTRL_MOD
#define R8_TMR1_INTER_EN R8_TMR_INTER_EN
#define R8_TMR1_INT_FLAG R8_TMR_INT_FLAG
#define R32_TMR1_CNT_END R32_TMR_CNT_END
#endif
// This is the independent APB timer, not iSLER's ISLER_TMR0 (LL25).
enum { BACKUP=1 };
__HIGH_CODE __INTERRUPT void TMR1_IRQHandler(void)
{
    R8_TMR1_CTRL_MOD=0;
    R8_TMR1_INT_FLAG=RB_TMR_IF_CYC_END;
    wake_flags|=BACKUP;
}

typedef struct {
    unsigned wfi,ll24,ll25,fallback,slept_ms,late_us,remainder;
} SleepStats;
static SleepStats sleeps;

static void idle_init(void)
{
    // This application does not otherwise use TMR1. Leave normal SysTick
    // free-running and reserve TMR1 exclusively for the late wake guard.
    R8_TMR1_CTRL_MOD=0;
    R8_TMR1_INTER_EN=RB_TMR_IE_CYC_END;
    R8_TMR1_INT_FLAG=RB_TMR_IF_CYC_END;
    NVIC_ClearPendingIRQ(TMR1_IRQn);
    NVIC_EnableIRQ(TMR1_IRQn);
}

// Called only while the radio is stopped. Return the observed IRQ flags.
// Deadlines are absolute 60 MHz ticks. Caller limits waits to <= 5 ms.
static __HIGH_CODE unsigned idle_until(uint32_t deadline,unsigned which)
{
    int32_t remain=(int32_t)(deadline-NOW());
    if (remain<(int32_t)US(40) || remain>(int32_t)US(6000) || !__isenabled_irq()) return 0;
    unsigned saved=LL->LLINT_EN,ctl=NVIC->SCTLR;
    // Set event on pending before arming. Keep the CPU in shallow idle.
    // On these cores WFI with bit 3 set is one WFE. A pending IRQ between
    // the test and WFI leaves an event, and an old event only rechecks.
    NVIC->SCTLR=(ctl & ~6u) | (1u<<4) | (1u<<3);
    LL->LLINT_EN=0;
    LL->LL24=LL->LL25=0;
    LL->LLSTATUS=LL_ALARMS;
    NVIC_ClearPendingIRQ(LLE_IRQn);
    R8_TMR1_CTRL_MOD=RB_TMR_ALL_CLEAR;
    R8_TMR1_INT_FLAG=RB_TMR_IF_CYC_END;
    NVIC_ClearPendingIRQ(TMR1_IRQn);
    wake_flags=0;
    LL->LLINT_EN=which;
    R32_TMR1_CNT_END=(uint32_t)remain+US(80);
    R8_TMR1_CTRL_MOD=RB_TMR_COUNT_EN;
    uint32_t start=NOW();
    int32_t ticks=(int32_t)(deadline-start);
    if (ticks>0) {
        unsigned count=((unsigned)ticks+29)/30;
        if (which==ALARM24) LL->LL24=count;
        else if (which==ALARM25) LL->LL25=count;
        while (!wake_flags && (int32_t)(NOW()-deadline)<(int32_t)US(100)) {
            ++sleeps.wfi;
            __asm__ volatile("fence\n wfi" ::: "memory");
        }
    }
    uint32_t now=NOW();
    R8_TMR1_CTRL_MOD=0;
    R8_TMR1_INT_FLAG=RB_TMR_IF_CYC_END;
    NVIC_ClearPendingIRQ(TMR1_IRQn);
    LL->LLINT_EN=0;
    LL->LL24=LL->LL25=0;
    LL->LLSTATUS=LL_ALARMS;
    NVIC_ClearPendingIRQ(LLE_IRQn);
    LL->LLINT_EN=saved;
    NVIC->SCTLR=ctl;
    unsigned flags=wake_flags;
    if (flags&ALARM24) ++sleeps.ll24;
    if (flags&ALARM25) ++sleeps.ll25;
    if (flags!=which || (flags&BACKUP)) ++sleeps.fallback;
    unsigned elapsed=now-start+sleeps.remainder;
    sleeps.slept_ms+=elapsed/US(1000);
    sleeps.remainder=elapsed%US(1000);
    int32_t late=(int32_t)(now-deadline);
    if (late>0 && ((unsigned)late+59)/60>sleeps.late_us) sleeps.late_us=((unsigned)late+59)/60;
    return flags;
}
#endif
