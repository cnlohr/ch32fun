#include <assert.h>
#include "iSLER_ble_link.h"

static const uint8_t request[] = {
    0xc5, 34, 1,2,3,4,5,0xc0, 6,7,8,9,10,0xc1,
    0x97,0xac,0x6a,0x15, 0xaa,0x55,0x12,
    2, 1,0, 16,0, 0,0, 100,0, 3,0,0,0,0, 0xeb
};

static int parse(iSLERBleLink *l, const uint8_t *p, size_t n)
{
    return iSLERBleConnect(l,p,n,request+2,request+8,1,1);
}

int main(void)
{
    iSLERBleLink link;
    assert(parse(&link,request,sizeof request));
    assert(link.access==0x156aac97 && link.crc==0x1255aa);
    assert(link.sca==7 && link.hop==11 && link.used==2 && link.interval==16);
    assert(!parse(NULL,request,36) && !parse(&link,NULL,36));
    for (size_t n=0;n<36;++n) assert(!parse(&link,request,n));
    assert(!parse(&link,request,37));
    assert(!iSLERBleConnect(&link,request,36,request+2,request+8,0,1));
    assert(!iSLERBleAccessValid(0x8e89bed6));
    assert(!iSLERBleAccessValid(0x8e89bed7));
    assert(!iSLERBleAccessValid(0x35353535));
    assert(!iSLERBleAccessValid(0xaaaaaaaa));
    assert(!iSLERBleAccessValid(0x156aac00));
    assert(!iSLERBleAccessValid(0xfc6aac97));

    const uint8_t invalid[][2] = {
        {0,0xe5}, {1,33}, {2,2}, {8,9}, {21,0}, {21,9}, {22,17},
        {24,5}, {25,13}, {27,2}, {28,9}, {29,13}, {30,0}, {30,1},
        {34,32}, {35,4}, {35,17}, {26,24} // timeout exactly 2*(1+latency)*interval
    };
    uint8_t p[36];
    for (size_t j=0;j<sizeof invalid/sizeof invalid[0];++j) {
        memcpy(p,request,sizeof p);
        p[invalid[j][0]]=invalid[j][1];
        assert(!parse(&link,p,sizeof p));
        assert(link.hop==11 && link.interval==16 && link.used==2);
    }
    uint8_t last=0;
    const uint8_t expected[]={1,0,1,1,0,1};
    for (unsigned i=0;i<6;++i) {
        assert(iSLERBleNextChannel(&link,&last)==expected[i]);
        assert(last==(i+1)*11%37);
    }
    memcpy(p,request,sizeof p);
    p[30]=0; p[31]=12; p[26]=23;
    assert(parse(&link,p,sizeof p));
    last=0;
    assert(iSLERBleNextChannel(&link,&last)==11);
    assert(iSLERBleNextChannel(&link,&last)==10);
    link.used=0;
    assert(iSLERBleNextChannel(&link,&last)==37);
    iSLERBleSequence seq={0};
    assert(iSLERBleDataHeader(&seq,1)==1);
    assert(iSLERBleAccept(&seq,1));
    assert(iSLERBleDataHeader(&seq,1)==5);
    assert(!iSLERBleAccept(&seq,5)); // Duplicate, but acknowledges previous reply.
    assert(iSLERBleDataHeader(&seq,1)==13);
    assert(iSLERBleAccept(&seq,13));
    assert(iSLERBleDataHeader(&seq,3)==11);

    iSLERBleIncoming incoming={0};
    memcpy(p,request,36);
    p[0]=0xa5; // public initiator, random advertiser, CSA #2
    assert(!iSLERBleParseIncoming(&incoming,p,36,request+8,1,0));
    assert(iSLERBleParseIncoming(&incoming,p,36,request+8,1,1));
    assert(!incoming.random && incoming.csa2 && !memcmp(incoming.initiator,p+2,6));
    assert(incoming.link.access==0x156aac97);
    p[0]=0xc5;
    assert(iSLERBleParseIncoming(&incoming,p,36,request+8,1,1));
    assert(incoming.random && !incoming.csa2);
    iSLERBleIncoming before=incoming;
    p[8]^=1;
    assert(!iSLERBleParseIncoming(&incoming,p,36,request+8,1,1));
    assert(!memcmp(&incoming,&before,sizeof incoming));
    // Bluetooth Core Vol 6 Part C, sample data 3.1 and 3.2.
    iSLERBleLink all={.access=0x8e89bed6,.map={255,255,255,255,31},.used=37};
    iSLERBleLink nine={.access=0x8e89bed6,.map={0,6,224,0,30},.used=9};
    const uint8_t full[]={25,20,6,21},sparse[]={23,9,34};
    for (unsigned i=0;i<4;++i) assert(iSLERBleChannel2(&all,i)==full[i]);
    for (unsigned i=0;i<3;++i) assert(iSLERBleChannel2(&nine,i+6)==sparse[i]);
    for (unsigned i=0;i<65536;++i)
        assert(iSLERBleUsed(&nine,iSLERBleChannel2(&nine,i)));
    assert(iSLERBleChannel2(&all,0)==iSLERBleChannel2(&all,(uint16_t)65536u));
    assert(iSLERBleChannel2(NULL,0)==37);
}
