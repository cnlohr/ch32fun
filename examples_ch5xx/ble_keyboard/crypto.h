/* Bluetooth Core Vol 3 H and Vol 6 E. Math uses MSB first. Packet fields
 * convert at the boundary. The device implementation supplies AES-128. */
#ifndef FUN_BLE_CRYPTO_H
#define FUN_BLE_CRYPTO_H
#include <stdint.h>
#include <string.h>
#include "p256-m.h"
typedef uint8_t byte;

static void wipe(void *data,unsigned n)
{
    volatile byte *p=data;
    while (n--) *p++=0;
}

static int same(const byte *a,const byte *b,unsigned n)
{
    volatile unsigned diff=0;
    while (n--) diff|=*a++ ^ *b++;
    return !diff;
}

static void reverse(byte *out,const byte *in,unsigned n)
{
    for (unsigned i=0;i<n;++i) out[i]=in[n-i-1];
}

static void aes128(const byte *key,const byte *in,byte *out);

static void dbl(byte *a)
{
    unsigned carry=0;
    for (int i=15;i>=0;--i) {
        unsigned v=2*a[i]+carry;
        carry=v>>8;
        a[i]=v;
    }
    a[15]^=(0u-carry)&0x87;
}

static void cmac(const byte *key,const byte *data,unsigned len,byte *out)
{
    byte sub[16]={0},x[16]={0};
    aes128(key,sub,sub);
    dbl(sub);
    while (len>16) {
        for (unsigned i=0;i<16;++i) x[i]^=*data++;
        aes128(key,x,x);
        len-=16;
    }
    if (len<16) {
        dbl(sub);
        x[len]^=0x80;
    }
    for (unsigned i=0;i<len;++i) x[i]^=data[i];
    for (unsigned i=0;i<16;++i) x[i]^=sub[i];
    aes128(key,x,out);
    wipe(sub,sizeof sub);
    wipe(x,sizeof x);
}

static void f4(const byte *u,const byte *v,const byte *x,byte z,byte *out)
{
    byte m[65];
    memcpy(m,u,32); memcpy(m+32,v,32); m[64]=z;
    cmac(x,m,sizeof m,out);
}

static void f5(const byte *dh,const byte *n1,const byte *n2,const byte *a1,const byte *a2,
               byte *mac,byte *ltk)
{
    static const byte salt[]={0x6c,0x88,0x83,0x91,0xaa,0xf5,0xa5,0x38,
                              0x60,0x37,0x0b,0xdb,0x5a,0x60,0x83,0xbe};
    byte t[16],m[53]={0,'b','t','l','e'};
    cmac(salt,dh,32,t);
    memcpy(m+5,n1,16); memcpy(m+21,n2,16);
    memcpy(m+37,a1,7); memcpy(m+44,a2,7);
    m[51]=1;
    cmac(t,m,sizeof m,mac);
    m[0]=1;
    cmac(t,m,sizeof m,ltk);
    wipe(t,sizeof t);
    wipe(m,sizeof m);
}

static void f6(const byte *mac,const byte *n1,const byte *n2,const byte *r,const byte *io,
               const byte *a1,const byte *a2,byte *out)
{
    byte m[65];
    memcpy(m,n1,16); memcpy(m+16,n2,16); memcpy(m+32,r,16);
    memcpy(m+48,io,3); memcpy(m+51,a1,7); memcpy(m+58,a2,7);
    cmac(mac,m,sizeof m,out);
    wipe(m,sizeof m);
}

// One ACL data PDU, 39-bit packet counter, 4-byte MIC. Empty LL polls
// have no MIC or counter. Never expose a failed decryption to the host.
static int ccm(const byte *key,const byte *iv,uint64_t count,int from_central,
               byte header,byte *data,unsigned n,int decrypt)
{
    if (count>>39 || !n || n>27) return 0;
    byte ctr[16]={1},x[16],stream[16],tag[4],plain[27];
    for (unsigned i=0;i<5;++i) ctr[1+i]=count>>(8*i);
    ctr[5]|=from_central ? 0x80 : 0;
    memcpy(ctr+6,iv,8);
    memcpy(x,ctr,16);
    x[0]=0x49; x[15]=n;
    aes128(key,x,x);
    x[1]^=1;
    x[2]^=header&0xe3;
    aes128(key,x,x);
    for (unsigned i=0;i<n;++i) {
        unsigned j=i&15;
        if (!j) {
            ++ctr[15];
            aes128(key,ctr,stream);
        }
        plain[i]=data[i]^(decrypt ? stream[j] : 0);
        x[j]^=plain[i];
        if (!decrypt) data[i]^=stream[j];
        if (j==15 || i+1==n) aes128(key,x,x);
    }
    ctr[15]=0;
    aes128(key,ctr,stream);
    for (unsigned i=0;i<4;++i) tag[i]=x[i]^stream[i];
    int ok=!decrypt || same(tag,data+n,4);
    if (!decrypt) memcpy(data+n,tag,4);
    else if (ok) memcpy(data,plain,n);
    wipe(plain,sizeof plain); wipe(stream,sizeof stream); wipe(x,sizeof x);
    return ok;
}

// AES-128 CTR_DRBG, no derivation function, no additional input.
// Instantiate with 32 bytes supplied over the wired provisioning link.
typedef struct { byte key[16],v[16]; uint32_t requests; } Generator;
static Generator rng;

static void next_block(byte *out)
{
    for (int i=15;i>=0 && !++rng.v[i];--i) {}
    aes128(rng.key,rng.v,out);
}

static void update_rng(const byte *seed)
{
    byte t[32];
    next_block(t); next_block(t+16);
    if (seed) for (unsigned i=0;i<32;++i) t[i]^=seed[i];
    memcpy(rng.key,t,16); memcpy(rng.v,t+16,16);
    wipe(t,sizeof t);
}

static void seed_rng(const byte *seed)
{
    wipe(&rng,sizeof rng);
    update_rng(seed);
    rng.requests=1;
}

int psa_generate_random(byte *p,size_t n)
{
    if (!rng.requests || rng.requests>=0x80000000u || n>65536) return -1;
    byte block[16];
    while (n) {
        next_block(block);
        unsigned chunk=n>16 ? 16 : n;
        memcpy(p,block,chunk);
        p+=chunk; n-=chunk;
    }
    update_rng(NULL);
    ++rng.requests;
    wipe(block,sizeof block);
    return 0;
}
#endif
