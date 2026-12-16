/* CH570D, CH572 and CH592F open LE Secure Connections keyboard, no WCH stack or ISP archive. */
#include "port.h"
#include "stack_check.h"
#ifdef DEVICE_TEST
#include "device_test.h"
#else
#include "keyboard_wake.h"
#include "security.h"
#include "profile.h"
#include "controller.h"
#include "rx_window.h"

static unsigned active,changes,phase,last_reason;
static uint32_t last_status;
static RxWindow plan;
static struct {
    unsigned normal,recovery,peak_us,arm_us,skipped,timeouts,bad_crc;
    unsigned prep_us,slip_us,setup_us,miss_arm_us,format_us;
} windows;

// Run after the radio has stopped. All maxima are per connection.
static __attribute__((noinline)) void rx_timing(uint32_t prep,uint32_t slip,
                                                uint32_t setup,int missed)
{
    unsigned arm=(slip+setup+59)/60;
    if (arm>windows.arm_us) windows.arm_us=arm;
    if (missed && arm>windows.miss_arm_us) windows.miss_arm_us=arm;
    prep=(prep+59)/60;
    slip=(slip+59)/60;
    setup=(setup+59)/60;
    if (prep>windows.prep_us) windows.prep_us=prep;
    if (slip>windows.slip_us) windows.slip_us=slip;
    if (setup>windows.setup_us) windows.setup_us=setup;
}

static void schedule_rx(void)
{
    Link *l=&link_state;
    plan=rx_plan(l->conn.link.sca,l->conn.link.interval,l->anchor,l->last,
                 l->window,l->started);
#ifdef KEYBOARD_AES_SOFT_H
    // A full 27-byte CCM operation alone takes about 1.47 ms on CH570D.
    // Begin frame preparation earlier, preserving the RX start and end.
    if (encrypted) plan.early+=1000;
#endif
}
static void trace(unsigned kind,unsigned value)
{
    if (kind==1 && value<32) changes|=1u<<value;
    if (kind==3 || kind==5) last_reason=kind*256+value;
    if (kind==6) ++link_state.deliveries;
}

static void status(void)
{
    printf("state link=%u enc=%u auth=%u bonds=%u notify=%u ready=%u sc=%u store=%u" KEY_STATE "\n",
           active,!!encrypted,!!secure(),id.bonded,!!subscribed(),!!ready(),!!secure(),nv.ok);
    last_status=NOW();
}

static void input(void)
{
    while (KEY_UART_RFC) sm_digit(KEY_UART_RBR);
}

static __HIGH_CODE void radio_event(void)
{
    Link *l=&link_state;
    iSLERBleLink *c=&l->conn.link;
    if ((uint32_t)(NOW()-l->last)>US(c->timeout*10000u) ||
        (!l->started && l->event>=6)) { closed=1; return; }
    uint32_t entered=NOW();
    unsigned ch=l->conn.csa2 ? iSLERBleChannel2(c,l->event) : iSLERBleNextChannel(c,&l->unmapped);
    unsigned candidate=l->seq.sn^l->pending;
    prepare_frame(candidate);
    if (closed) return;
    uint32_t start=l->anchor-US(plan.lead);
    uint32_t finish=l->anchor+l->window+US(plan.tail);
    uint32_t prepared=NOW();
    // No timer may be live while AUTO owns the radio. Sleep through
    // the idle portion after frame preparation, never during pairing.
    if (sm.phase==BONDED && !sleeps.fallback)
        idle_until(start,ALARM25);
    // Short waits (<40 us), pairing and timer faults retain the polling path.
    while ((int32_t)(NOW()-start)<0) {}
    if (plan.recovery) ++windows.recovery;
    else ++windows.normal;
    uint32_t configure=NOW();
    if ((int32_t)(configure-l->anchor)<(int32_t)(l->window+US(200))) {
        iSLERBleSaved saved;
        iSLERBleBegin(&saved,ch,frame[candidate].data);
        BB->ACCESSADDRESS1=c->access;
        BB->CRCINIT1=c->crc;
#ifdef CH570_CH572
        // The CH572 has separate access and CRC settings for the two directions.
        BB->ACCESSADDRESS2=c->access;
        BB->CRCINIT2=c->crc;
#endif
        iSLERLinkRX();
        uint32_t armed=NOW();
        int32_t budget=(int32_t)(finish-armed);
        unsigned result=budget>0 ? iSLERBleWait((unsigned)budget) : 0;
        uint32_t end=NOW();
        byte *p=(byte *)LLE_BUF;
        int valid=result==4 && iSLERBleCRC();
        if (valid && (p[0]&3) && p[1]<=31 &&
            (p[1] ? (l->stage<AWAIT_START ? p[1]<=27 : p[1]>=5) : (p[0]&3)==1) &&
            (l->pending || ((p[0]>>2)&1)==l->seq.sn)) {
            // The turnaround only selects an already staged packet and its
            // provisional ACK bits. The payload has no influence on this TX.
            // Do not commit sequence state, retire a frame, advance counters
            // or pass received data up the stack until CCM succeeds.
            unsigned wire=p[1],old=l->seq.sn;
            iSLERBleSequence next=l->seq;
            int fresh=iSLERBleAccept(&next,p[0]);
            Frame *f=&frame[next.sn];
            byte *tx=f->data;
            tx[0]=iSLERBleDataHeader(&next,tx[0]&3);
            LL->TXBUF=(uintptr_t)tx;
            iSLERBlePublish();
            if (iSLERBleWait(US(750))!=1) ++l->late;
            iSLERBleEnd(&saved);
            if (!authenticate(p,fresh)) {
                closed=2;
                return;
            }
            l->seq=next;
            if (old!=l->seq.sn) {
                l->acks+=frame[old].report;
                frame[old].valid=0;
            }
            if (f->start) l->stage=AWAIT_START;
            l->pending=l->started=1;
            uint32_t measured=end-US((10+wire)*8);
            if (!plan.recovery) {
                int32_t error=(int32_t)(measured-l->anchor);
                unsigned us=((unsigned)(error<0 ? -error : error)+59)/60;
                if (us>windows.peak_us) windows.peak_us=us;
            }
            l->anchor=measured;
            l->window=0;
            l->last=end;
            ++l->hits;
            if (!fresh) ++l->dup;
            else if (p[1]) deliver(p);
        } else {
            iSLERBleEnd(&saved);
            ++l->miss;
            if (result==4) {
                ++l->crc;
                if (!valid) ++windows.bad_crc;
            } else if (!result) ++windows.timeouts;
        }
        rx_timing(prepared-entered,configure-start,armed-configure,!result);
    } else {
        ++l->miss;
        ++windows.skipped;
    }
    ++l->event;
    l->anchor+=US(c->interval*1250);
    apply_updates();
    schedule_rx();
}

void service_radio(void)
{
    if (active && !closed) {
        if ((int32_t)(NOW()-link_state.anchor)>=-(int32_t)US(plan.early)) radio_event();
        drain_uart();
    }
}

// The CH572 took over 7 ms to format every diagnostic at once. Produce
// one part per visit to the foreground loop. Capture both counter lines
// at the same event, even if the radio runs between their UART writes.
enum { SUMMARY, SLEEP_REPORT, WINDOW, NOTIFY, DETAILS, DONE };
static void diagnostics(unsigned part)
{
    static unsigned counts[8];
    Link *l=&link_state;
    switch (part) {
    case SUMMARY:
        printf("pair state=%u ll=%u ctl=%x reason=%u\n",sm.phase,l->stage,changes,last_reason);
        break;
    case SLEEP_REPORT:
        printf("sleep wfi=%u ll24=%u ll25=%u fallback=%u slept_ms=%u late_us=%u\n",
               sleeps.wfi,sleeps.ll24,sleeps.ll25,sleeps.fallback,sleeps.slept_ms,sleeps.late_us);
        break;
    case WINDOW:
        memcpy(counts,(unsigned[]){l->deliveries,l->acks,l->hits,l->miss,l->crc,
                                   l->dup,l->late,l->cancelled},sizeof counts);
        printf("window interval=%u sca=%u lead=%u normal=%u recovery=%u peak=%u arm=%u skip=%u timeout=%u badcrc=%u"
               " prep=%u slip=%u setup=%u lost=%u\n",
               l->conn.link.interval,l->conn.link.sca,plan.lead,windows.normal,windows.recovery,
               windows.peak_us,windows.arm_us,windows.skipped,windows.timeouts,windows.bad_crc,
               windows.prep_us,windows.slip_us,windows.setup_us,windows.miss_arm_us);
        break;
    case NOTIFY:
        printf("notify queued=%u ack=%u rx=%u miss=%u crc=%u dup=%u late=%u cancelled=%u\n",
               counts[0],counts[1],counts[2],counts[3],counts[4],counts[5],counts[6],counts[7]);
        break;
    case DETAILS:
        stack_report();
        printf("hid mode=%u suspended=%u leds=%u commits=%u last_us=%u max_us=%u format_us=%u\n",
               profile.mode,profile.suspended,profile.leds,
               save_time.commits,save_time.last_us,save_time.max_us,windows.format_us);
        break;
    }
}

static void connected(iSLERBleIncoming *conn,uint32_t end)
{
    Link *l=&link_state;
    memset(l,0,sizeof *l);
    memset(&save_time,0,sizeof save_time);
    memset(&profile,0,sizeof profile);
    profile.mode=1;
    memset(frame,0,sizeof frame);
    l->conn=*conn;
    l->last=l->start=end;
    l->anchor=end+US((1+conn->link.offset)*1250);
    l->window=US(conn->link.window*1250);
    memset(&windows,0,sizeof windows);
    memset(&sleeps,0,sizeof sleeps);
    schedule_rx();
    sm_start(conn->random,conn->initiator);
    active=async_uart=1;
    closed=changes=last_reason=phase=0;
    uint32_t sample=end,progress=end;
    unsigned announce=1,part=DONE;
    while (!closed) {
        service_radio();
        if (closed) break;
        // Drain the console promptly and keep servicing SMP and P-256
        // synchronously. Once bonded, wake for the earlier of the next
        // button sample and the start of TX preparation.
        if (sm.phase==BONDED && !sleeps.fallback && !l->sm_len &&
            q_in==q_out && !KEY_UART_RFC) {
            uint32_t wake=l->anchor-US(plan.early);
            uint32_t button=sample+US(5000);
            if ((int32_t)(button-wake)<0) wake=button;
            idle_until(wake,ALARM24);
        }
        if ((int32_t)(l->anchor-NOW())<(int32_t)US(plan.early+300)) continue;
        input();
        if (l->sm_len) {
            byte p[65];
            unsigned n=l->sm_len;
            memcpy(p,l->sm_input,n);
            l->sm_len=0;
            sm_receive(p,n);
            wipe(p,sizeof p);
            progress=NOW();
            continue;
        }
        if (l->started && sm.phase==IDLE && !sm.requested && l->stage==PLAIN &&
            NOW()-end>US(180000)) {
            send_sdu(6,(byte[]){11,13},2);
            sm.requested=1;
        }
        if (sm.phase!=BONDED && NOW()-progress>US(sm.phase==FAILED ? 500000 : 30000000)) {
            closed=3; break;
        }
        if (NOW()-sample>US(5000)) {
            sample=NOW();
            button_sample(!funDigitalRead(KEY_PIN));
        }
        // Skip diagnostics when the foreground is busy.
        if (q_in-q_out<64 && (int32_t)(l->anchor-NOW())>(int32_t)US(2500)) {
            if (announce && l->started) {
                printf("connected interval=%u csa=%u\n",conn->link.interval,1+conn->csa2);
                announce=0;
            } else if (phase!=sm.phase) {
                phase=sm.phase;
                printf("pair state=%u ll=%u ctl=%x reason=%u\n",phase,l->stage,changes,last_reason);
            } else if ((int32_t)(l->anchor-NOW())>(int32_t)US(plan.early+4000) &&
                       (part!=DONE || NOW()-last_status>US(1500000))) {
                uint32_t begin=NOW();
                if (part==DONE) {
                    status();
                    part=SUMMARY;
                }
                diagnostics(part++);
                unsigned us=(NOW()-begin+59)/60;
                if (us>windows.format_us) windows.format_us=us;
            }
        }
    }
    active=0;
    flush_uart();
    printf("disconnected reason=%u\n",closed);
    for (unsigned i=SUMMARY;i<DONE;++i) diagnostics(i);
    wipe(l,sizeof *l);
    wipe(frame,sizeof frame);
    wipe(&sm,sizeof sm);
    encrypted=0;
}

static __HIGH_CODE uint32_t advertise(unsigned ch,iSLERBleIncoming *conn)
{
    static ISLER_BUF_ATTR byte adv[44]={0x60,33,0,0,0,0,0,0,
        2,1,6,3,0x19,0xc1,3,5,3,0x12,0x18,0x0f,0x18,
        13,9};
    memcpy(adv+23,KEY_NAME,12);
    static ISLER_BUF_ATTR byte rsp[24]={0x44,12,0,0,0,0,0,0,5,0x12,12,0,24,0};
    memcpy(adv+2,id.address,6);
    memcpy(rsp+2,id.address,6);
    iSLERBleSaved saved;
    uint32_t end=0;
    iSLERBleBeginAdvertising(&saved,ch,adv);
    iSLERLinkTX();
    if (iSLERBleWait(US(2000))==8) {
        uint32_t sent=NOW();
        LL->TXBUF=(uintptr_t)rsp;
        unsigned status=iSLERBleWait(US(590));
        uint32_t now=NOW(),gap=now-sent;
        const byte *p=(const byte *)LLE_BUF;
        if (status==2 && iSLERBleCRC()) {
            if (gap>=US(310) && gap<=US(345) && (p[0]&0x8f)==0x83 &&
                p[1]==12 && !memcmp(p+8,id.address,6)) {
                iSLERBlePublish();
                iSLERBleWait(US(800));
            } else if (gap>=US(470) && gap<=US(535) &&
                iSLERBleParseIncoming(conn,p,36,id.address,1,1)) end=now;
        }
    }
    iSLERBleEnd(&saved);
    return end;
}

int main(void)
{
    SystemInit();
    serial_init();
    stack_init();
    printf("\nopen " KEY_CHIP "\n");
    power_on();
    printf("started bonds=%u\n",id.bonded);
    iSLERInit(LL_TX_POWER_MINUS_10_DBM);
    idle_init();
#ifdef ISLER_RF20_CALIBRATION
    printf("open filter rf20=%x rf39=%x cached=%u\n",
           (unsigned)RF->RF20,(unsigned)RF->RXTUNE,(unsigned)tuneFilter);
#endif
    for (;;) {
        security_init();
        printf("advertising " KEY_NAME "\n");
        status();
        iSLERBleIncoming conn;
        uint32_t end=0;
        while (!end) {
            uint32_t t=NOW();
            for (unsigned ch=37;ch<=39 && !end;++ch) {
                end=advertise(ch,&conn);
                if (end && !peer_allowed(conn.random,conn.initiator)) end=0;
            }
            if (end) break;
            if (NOW()-last_status>US(1500000)) status();
            // Match the 32-unit WCH fast advertising interval plus advDelay.
            while (NOW()-t<US(20000+t%10001)) input();
        }
        connected(&conn,end);
    }
}
#endif
