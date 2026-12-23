#include <assert.h>
#include <stdio.h>
#include "keyboard.h"
#include "bond_store.h"

static uint8_t flash[SLOT1+SECTOR];
static unsigned erased;
static int fail_body;

static int store_read(uint32_t addr,void *dst,uint32_t n)
{
    assert(addr>=SLOT0 && addr+n<=sizeof flash);
    memcpy(dst,flash+addr,n);
    return 0;
}
static int store_erase(uint32_t addr)
{
    assert(addr==SLOT0 || addr==SLOT1);
    memset(flash+addr,0xff,SECTOR);
    ++erased;
    return 0;
}
static int store_write(uint32_t addr,const void *src,uint32_t n)
{
    if (fail_body && n==STORE_BYTES) return 1;
    assert(addr>=SLOT0 && addr+n<=sizeof flash);
    memcpy(flash+addr,src,n);
    return 0;
}

int main(void)
{
    KeyEntry e={0};
    assert(!key_digit(&e,'5'));
    e.waiting=1;
    for (unsigned i=0;i<6;++i) assert(!key_digit(&e,'0'+i));
    assert(key_digit(&e,'\n')==1 && e.value==12345 && !e.waiting);
    key_clear(&e);
    e.waiting=1;
    assert(key_digit(&e,'\n')<0 && !e.waiting);
    e.waiting=1;
    for (unsigned i=0;i<6;++i) assert(!key_digit(&e,'0'));
    assert(key_digit(&e,'0')<0);
    e.waiting=1;
    assert(key_digit(&e,'x')<0 && !e.waiting);
    KeyButton k={0};
    uint8_t p[8];
    assert(sizeof report_map==61);
    for (int i=0;i<8;++i) assert(!key_sample(&k,0,1,p));
    for (int i=0;i<8;++i) assert(!key_sample(&k,1,1,p));
    for (int i=0;i<3;++i) assert(!key_sample(&k,1,0,p));
    for (int i=0;i<2;++i) assert(!key_sample(&k,1,1,p));
    assert(key_sample(&k,1,1,p) && p[2]==4);
    assert(key_sample(&k,1,1,p)); // previous notification rejected
    k.sent=k.sample;
    assert(!key_sample(&k,1,1,p));
    for (int i=0;i<2;++i) assert(!key_sample(&k,1,0,p));
    assert(key_sample(&k,1,0,p) && !memcmp(p,(uint8_t[8]){0},8));
    assert(!key_sample(&k,0,0,p) && !k.ready);
    BondStore s;
    uint32_t token=47;
    assert(!store_open(&s));
    assert(!store_save(&s,0,&token,4) && !erased);
    memset(flash,0xff,sizeof flash);
    flash[SLOT1+SECTOR-1]=0;
    assert(!store_open(&s) && !erased);
    flash[SLOT1+SECTOR-1]=0xff;
    assert(store_open(&s));
    assert(!store_save(&s,STORE_BYTES-1,&token,4) && !erased);
    assert(store_save(&s,4,&token,4) && erased==1);
    assert(store_save(&s,4,&token,4) && erased==1);
    assert(store_open(&s) && s.bytes[1]==token && s.version==1);
    ++token;
    assert(store_save(&s,4,&token,4) && erased==2);
    assert(store_open(&s) && s.bytes[1]==token && s.version==2);
    ++token;
    fail_body=1;
    assert(!store_save(&s,4,&token,4));
#ifdef BOND_REFUSE_DAMAGED
    assert(!store_open(&s));
#else
    assert(store_open(&s) && s.bytes[1]==token-1 && s.version==2);
#endif
    flash[SLOT1+STORE_BYTES+4]^=1;
    assert(!store_open(&s));
#ifdef BOND_REFUSE_DAMAGED
    puts("PASS refuse damaged records when storing the next boot seed");
#else
    puts("PASS button, passkey input, occupied flash, readback, reboot, torn update and corruption");
#endif
}
