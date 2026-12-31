/* Synthetic central. All test keys originate in this test process.
 * Exercise the board code through its real fixed channels and queues. */
#ifndef DEVICE_TEST
#include <stdlib.h>
#include "keyboard.h"
#include "identity.h"
static void stop(const char *why) { (void)why; abort(); }
static void random_bytes(byte *p,unsigned n) { assert(!psa_generate_random(p,n)); }
#define US(t) (60u*(t))
#endif
static Identity stored;
static unsigned writes;
static void persist(void) { stored=id; ++writes; }
static void trace(unsigned a,unsigned b) { (void)a; (void)b; }
#define ISLER_BUF_ATTR
#include "security.h"
#include "profile.h"
#include "controller.h"

static Packet pop(Queue *q)
{
    assert(q->wr!=q->rd);
    return q->q[q->rd++%12];
}

static void read_sdu(unsigned cid,byte *p,unsigned expected)
{
    Queue *q=&link_state.host;
    Packet a=pop(q);
    assert(a.llid==2 && le16(a.data)==expected && le16(a.data+2)==cid);
    unsigned n=a.len-4;
    assert(n<=expected);
    memcpy(p,a.data+4,n);
    while (n<expected) {
        a=pop(q);
        assert(a.llid==1 && n+a.len<=expected);
        memcpy(p+n,a.data,a.len); n+=a.len;
    }
}

static void begin_test(void)
{
    memset(&link_state,0,sizeof link_state);
    memset(frame,0,sizeof frame);
    memset(&profile,0,sizeof profile);
    profile.mode=1;
    closed=0;
    security_init();
    sm_start(0,(byte[]){1,2,3,4,5,6});
}

static void encrypt_test(const byte *ltk)
{
    Link *l=&link_state;
    byte p[36]={3,23,3};
    random_bytes(p+13,12);
    deliver(p);
    assert(!closed && !encrypted && l->stage==STARTING);
    Packet a=pop(&l->ctrl);
    assert(a.len==13 && a.data[0]==4);
    byte skd[16],session[16];
    reverse(skd,a.data+1,8);
    reverse(skd+8,p+13,8);
    aes128(ltk,skd,session);
    assert(same(session,l->key,16));
    prepare_frame(0);
    assert(frame[0].start && frame[0].data[1]==1);
    l->stage=AWAIT_START;
    byte first[7]={3,5,6},dup[7];
    assert(ccm(session,l->iv,0,1,3,first+2,1,0));
    memcpy(dup,first,7);
    assert(authenticate(first,1));
    deliver(first);
    assert(encrypted && l->stage==ACTIVE);
    assert(authenticate(dup,0) && l->rx==1);
    prepare_frame(1);
    byte *tx=frame[1].data;
    assert(tx[1]==5 && l->tx==1);
    prepare_frame(1);
    assert(l->tx==1 && ccm(session,l->iv,0,0,3,tx+2,1,1) && tx[2]==6);
    assert(!authenticate((byte[]){3,5,0,0,0,0,0},1));
    assert(l->rx==1);
}

static void negative_tests(void)
{
    byte reply[65];
    begin_test();
    sm_receive((byte[]){1,1,0,9,12,2,2},7);
    assert(sm.phase==FAILED && !writes);
    begin_test();
    sm_receive((byte[]){1,1,0,9,16,2,2},7);
    sm_receive((byte[65]){12},65);
    assert(sm.phase==FAILED && !writes);
    begin_test();
    sm.phase=CONFIRM;
    sm.entry.waiting=1;
    sm_receive((byte[17]){3},17);
    for (unsigned i=0;i<6;++i) sm_digit('0');
    sm_digit('\n');
    read_sdu(6,reply,17);
    sm_receive((byte[17]){4},17);
    assert(sm.phase==FAILED && !writes);
    begin_test();
    sm.phase=DH_CHECK;
    sm_receive((byte[17]){13},17);
    assert(sm.phase==FAILED && !writes);
    begin_test();
    receive_control((byte[23]){3},23);
    assert(!encrypted && pop(&link_state.ctrl).data[0]==0x0d);
    receive_sdu(1,(byte[]){0},1);
    assert(closed && !writes);
    begin_test();
    receive_sdu(2,(byte[]){66,0,6,0},4);
    assert(closed && !writes);
    begin_test();
    link_state.event=65534;
    receive_control((byte[]){0,2,1,0,12,0,0,0,100,0,0,0},12);
    apply_updates();
    assert(!closed && link_state.set_times);
    link_state.event=0;
    apply_updates();
    assert(!link_state.set_times && link_state.anchor==US(1250) && link_state.conn.link.interval==12);
    puts("PASS rejected short keys, invalid point, bad confirm, bad DHKey check and malformed fragments");
}

#include "test_hid.h"

static void exercise_link(void)
{
    byte buf[69],key[32],pk[64],dh[32],na[16],nb[16],ca[16],cb[16],mac[16],ltk[16];
    random_bytes(id.address,6);
    id.address[5]|=0xc0;
    random_bytes(id.irk,16);
    negative_tests();
    begin_test();
    sm_receive((byte[]){1,1,0,5,16,2,2},7);
    assert(sm.phase==FAILED && !writes);
    begin_test();
    sm_receive((byte[]){1,3,0,9,16,2,2},7);
    assert(sm.phase==FAILED && !writes);
    begin_test();
    att_receive((byte[]){10,23,0},3);
    read_sdu(4,buf,5); assert(buf[0]==1 && buf[4]==5);
    att_receive((byte[]){18,IN_CFG,0,1,0},5);
    read_sdu(4,buf,5); assert(buf[4]==5 && !id.notify);
    att_receive((byte[]){16,1,0,255,255,0,40},7);
    read_sdu(4,buf,20); assert(buf[0]==17 && buf[1]==6 && buf[2]==1 && buf[4]==5);
    sm_receive((byte[]){1,1,0,9,16,3,3},7);
    read_sdu(6,buf,7);
    assert(same(buf,(byte[]){2,2,0,13,16,2,2},7));
    assert(!p256_gen_keypair(key,pk));
    buf[0]=65; buf[1]=0; buf[2]=6; buf[3]=0; buf[4]=12;
    reverse(buf+5,pk,32); reverse(buf+37,pk+32,32);
    receive_sdu(2,buf,27); receive_sdu(1,buf+27,27);
    assert(!link_state.sm_len);
    receive_sdu(1,buf+54,15);
    assert(link_state.sm_len==65);
    sm_receive(link_state.sm_input,65);
    link_state.sm_len=0;
    read_sdu(6,buf,65);
    assert(buf[0]==12);
    byte peer[64];
    reverse(peer,buf+1,32); reverse(peer+32,buf+33,32);
    assert(!p256_ecdh_shared_secret(dh,key,peer));
    // Synthetic fixed input, never used in firmware.
    const char *fixture="098765\n";
    for (unsigned bit=0;bit<20;++bit) {
        byte z=0x80|((98765u>>bit)&1);
        random_bytes(na,16);
        f4(pk,peer,na,z,ca);
        buf[0]=3; reverse(buf+1,ca,16);
        sm_receive(buf,17);
        if (!bit) while (*fixture) sm_digit(*fixture++);
        read_sdu(6,buf,17);
        assert(buf[0]==3);
        reverse(cb,buf+1,16);
        buf[0]=4; reverse(buf+1,na,16);
        sm_receive(buf,17);
        read_sdu(6,buf,17);
        assert(buf[0]==4);
        reverse(nb,buf+1,16);
        f4(peer,pk,nb,z,ca);
        assert(same(cb,ca,16));
    }
    byte a[7]={0,6,5,4,3,2,1},b[7]={1},r[16]={0};
    reverse(b+1,id.address,6);
    r[13]=1; r[14]=0x81; r[15]=0xcd;
    f5(dh,na,nb,a,b,mac,ltk);
    f6(mac,na,nb,r,(byte[]){9,0,1},a,b,ca);
    buf[0]=13; reverse(buf+1,ca,16);
    sm_receive(buf,17); read_sdu(6,buf,17);
    reverse(cb,buf+1,16);
    f6(mac,nb,na,r,(byte[]){13,0,2},b,a,ca);
    assert(same(ca,cb,16) && !writes);
    encrypt_test(ltk);
    read_sdu(6,buf,17); assert(buf[0]==8);
    read_sdu(6,buf,8); assert(buf[0]==9);
    assert(!writes && !ready());
    buf[0]=8; random_bytes(buf+1,16); sm_receive(buf,17);
    assert(!writes);
    sm_receive((byte[]){9,0,1,2,3,4,5,6},8);
    assert(writes==1 && secure() && !ready());
    att_receive((byte[]){18,IN_CFG,0,1,0},5);
    read_sdu(4,buf,1);
    assert(buf[0]==19 && ready() && writes==2);
    id=stored;
    begin_test();
    assert(!ready() && peer_allowed(0,(byte[]){1,2,3,4,5,6}));
    assert(!peer_allowed(0,(byte[]){1,2,3,4,5,7}));
    encrypt_test(ltk);
    assert(ready() && writes==2);
    byte priv[6]={0,0,0,0x94,0x81,0x70},hash[16],prand[16]={0};
    reverse(prand+13,priv+3,3);
    aes128(id.peer_irk,prand,hash);
    reverse(priv,hash+13,3);
    assert(peer_allowed(1,priv));
    priv[0]^=1;
    assert(!peer_allowed(1,priv));
    sm_receive((byte[]){1,1,0,9,16,2,2},7);
    read_sdu(6,buf,2);
    assert(buf[0]==5 && ready() && writes==2);
    for (unsigned off=0;off<sizeof report_map;off+=22) {
        att_receive((byte[]){12,23,0,LE(off)},5);
        unsigned n=sizeof report_map-off;
        if (n>22) n=22;
        read_sdu(4,buf,n+1);
        assert(buf[0]==13 && same(buf+1,report_map+off,n));
    }
    for (unsigned k=0;k<3;++k) button_sample(0);
    for (unsigned k=0;k<3;++k) button_sample(1);
    read_sdu(4,buf,11); assert(buf[0]==0x1b && buf[5]==4);
    for (unsigned k=0;k<3;++k) button_sample(0);
    read_sdu(4,buf,11); assert(buf[5]==0);
    receive_control((byte[]){1,3,0,0,0,0,0,0},8);
    apply_updates();
    assert(!closed && link_state.conn.link.used==2);
    puts("PASS SC passkey, 20 confirms, encrypted start, identity, reconnect and HID press/release");
    exercise_hid();
}
