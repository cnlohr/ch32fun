/* CH572 / CH592F, 60 MHz SysTick. All plan fields are in microseconds. */
#ifndef OPEN_RX_WINDOW_H
#define OPEN_RX_WINDOW_H
#include <stdint.h>

typedef struct {
    unsigned lead,tail,early;
    int recovery;
} RxWindow;

// Use both clock tolerances. Round up to milliseconds first, including
// up to 328 us for the previous LE 1M PDU (31 bytes with the MIC).
// Unsigned subtraction also handles a wrapping 32-bit tick counter.
static RxWindow rx_plan(unsigned sca,unsigned interval,uint32_t anchor,
                        uint32_t last_end,unsigned window_ticks,int started)
{
    static const uint16_t peer_ppm[]={500,250,150,100,75,50,30,20};
    unsigned elapsed=anchor-last_end;
    unsigned ms=(elapsed/60+328+999)/1000;
    unsigned drift=(ms*(500u+peer_ppm[sca&7])+999)/1000;
    // Keep a 160 us scheduling margin in addition to radio setup.
    // It covers the 158 us slip seen in the initial CH592F trial.
    unsigned lead=180+160+drift;
    unsigned period=interval*1250u;
    // Retain the previous bounds on acquisition, parameter changes and
    // recovery. Only a valid anchor resets accumulated clock uncertainty.
    int recovery=!started || window_ticks || elapsed>=period*60u;
    if (recovery && lead<900) lead=900;
    // Bound prolonged loss so windows do not eat the following event.
    if (lead>period/4) lead=period/4;
    // Allow a full encrypted packet and completion latency past the
    // expected start. Preserve the original service budget for CCM.
    return (RxWindow){lead,lead+400,lead>900 ? lead+1700 : 2600,recovery};
}
#endif
