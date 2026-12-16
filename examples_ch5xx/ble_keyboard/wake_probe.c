/* Standalone wake-up check. No identity or bond access, no RF messages. */
#include "port.h"
#include "keyboard_wake.h"
void service_radio(void) {}
#define WAKE_ID "probe2" // Distinguish the timer image from the SMP self-test.
int main(void)
{
    SystemInit();
    serial_init();
    printf("\nopen " KEY_CHIP " test " WAKE_ID "\n");
    iSLERInit(LL_TX_POWER_MINUS_10_DBM);
    idle_init();
    printf("open irq en=%x status=%x mstatus=%x ctl=%x\n", (unsigned)LL->LLINT_EN,
        (unsigned)LL->LLSTATUS,(unsigned)__get_MSTATUS(),(unsigned)NVIC->SCTLR);
    unsigned errors=0;
    unsigned mask[]={0,ALARM24,ALARM25};
    for (unsigned j=0;j<3;++j) {
        unsigned count=j ? 500 : 1;
        unsigned min=~0u,max=0;
        for (unsigned i=0;i<count;++i) {
            uint32_t us=i%3==0? 200 : i%3==1? 500 : 5000;
            uint32_t start=NOW();
            unsigned flags=idle_until(start+US(us),mask[j]);
            unsigned dt=NOW()-start;
            unsigned extra=dt>US(us) ? dt-US(us) : 0;
            if (extra<min) min=extra;
            if (extra>max) max=extra;
            if (flags!=(j?mask[j]:BACKUP) || dt<US(us-2) || dt>US(us+(j?30:140))) ++errors;
            if (!i) printf("open first timer=%u flags=%x ticks=%u extra=%u\n",j,flags,dt,extra);
        }
        printf("open series timer=%u n=%u errors=%u overhead_ticks=%u..%u wfi=%u a=%u b=%u backup=%u late_us=%u\n",
               j,count,errors,min,max,sleeps.wfi,sleeps.ll24,sleeps.ll25,sleeps.fallback,sleeps.late_us);
    }
    if (errors || sleeps.ll24!=500 || sleeps.ll25!=500 || sleeps.fallback!=1)
        printf("error wake test\n");
    else printf("open selftest passed\n");
    for (;;) {}
}
