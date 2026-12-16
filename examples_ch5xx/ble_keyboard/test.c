/* Bluetooth Core Vol 3 H Appendix D, Vol 6 Part C 1. */
#include <assert.h>
#include <stdio.h>
#include <CommonCrypto/CommonCryptor.h>
#include "crypto.h"
void service_radio(void) {}

#include "aes_soft.h"

static void test_aes(void)
{
    // Deterministic test inputs only. Check unaligned and in-place buffers.
    byte data[33]={0},ref[16],out[16];
    byte *key=data+1,*in=data+17;
    uint32_t x=1;
    for (unsigned trial=0;trial<4096;++trial) {
        if (trial) for (unsigned i=1;i<sizeof data;++i) {
            x=x*1664525u+1013904223u;
            data[i]=(byte)(x>>24);
        }
        size_t written=0;
        assert(CCCrypt(kCCEncrypt,kCCAlgorithmAES,kCCOptionECBMode,key,16,NULL,
                       in,16,ref,16,&written)==kCCSuccess && written==16);
        aes128(key,in,out);
        assert(same(out,ref,16));
        aes128(key,in,in);
        assert(same(in,ref,16));
    }
    puts("PASS software AES against CommonCrypto, 4096 blocks and in-place");
}

static void hex(byte *p,const char *s)
{
    while (*s) {
        unsigned x;
        assert(sscanf(s,"%2x",&x)==1);
        *p++=x;
        s+=2;
    }
}

static void vectors(void)
{
    byte a[7],b[7],u[32],v[32],n1[16],n2[16],r[16],mac[16],ltk[16],out[32],exp[32];
    hex(u,"20b003d2f297be2c5e2c83a7e9f9a5b9eff49111acf4fddbcc0301480e359de6");
    hex(v,"55188b3d32f6bb9a900afcfbeed4e72a59cb9ac2f19d7cfb6b4fdd49f47fc5fd");
    hex(n1,"d5cb8454d177733effffb2ec712baeab");
    hex(n2,"a6e8e7cc25a75f6e216583f7ff3dc4cf");
    f4(u,v,n1,0,out);
    hex(exp,"f2c916f107a9bd1cf1eda1bea974872d");
    assert(same(exp,out,16));
    hex(u,"ec0234a357c8ad05341010a60a397d9b99796b13b4f866f1868d34f373bfa698");
    hex(a,"0056123737bfce"); hex(b,"00a713702dcfc1");
    f5(u,n1,n2,a,b,mac,ltk);
    hex(exp,"2965f176a1084a02fd3f6a20ce636e206986791169d7cd23980522b594750a38");
    assert(same(mac,exp,16) && same(ltk,exp+16,16));
    hex(r,"12a3343bb453bb5408da42d20c2d0fc8");
    f6(mac,n1,n2,r,(byte[]){1,1,2},a,b,out);
    hex(exp,"e3c473989cd0e8c5d26c0b09da958f61");
    assert(same(exp,out,16));
    hex(ltk,"4c68384139f574d836bcf34e9dfb01bf");
    hex(u,"1302f1e0dfcebdac7968574635241302");
    reverse(v,u,16); aes128(ltk,v,mac);
    hex(exp,"99ad1b5226a37e3e058e3b8e27c2c666");
    assert(same(mac,exp,16));
    hex(v,"24abdcbaBebaafde");
    for (int c=0;c<=1;++c) {
        out[0]=6;
        assert(ccm(mac,v,0,c,3,out,1,0));
        hex(exp,c?"9fcda7f448":"a34c13a415");
        assert(same(out,exp,5));
        assert(!ccm(mac,v,0,!c,3,out,1,1));
        assert(!ccm(mac,v,1,c,3,out,1,1));
        assert(ccm(mac,v,0,c,7,out,1,1) && out[0]==6);
    }
    hex(out,"1700636465666768696a6b6c6d6e6f707131323334353637383930");
    hex(exp,"7a70d66415226df26b17839a060405596bd6564f796b5b9ce6ff32f75a6d33");
    assert(ccm(mac,v,1,1,0x0e,out,27,0) && same(out,exp,31));
    out[30]^=1;
    assert(!ccm(mac,v,1,1,0x0e,out,27,1) && same(out,exp,30));
    assert(!ccm(mac,v,1ull<<39,1,2,out,27,0));
    assert(!ccm(mac,v,1,1,2,out,28,0));
    seed_rng(u);
    byte sa[32],sb[32],pa[64],pb[64];
    assert(!p256_gen_keypair(sa,pa) && !p256_gen_keypair(sb,pb));
    assert(!p256_ecdh_shared_secret(u,sa,pb));
    assert(!p256_ecdh_shared_secret(v,sb,pa) && same(u,v,32));
    memset(pb,0,64);
    assert(p256_ecdh_shared_secret(u,sa,pb)!=0);
    puts("PASS P-256, invalid point, f4/f5/f6, SK, CCM in both directions, MIC failures");
}

#include "test_link.h"

int main(void)
{
    test_aes();
    vectors();
    exercise_link();
    return 0;
}
