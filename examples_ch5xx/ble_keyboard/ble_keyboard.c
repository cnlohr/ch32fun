/* CH592F open LE Secure Connections keyboard, no WCH stack or ISP archive. */
#include "port.h"
#ifdef DEVICE_TEST
#include "device_test.h"
#else
#include "iSLER_ble.h"
#include "security.h"
#include "profile.h"
#include "controller.h"

static unsigned active,changes,phase,last_reason;
static uint32_t last_status;
static void trace(unsigned kind,unsigned value)
{
    if (kind==1 && value<32) changes|=1u<<value;
    if (kind==3 || kind==5) last_reason=kind*256+value;
    if (kind==6) ++link_state.deliveries;
}

static void status(void)
{
    printf("state link=%u enc=%u auth=%u bonds=%u notify=%u ready=%u sc=%u store=%u\n",
           active,!!encrypted,!!secure(),id.bonded,!!subscribed(),!!ready(),!!secure(),nv.ok);
    last_status=NOW();
}

static void input(void)
{
    while (R8_UART0_RFC) sm_digit(R8_UART0_RBR);
}

static __HIGH_CODE void radio_event(void)
{
    Link *l=&link_state;
    iSLERBleLink *c=&l->conn.link;
    if ((uint32_t)(NOW()-l->last)>US(c->timeout*10000u) ||
        (!l->started && l->event>=6)) { closed=1; return; }
    unsigned ch=l->conn.csa2 ? iSLERBleChannel2(c,l->event) : iSLERBleNextChannel(c,&l->unmapped);
    unsigned candidate=l->seq.sn^l->pending;
    prepare_frame(candidate);
    if (closed) return;
    uint32_t start=l->anchor-US(900);
    while ((int32_t)(NOW()-start)<0) {}
    if ((int32_t)(NOW()-l->anchor)<(int32_t)(l->window+US(200))) {
        iSLERBleSaved saved;
        iSLERBleBegin(&saved,ch,frame[candidate].data);
        BB->ACCESSADDRESS1=c->access;
        BB->CRCINIT1=c->crc;
        iSLERLinkRX();
        unsigned result=iSLERBleWait(l->window+US(2200));
        uint32_t end=NOW();
        byte *p=(byte *)LLE_BUF;
        if (result==4 && iSLERBleCRC() && (p[0]&3) && p[1]<=31 &&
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
            l->anchor=end-US((10+wire)*8);
            l->window=0;
            l->last=end;
            ++l->hits;
            if (!fresh) ++l->dup;
            else if (p[1]) deliver(p);
        } else {
            iSLERBleEnd(&saved);
            ++l->miss;
            if (result==4) ++l->crc;
        }
    } else ++l->miss;
    ++l->event;
    l->anchor+=US(c->interval*1250);
    apply_updates();
}

void service_radio(void)
{
    if (active && !closed) {
        if ((int32_t)(NOW()-link_state.anchor)>=-(int32_t)US(2600)) radio_event();
        drain_uart();
    }
}

static void diagnostics(void)
{
    Link *l=&link_state;
    printf("pair state=%u ll=%u ctl=%x reason=%u\n",sm.phase,l->stage,changes,last_reason);
    printf("notify queued=%u ack=%u rx=%u miss=%u crc=%u dup=%u late=%u cancelled=%u\n",
           l->deliveries,l->acks,l->hits,l->miss,l->crc,l->dup,l->late,l->cancelled);
    printf("hid mode=%u suspended=%u leds=%u commits=%u last_us=%u max_us=%u\n",
           profile.mode,profile.suspended,profile.leds,
           save_time.commits,save_time.last_us,save_time.max_us);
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
    sm_start(conn->random,conn->initiator);
    active=async_uart=1;
    closed=changes=last_reason=phase=0;
    uint32_t sample=end,progress=end;
    unsigned announce=1;
    while (!closed) {
        service_radio();
        if (closed) break;
        if ((int32_t)(l->anchor-NOW())<(int32_t)US(2900)) continue;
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
            button_sample(!funDigitalRead(PB22));
        }
        // Skip diagnostics when the foreground is busy.
        if (q_in-q_out<64 && (int32_t)(l->anchor-NOW())>(int32_t)US(2500)) {
            if (announce && l->started) {
                printf("connected interval=%u csa=%u\n",conn->link.interval,1+conn->csa2);
                announce=0;
            } else if (phase!=sm.phase) {
                phase=sm.phase;
                printf("pair state=%u ll=%u ctl=%x reason=%u\n",phase,l->stage,changes,last_reason);
            } else if (NOW()-last_status>US(1500000)) {
                status();
                diagnostics();
            }
        }
    }
    active=0;
    flush_uart();
    printf("disconnected reason=%u\n",closed);
    diagnostics();
    wipe(l,sizeof *l);
    wipe(frame,sizeof frame);
    wipe(&sm,sizeof sm);
    encrypted=0;
}

static __HIGH_CODE uint32_t advertise(unsigned ch,iSLERBleIncoming *conn)
{
    static ISLER_BUF_ATTR byte adv[44]={0x60,33,0,0,0,0,0,0,
        2,1,6,3,0x19,0xc1,3,5,3,0x12,0x18,0x0f,0x18,
        13,9,'C','H','3','2','f','u','n',' ','O','p','e','n'};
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
    printf("\nopen CH592F\n");
    power_on();
    printf("started bonds=%u\n",id.bonded);
    iSLERInit(LL_TX_POWER_MINUS_10_DBM);
    for (;;) {
        security_init();
        printf("advertising CH32fun Open\n");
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
