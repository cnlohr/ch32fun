/* CH592F bridge between the host-independent security code and ch32fun. */
#include "ch32fun.h"
#include <stdio.h>
#include "ch5xx_flash.h"
#include "keyboard.h"
#include "crypto.h"
#define BOND_STORE_BASE 0x6e000
#define BOND_REFUSE_DAMAGED
#include "bond_store.h"

#define US(t) ((uint32_t)(t)*60u)
#define NOW() funSysTick32()
static void serial_init(void)
{
    funPinMode(PB22,GPIO_CFGLR_IN_PU);
    funPinMode(PB4,GPIO_CFGLR_IN_PU);
    funDigitalWrite(PB7,1);
    funPinMode(PB7,GPIO_CFGLR_OUT_2Mhz_PP);
    R16_UART0_DL=(FUNCONF_SYSTEM_CORE_CLOCK/8+57600)/115200;
    R8_UART0_FCR=(2<<6)|RB_FCR_TX_FIFO_CLR|RB_FCR_RX_FIFO_CLR|RB_FCR_FIFO_EN;
    R8_UART0_LCR=RB_LCR_WORD_SZ;
    R8_UART0_IER=RB_IER_TXD_EN;
    R8_UART0_DIV=1;
}

// Never spend a whole 7.5 ms connection interval printing a status line.
// The blocking path is only used outside a connection.
static byte serial_q[512];
static unsigned q_in,q_out,async_uart;
static void drain_uart(void)
{
    while (q_out!=q_in && R8_UART0_TFC<7)
        R8_UART0_THR=serial_q[q_out++ & 511];
}
static void flush_uart(void)
{
    while (q_in!=q_out) drain_uart();
    async_uart=0;
}

int _write(int file,const char *p,int n)
{
    (void)file;
    for (int i=0;i<n;++i) {
        if (async_uart) {
            if (q_in-q_out<sizeof serial_q) serial_q[q_in++ & 511]=p[i];
        } else {
            while (R8_UART0_TFC>=7) {}
            R8_UART0_THR=p[i];
        }
    }
    return n;
}

static void stop(const char *reason)
{
    flush_uart();
    for (;;) {
        printf("error %s\n",reason);
        Delay_Ms(2000);
    }
}

static void aes128(const byte *key,const byte *in,byte *out)
{
    volatile uint32_t *engine=(volatile uint32_t *)0x4000c300;
    uint32_t k[4],v[4];
    memcpy(k,key,16); memcpy(v,in,16);
    engine[0]=0x100;
    engine[0]=0;
    for (unsigned i=0;i<4;++i) engine[10+i]=k[i];
    for (unsigned i=0;i<4;++i) engine[6+i]=v[i];
    engine[0]=1;
    uint32_t t=NOW();
    while (engine[0]&1) if (NOW()-t>US(100)) stop("AES timeout");
    for (unsigned i=0;i<4;++i) v[i]=engine[6+i];
    memcpy(out,v,16);
    wipe(k,16); wipe(v,16);
}

static __HIGH_CODE int store_read(uint32_t addr,void *p,uint32_t n)
{
    if (addr<SLOT0 || addr>=SLOT1+SECTOR || n>SLOT1+SECTOR-addr) return 1;
    // CH592 code flash is transformed in the XIP window. A physical
    // erased page reads as FF only through the raw byte interface.
    ch5xx_flash_eeprom_read(addr,p,n);
    ch5xx_flash_rom_close();
    byte *data=p;
    for (unsigned i=0;i<n;++i) if (data[i]!=0xff) {
        memcpy(p,(const void *)(uintptr_t)addr,n);
        // The first page contains just the header, followed by raw FF.
        if (!(addr%SECTOR) && n==STORE_BYTES) {
            ch5xx_flash_eeprom_read(addr+sizeof(StoreHeader),data+sizeof(StoreHeader),n-sizeof(StoreHeader));
            ch5xx_flash_rom_close();
        }
        break;
    }
    return 0;
}

static __HIGH_CODE int store_write(uint32_t addr,const void *p,uint32_t n)
{
    if ((addr!=SLOT0 && addr!=SLOT1 && addr!=SLOT0+STORE_BYTES && addr!=SLOT1+STORE_BYTES)
        || n>STORE_BYTES || n%4) return 1;
    return ch5xx_flash_cmd_write(addr,(byte *)p,n);
}

static __HIGH_CODE int store_erase(uint32_t addr)
{
    if (addr!=SLOT0 && addr!=SLOT1) return 1;
    return ch5xx_flash_cmd_erase(addr,SECTOR);
}

#include "identity.h"
static BondStore nv;
static struct {
    unsigned commits,last_us,max_us;
} save_time;

static void random_bytes(byte *out,unsigned n)
{
    if (psa_generate_random(out,n)) stop("generator unavailable");
}

static void persist(void)
{
    uint32_t version=nv.version,begin=NOW();
    if (!store_save(&nv,0,&id,sizeof id)) stop("bond write");
    // Count only writes that advanced the generation. Keep all printing
    // out of the flash operation and the radio turnaround.
    if (nv.version!=version) {
        ++save_time.commits;
        save_time.last_us=(uint32_t)(NOW()-begin)/US(1);
        if (save_time.last_us>save_time.max_us) save_time.max_us=save_time.last_us;
    }
}

static __attribute__((unused)) void power_on(void)
{
    static const byte expected[]={0x66,0xe9,0x4b,0xd4,0xef,0x8a,0x2c,0x3b,
                                 0x88,0x4c,0xfa,0x59,0xca,0x34,0x2b,0x2e};
    byte x[32]={0},y[16];
    aes128(x,x,y);
    if (!same(y,expected,16)) stop("AES self test");
    byte session[]={0x99,0xad,0x1b,0x52,0x26,0xa3,0x7e,0x3e,0x05,0x8e,0x3b,0x8e,0x27,0xc2,0xc6,0x66};
    byte iv[]={0x24,0xab,0xdc,0xba,0xbe,0xba,0xaf,0xde};
    byte check[]={0x9f,0xcd,0xa7,0xf4,0x48};
    if (!ccm(session,iv,0,1,3,check,1,1) || check[0]!=6) stop("CCM self test");
    printf("open AES CCM ok\n");
    if (!store_open(&nv)) stop("unrecognized reserved sectors");
    if (nv.version) {
        memcpy(&id,nv.bytes,sizeof id);
        if (id.bonded>1 || id.notify>1 || id.boot_notify>1 || (id.address[5]&0xc0)!=0xc0 ||
            same(id.seed,(byte[32]){0},32)) stop("identity invalid");
        seed_rng(id.seed);
    } else {
        // Initial entropy comes from a local OS CSPRNG, never a timer.
        // The provisioning frame is consumed only on erased boards.
        printf("open seed required\n");
        while (!R8_UART0_RFC || R8_UART0_RBR!=0xd8) {}
        for (unsigned i=0;i<sizeof x;++i) {
            uint32_t start=NOW();
            while (!R8_UART0_RFC) if (NOW()-start>US(500000)) stop("short seed");
            x[i]=R8_UART0_RBR;
        }
        if (R8_UART0_LSR & RB_LSR_OVER_ERR) stop("serial overrun");
        if (same(x,(byte[32]){0},32)) stop("invalid seed");
        seed_rng(x);
        wipe(x,sizeof x);
        random_bytes(id.address,6);
        id.address[5]|=0xc0;
        random_bytes(id.irk,16);
    }
    // Commit the next boot's seed before using the current stream for BLE.
    random_bytes(id.seed,32);
    persist();
    printf("open boot generation=%u bonds=%u\n",(unsigned)nv.version,id.bonded);
}
