/* A single 1M ACL link. One exchange per event. Keep control traffic
 * separate so a pending ATT reply cannot interleave with the encryption
 * procedure. No DLE, pause procedure or change of PHY. */
#include "iSLER_ble_link.h"
enum { PLAIN, STARTING, AWAIT_START, ACTIVE };
typedef struct {
    byte llid,len,data[27];
} Packet;
typedef struct {
    Packet q[12];
    unsigned rd,wr;
} Queue;
typedef struct {
    iSLERBleIncoming conn;
    iSLERBleSequence seq;
    uint32_t anchor,last,window,start;
    uint16_t event,update_instant,map_instant;
    byte map[5],update[9],set_map,set_times,unmapped;
    byte pending,started,version,stage;
    byte key[16],iv[8];
    uint64_t tx,rx;
    Queue ctrl,host;
    byte assembly[69],used,sm_input[65],sm_len;
    unsigned hits,miss,dup,crc,late,deliveries,acks,cancelled;
} Link;
static Link link_state;

// Leave room for an ATT response. Retry a held transition on the next poll.
static int input_has_room(void)
{
    Queue *q=&link_state.host;
    return q->wr-q->rd<sizeof q->q/sizeof q->q[0]-1;
}

static int input_packet(const Packet *p)
{
    return p->llid==2 && p->len==15 && le16(p->data)==11 && le16(p->data+2)==4 &&
           p->data[4]==0x1b && (le16(p->data+5)==INPUT || le16(p->data+5)==BOOT_INPUT);
}

// Remove only unstaged keyboard notifications. An encrypted frame already
// owned by the link must retain its bytes and counter through any retries.
static int cancel_queued_input(void)
{
    Queue *q=&link_state.host;
    unsigned dst=q->rd,count=sizeof q->q/sizeof q->q[0];
    for (unsigned src=q->rd;src!=q->wr;++src) {
        Packet *p=&q->q[src%count];
        if (input_packet(p)) continue;
        if (src!=dst) q->q[dst%count]=*p;
        ++dst;
    }
    unsigned dropped=q->wr-dst;
    link_state.cancelled+=dropped;
    while (q->wr!=dst) {
        --q->wr;
        wipe(&q->q[q->wr%count],sizeof(Packet));
    }
    return dropped!=0;
}

static void push(Queue *q,byte llid,const byte *p,unsigned n)
{
    if (n>27 || q->wr-q->rd>=12) { closed=31; return; }
    Packet *next=&q->q[q->wr++%12];
    next->llid=llid; next->len=n;
    memcpy(next->data,p,n);
}

static void control(const byte *p,unsigned n)
{
    push(&link_state.ctrl,3,p,n);
}

static void send_sdu(unsigned cid,const byte *data,unsigned n)
{
    if (n>65) { closed=32; return; }
    byte sdu[69]={LE(n),LE(cid)};
    memcpy(sdu+4,data,n);
    for (unsigned off=0;off<n+4;off+=27) {
        unsigned m=n+4-off;
        push(&link_state.host,off ? 1 : 2,sdu+off,m>27 ? 27 : m);
    }
    wipe(sdu,sizeof sdu);
}

static void receive_sdu(unsigned llid,const byte *p,unsigned n)
{
    Link *l=&link_state;
    byte *a=l->assembly;
    if ((llid==2 && (l->used || n<4)) || (llid==1 && !l->used) ||
        n>sizeof l->assembly-l->used) { closed=33; return; }
    memcpy(a+l->used,p,n);
    l->used+=n;
    unsigned size=le16(a),cid=le16(a+2);
    if (size>65 || l->used>size+4) { closed=34; return; }
    if (l->used<size+4) return;
    l->used=0;
    if (cid==4) att_receive(a+4,size);
    if (cid==6 && size) {
        if (l->sm_len) { closed=35; return; }
        memcpy(l->sm_input,a+4,size);
        l->sm_len=size;
    }
    if (cid==5 && size>=4 && a[4]!=1)
        send_sdu(5,(byte[]){1,a[5],2,0,0,0},6);
    wipe(a,sizeof l->assembly);
}

static void start_encryption(const byte *p)
{
    Link *l=&link_state;
    if (l->stage!=PLAIN || l->used) { closed=36; return; }
    if ((!id.bonded && sm.phase!=WAIT_ENCRYPT) || !same(p+1,(byte[10]){0},10)) {
        control((byte[]){0x0d,6},2);
        return;
    }
    byte reply[13]={4},skd[16],block[16];
    random_bytes(reply+1,12);
    memcpy(skd,p+11,8); memcpy(skd+8,reply+1,8);
    memcpy(l->iv,p+19,4); memcpy(l->iv+4,reply+9,4);
    reverse(block,skd,16);
    aes128(id.bonded ? id.ltk : sm.ltk,block,l->key);
    l->stage=STARTING;
    control(reply,13);
    control((byte[]){5},1);
}

static void receive_control(const byte *p,unsigned n)
{
    Link *l=&link_state;
    byte op=*p;
    trace(1,op);
    if (op==2 && n==2) { closed=0x100+p[1]; return; }
    if (l->stage==AWAIT_START) {
        if (op!=6 || n!=1) { closed=37; return; }
        l->stage=ACTIVE;
        encrypted=1;
        control((byte[]){6},1);
        sm_encrypted();
        return;
    }
    if (l->stage==STARTING) { closed=38; return; }
    switch (op) {
    case 0: {
        if (n!=12 || l->set_times) { closed=39; break; }
        unsigned interval=le16(p+4),latency=le16(p+6),timeout=le16(p+8);
        if (interval<6 || interval>3200 || !p[1] || p[1]>8 || p[1]>=interval ||
            le16(p+2)>interval || latency>499 || timeout<10 || timeout>3200 ||
            timeout*4<=(1+latency)*interval || (uint16_t)(le16(p+10)-l->event)>32767) {
            closed=40; break;
        }
        memcpy(l->update,p+1,9);
        l->update_instant=le16(p+10); l->set_times=1;
        break;
    }
    case 1:
        if (n!=8 || (p[5]&0xe0) || l->set_map ||
            (uint16_t)(le16(p+6)-l->event)>32767) { closed=41; break; }
        memcpy(l->map,p+1,5);
        l->map_instant=le16(p+6); l->set_map=1;
        break;
    case 3: if (n==23) start_encryption(p); else closed=42; break;
    case 7: case 9: case 13: case 17: case 19: break;
    case 8:
        if (n==9) control((byte[]){9,p[1]&0x11,0x40,0,0,0,0,0,0},9);
        break;
    case 12:
        if (!l->version) control((byte[]){12,9,0xff,0xff,1,0},6);
        l->version=1;
        break;
    case 18: control((byte[]){19},1); break;
    default: control((byte[]){7,op},2); break;
    }
}

// Run parameter updates and TX preparation outside the radio turnaround.
// Avoid copying these paths into SRAM when LTO inlines small functions.
static __attribute__((noinline)) void apply_updates(void)
{
    Link *l=&link_state;
    iSLERBleLink *c=&l->conn.link;
    if (l->set_map && l->map_instant==l->event) {
        memcpy(c->map,l->map,5);
        c->used=0;
        for (unsigned i=0;i<37;++i) c->used+=iSLERBleUsed(c,i);
        if (c->used<2) closed=43;
        l->set_map=0;
    }
    if (l->set_times && l->update_instant==l->event) {
        byte *u=l->update;
        l->window=US(u[0]*1250);
        l->anchor+=US(le16(u+1)*1250);
        c->interval=le16(u+3); c->latency=le16(u+5); c->timeout=le16(u+7);
        l->set_times=0;
    }
}

// A prepared nonempty packet owns its packet counter until acknowledged.
// Empty replies may be filled on a later event while waiting for a retry.
typedef struct {
    byte data[36];
    byte valid,start,report;
    byte pad;
} Frame;
static ISLER_BUF_ATTR Frame frame[2];

static __attribute__((noinline)) void prepare_frame(unsigned sn)
{
    Link *l=&link_state;
    Frame *f=&frame[sn];
    if (f->valid) return;
    byte *p=f->data;
    p[0]=1; p[1]=0;
    f->start=f->report=0;
    Queue *q=&l->ctrl;
    if (q->rd==q->wr && (l->stage==PLAIN || l->stage==ACTIVE)) q=&l->host;
    if (q->rd==q->wr) return;
    Packet *next=&q->q[q->rd++%12];
    p[0]=next->llid; p[1]=next->len;
    memcpy(p+2,next->data,p[1]);
    f->start=p[0]==3 && p[2]==5;
    f->report=input_packet(next);
    if (encrypted) {
        if (!ccm(l->key,l->iv,l->tx++,0,p[0],p+2,p[1],0)) closed=44;
        p[1]+=4;
    }
    f->valid=1;
    wipe(next,sizeof *next);
}

static int authenticate(byte *p,int fresh)
{
    Link *l=&link_state;
    if (!p[1]) return (p[0]&3)==1;
    if (l->stage<AWAIT_START) return p[1]<=27;
    if (p[1]<5 || p[1]>31 || (!fresh && !l->rx)) return 0;
    unsigned len=p[1]-4;
    if (!ccm(l->key,l->iv,l->rx-!fresh,1,p[0],p+2,len,1)) return 0;
    if (fresh) ++l->rx;
    p[1]=len;
    return 1;
}

// The radio has stopped before delivery. Keep LL and ATT dispatch in
// flash even under LTO instead of inlining them into the RAM turnaround.
static __attribute__((noinline)) void deliver(const byte *p)
{
    unsigned llid=p[0]&3;
    if (llid==3) receive_control(p+2,p[1]);
    else if (link_state.stage==PLAIN || link_state.stage==ACTIVE)
        receive_sdu(llid,p+2,p[1]);
    else closed=45;
}
