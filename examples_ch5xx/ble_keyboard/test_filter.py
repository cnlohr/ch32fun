"""Run iSLERRXTune on a host with deterministic LL25 and RF39 transitions."""
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

MODEL=r"""
#include <assert.h>
#include <stdint.h>

#define ISLER_RF20_CALIBRATION
typedef struct { volatile uint32_t RF1,RF2,RF3,RF20,RF22,RXTUNE; } Radio;
typedef struct { volatile uint32_t ISLER_TMR0; } Timer;
static Radio rf;
static Timer ll;
static unsigned tuneFilter,tuneFilter2M,edge,ticks,transitions,last,code;

static Radio *radio(void) {
    unsigned high=!!(rf.RF3 & 16);
    if(high!=last) {
        assert((rf.RF2 & (1u<<21)) && !(rf.RF20 & (1u<<16)));
        ++transitions;
        last=high;
    }
    return &rf;
}

static Timer *timer(void) {
    // The first access loads the counter. Subsequent reads advance one tick.
    if(ll.ISLER_TMR0) {
        assert(ll.ISLER_TMR0==100-ticks);
        assert(transitions==3 && (rf.RF1 & 4096));
        ++ticks;
        --ll.ISLER_TMR0;
        rf.RXTUNE=0x80000000u | (ticks>=edge ? 256u|code : ticks==100 ? 16u : 4u);
    }
    return &ll;
}
#define RF radio()
#define LL timer()
"""

TRIALS=r"""
static void test(unsigned offset,unsigned done,unsigned value) {
    uint32_t before=0xa5017010u | (offset<<8);
    rf=(Radio){.RF2=2,.RF3=8,.RF20=before};
    ll=(Timer){0};
    ticks=transitions=last=0;
    edge=done;
    code=value;
    iSLERRXTune();
    unsigned expected=(done<=100) ? value : 16;
    assert(ticks==(done<=100 ? done : 100));
    assert(transitions==3 && !(rf.RF2 & (1u<<21)));
    assert(rf.RF20==((before&~31u)|expected));
    assert(tuneFilter==expected);
    assert(tuneFilter2M==(expected<29 ? expected+2 : 31));
}
int main(void) {
    for(unsigned offset=0;offset<=3;offset+=3) {
        test(offset,1,0);
        test(offset,3,19);
        test(offset,99,31);
        test(offset,100,12);
        test(offset,850,12);
    }
}
"""

src=(Path(__file__).resolve().parents[2]/"extralibs/iSLER.h").read_text()
body=src[src.index("void iSLERRXTune() {"):src.index("void iSLERTune() {")]
with tempfile.TemporaryDirectory() as tmp:
    target=Path(tmp)/"filter"
    cc=shlex.split(sys.argv[1]) if len(sys.argv)>1 else ["cc"]
    subprocess.run(cc+["-x","c","-std=c11","-Wall","-Wextra","-Werror","-O2","-o",target,"-"],
                   input=MODEL+body+TRIALS,text=True,check=True)
    subprocess.run([target],timeout=3,check=True)
    print("PASS RX filter pulse, early completion, deadline, trim and cache")
