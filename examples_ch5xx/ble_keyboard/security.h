/* One LE Secure Connections responder, passkey entry, one bonded peer.
 * The radio calls sm_receive only outside turnaround and only for full SDUs. */
enum PairPhase {
    IDLE, PUBLIC_KEY, CONFIRM, NONCE, DH_CHECK, WAIT_ENCRYPT, WAIT_IRK, WAIT_ID, BONDED, FAILED
};
typedef struct {
    enum PairPhase phase;
    byte priv[32], pub[64], peer[64], dh[32], a[7], b[7], io[3], keys_in, keys_out;
    byte ca[16],na[16],nb[16],ltk[16],peer_irk[16];
    KeyEntry entry;
    byte round,have_confirm,entered,requested;
} Pairing;
static Pairing sm;
static int encrypted;
static int closed;
static void send_sdu(unsigned cid,const byte *data,unsigned n);
static void trace(unsigned kind,unsigned value);

static void security_init(void)
{
    wipe(&sm,sizeof sm);
    encrypted=0;
    if (!id.bonded && p256_gen_keypair(sm.priv,sm.pub)) stop("P256 keygen");
}

static int peer_allowed(unsigned type,const byte *addr)
{
    if (!id.bonded) return 1;
    if (type==id.peer_id[0] && same(addr,id.peer_id+1,6)) return 1;
    // Core Vol 3 H 2.2.2. ah(k, prand), wire format hash || prand.
    if (!type || (addr[5]&0xc0)!=0x40 || same(id.peer_irk,(byte[16]){0},16)) return 0;
    byte r[16]={0},h[16];
    reverse(r+13,addr+3,3);
    aes128(id.peer_irk,r,h);
    reverse(r,h+13,3);
    return same(r,addr,3);
}

static void sm_start(unsigned type,const byte *addr)
{
    sm.a[0]=type;
    sm.b[0]=1;
    reverse(sm.a+1,addr,6);
    reverse(sm.b+1,id.address,6);
}

static void sm_fail(byte reason)
{
    trace(3,reason);
    wipe(&sm,sizeof sm);
    sm.phase=FAILED;
    send_sdu(6,(byte[]){5,reason},2);
}

static void sm_value(byte op,const byte *value)
{
    byte p[17]={op};
    reverse(p+1,value,16);
    send_sdu(6,p,sizeof p);
    wipe(p,sizeof p);
}

static void sm_continue(void)
{
    if (sm.phase!=CONFIRM || !sm.entered || !sm.have_confirm) return;
    byte z=0x80|((sm.entry.value>>sm.round)&1),cb[16];
    random_bytes(sm.nb,16);
    f4(sm.pub,sm.peer,sm.nb,z,cb);
    sm_value(3,cb);
    sm.have_confirm=0;
    sm.phase=NONCE;
}

static void sm_digit(byte c)
{
    if (!sm.entry.waiting) return;
    int result=key_digit(&sm.entry,c);
    if (result<0) sm_fail(1);
    if (result==1) {
        sm.entered=1;
        sm_continue();
    }
}

static void sm_check(const byte *check)
{
    byte r[16]={0},mac[16],exp[16],actual[16];
    for (unsigned i=0;i<3;++i) r[15-i]=sm.entry.value>>(8*i);
    key_clear(&sm.entry);
    f5(sm.dh,sm.na,sm.nb,sm.a,sm.b,mac,sm.ltk);
    wipe(sm.dh,sizeof sm.dh);
    f6(mac,sm.na,sm.nb,r,sm.io,sm.a,sm.b,exp);
    reverse(actual,check,16);
    if (!same(exp,actual,16)) sm_fail(11);
    else {
        f6(mac,sm.nb,sm.na,r,(byte[]){0x0d,0,2},sm.b,sm.a,exp);
        sm_value(13,exp);
        sm.phase=WAIT_ENCRYPT;
    }
    wipe(r,sizeof r); wipe(mac,sizeof mac); wipe(exp,sizeof exp); wipe(actual,sizeof actual);
}

static void sm_save(byte type,const byte *address)
{
    if (!encrypted || id.bonded || sm.phase!=WAIT_ID) { closed=21; return; }
    id.peer_id[0]=type;
    memcpy(id.peer_id+1,address,6);
    memcpy(id.peer_irk,sm.peer_irk,16);
    memcpy(id.ltk,sm.ltk,16);
    id.bonded=1;
    persist();
    wipe(&sm,sizeof sm);
    sm.phase=BONDED;
    trace(4,1);
}

// Called after the first authenticated encrypted LL_START_ENC_RSP.
static void sm_encrypted(void)
{
    if (id.bonded) {
        sm.phase=BONDED;
        return;
    }
    if (sm.phase!=WAIT_ENCRYPT) { closed=22; return; }
    if (sm.keys_out) {
        sm_value(8,id.irk);
        byte address[8]={9,1};
        memcpy(address+2,id.address,6);
        send_sdu(6,address,sizeof address);
    }
    if (sm.keys_in) sm.phase=WAIT_IRK;
    else {
        byte addr[6];
        reverse(addr,sm.a+1,6);
        sm.phase=WAIT_ID;
        sm_save(sm.a[0],addr);
    }
}

static void sm_receive(const byte *p,unsigned n)
{
    if (!n || sm.phase==FAILED) return;
    if (*p==5) { if (n==2) trace(5,p[1]); closed=23; return; }
    if (id.bonded) { send_sdu(6,(byte[]){5,5},2); return; }
    if (*p==1 && sm.phase==IDLE && n==7) {
        if (!(p[1]==0 || p[1]==1 || p[1]==4) || p[2] || (p[3]&11)!=9)
            return sm_fail(3);
        if (p[4]!=16) return sm_fail(6);
        sm.io[0]=p[3]; sm.io[1]=p[2]; sm.io[2]=p[1];
        sm.keys_in=p[5]&2;
        sm.keys_out=p[6]&2;
        if (!sm.keys_in && sm.a[0] && (sm.a[1]&0xc0)!=0xc0) return sm_fail(3);
        send_sdu(6,(byte[]){2,2,0,0x0d,16,sm.keys_in,sm.keys_out},7);
        sm.phase=PUBLIC_KEY;
        return;
    }
    if (*p==12 && sm.phase==PUBLIC_KEY && n==65) {
        static const byte debug_x[]={
            0x20,0xb0,0x03,0xd2,0xf2,0x97,0xbe,0x2c,0x5e,0x2c,0x83,0xa7,0xe9,0xf9,0xa5,0xb9,
            0xef,0xf4,0x91,0x11,0xac,0xf4,0xfd,0xdb,0xcc,0x03,0x01,0x48,0x0e,0x35,0x9d,0xe6};
        reverse(sm.peer,p+1,32); reverse(sm.peer+32,p+33,32);
        if (same(sm.pub,sm.peer,32) || same(debug_x,sm.peer,32)) return sm_fail(10);
        byte key[65]={12};
        reverse(key+1,sm.pub,32); reverse(key+33,sm.pub+32,32);
        send_sdu(6,key,sizeof key);
        sm.phase=CONFIRM;
        if (p256_ecdh_shared_secret(sm.dh,sm.priv,sm.peer)) return sm_fail(10);
        wipe(sm.priv,sizeof sm.priv);
        if (closed) return;
        sm.entry.waiting=1;
        printf("passkey requested\n");
        return;
    }
    if (*p==3 && n==17 && sm.phase==CONFIRM && !sm.have_confirm) {
        reverse(sm.ca,p+1,16);
        sm.have_confirm=1;
        sm_continue();
        return;
    }
    if (*p==4 && n==17 && sm.phase==NONCE) {
        byte ca[16];
        reverse(sm.na,p+1,16);
        f4(sm.peer,sm.pub,sm.na,0x80|((sm.entry.value>>sm.round)&1),ca);
        if (!same(ca,sm.ca,16)) return sm_fail(4);
        sm_value(4,sm.nb);
        sm.phase=++sm.round==20 ? DH_CHECK : CONFIRM;
        return;
    }
    if (*p==13 && n==17 && sm.phase==DH_CHECK) return sm_check(p+1);
    if (encrypted && *p==8 && n==17 && sm.phase==WAIT_IRK) {
        reverse(sm.peer_irk,p+1,16);
        if (same(sm.peer_irk,(byte[16]){0},16)) return sm_fail(10);
        sm.phase=WAIT_ID;
        return;
    }
    if (encrypted && *p==9 && n==8 && sm.phase==WAIT_ID && p[1]<=1 &&
        (!p[1] || (p[7]&0xc0)==0xc0)) return sm_save(p[1],p+2);
    sm_fail(10);
}
