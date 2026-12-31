#include <assert.h>
#include <stdio.h>
#include "rx_window.h"

int main(void)
{
    uint32_t end=300000,period=15000*60u;
    uint32_t anchor=end+period-80*60;
    RxWindow normal=rx_plan(0,12,anchor,end,0,1);
    assert(normal.lead==356 && normal.tail==756 && !normal.recovery);
    assert(normal.early==2600);
    unsigned previous=normal.lead;
    for (unsigned i=1;i<8;i++) {
        RxWindow w=rx_plan(i,12,anchor,end,0,1);
        assert(w.lead<=previous && w.lead>=349);
        previous=w.lead;
    }
    assert(rx_plan(7,12,anchor,end,0,1).lead==349);
    assert(rx_plan(1,12,anchor,end,0,1).lead==352);
    uint32_t wrap=UINT32_MAX-3;
    assert(rx_plan(0,12,wrap+period-80*60,wrap,0,1).lead==normal.lead);
    assert(rx_plan(0,12,anchor,end,0,0).lead==900);
    assert(rx_plan(0,12,anchor,end,75000,1).lead==900);
    RxWindow loss=rx_plan(0,12,anchor+period,end,0,1);
    assert(loss.recovery && loss.lead==900 && loss.tail==1300);
    assert(rx_plan(0,12,anchor+period,end+period,0,1).lead==normal.lead);
    for (unsigned i=6;i<=3200;i++) {
        uint32_t interval=i*75000u;
        for (unsigned sca=0;sca<8;++sca) {
            RxWindow w=rx_plan(sca,i,interval-80*60,0,0,1);
            RxWindow lost=rx_plan(sca,i,interval*2-80*60,0,0,1);
            assert(!w.recovery && lost.recovery && lost.lead>=w.lead);
            assert(w.lead>=340 && w.tail>=w.lead+328);
            assert(lost.early>=lost.lead+1700);
            assert(lost.tail+lost.early<i*1250);
        }
    }
    assert(rx_plan(0,6,32000000u*60,0,0,1).lead==1875);
    puts("PASS adaptive RX bounds, SCA, wrap, recovery and interval updates");
}
