/* 
	iSLER header for the CH570, 571, 572, 573, 582, 583, 584, 585, 591, 592

	For basic RF functionality on supported WCH chips.

		#define ACCESS_ADDRESS 0x8E89BED6 // the "BED6" address for BLE advertisements

		// Initialize the iSLER engine, with the TX power.
		iSLERInit(LL_TX_POWER_0_DBM);

		// TX packets
		iSLERTX(ACCESS_ADDRESS, txbuf, sizeof(txbuf), adv_channels[c], PHY_1M);

	To receive packets, you can either:

		#define ISLER_CALLBACK_RX iSLERRXCallback
		#define ISLER_CALLBACK_TX iSLERTXCallback

		void iSLERRXCallback()
		{
			if( !iSLERCRCOK() ) return;

			uint8_t *frame = (uint8_t*)LLE_BUF;
			int rssi = iSLERRSSI();

			// Do stuff
		}

		void iSLERTXCallback()
		{
			// TX is done, continue using the radio
		}

	Or, just poll on rx_ready, whenever it's set you can read the packet.

		iSLERRX(ACCESS_ADDRESS, 37, PHY_1M);
		while(!rx_ready);
		// Receive packet code.

	Note about access addresses:
		* The value must not be the access address for any existing LL
			connection on this device.
		* The value must not be the access address for any enabled
			periodic advertising train.
		* The value must have no more than six successive 1s or 0s.
		* The value must not be the access address for any advertising
			channel packets.
		* The value must not be a sequence that differs from the access
			address of advertising physical channel packets by only 1 bit.
		* All four octets for the value must not be equal.
		* The value must have a minimum of two transitions in the most
			significant 6 bits.
		Source: https://www.mathworks.com/help/bluetooth/ug/bluetooth-packet-structure.html

*/

#ifndef CH32FUN_ISLER_H
#define CH32FUN_ISLER_H

// Experimental CH592 startup profile. Enable explicitly in funconfig.h.
// This changes system power settings. Select once at boot, before interrupts,
// and power-cycle before changing profiles. The dBm rating is nominal.
#if defined(CH591_CH592) && MCU_PACKAGE == 2 && defined(FUNCONF_ISLER_CH592_HIGH_POWER) && FUNCONF_ISLER_CH592_HIGH_POWER
#define ISLER_CH592_POWER_9_DBM 0xbfu
#endif

// 2025-12-25 function rename.
#define RFCoreInit iSLERInit
#define Frame_TX   iSLERTX
#define Frame_RX   iSLERRX
#define ReadRSSI   iSLERRSSI

#ifdef ISLER_CALLBACK
#warning "ISLER_CALLBACK is deprecated, use ISLER_CALLBACK_RX"
#define ISLER_CALLBACK_RX ISLER_CALLBACK
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

// define the linker section where the "highcode" functions live
// on ch5xx this is a section of RAM for quicker execution,
// but for example in funcongif.h
//  #define FUNCONF_ISLER_FUNCTION_SECTION ".manual_ram"
// you can put it where you want
#if defined(FUNCONF_ISLER_FUNCTION_SECTION)
#ifdef __HIGH_CODE
#undef __HIGH_CODE
#endif
#define __HIGH_CODE __attribute__( ( section( FUNCONF_ISLER_FUNCTION_SECTION ) ) )
#elif defined(CH571_CH573)
// HIGH_CODE doesn't work for CH571/3
#ifdef __HIGH_CODE
#undef __HIGH_CODE
#endif
#define __HIGH_CODE
#elif !defined(__HIGH_CODE)
#define __HIGH_CODE
#endif

// Define the linker attributes for buffers
// These need to be 4-byte aligned
// For some chips, notably the CH571/3,
// these also need to be in a DMA safe section of RAM
// Note: the stack is *usually* in the DMA safe region (above 0x20004000)

#ifdef FUNCONF_ISLER_BUFFER_SECTION
#define ISLER_BUFFER_SECTION FUNCONF_ISLER_BUFFER_SECTION
#elif defined(CH571_CH573)
#define ISLER_BUFFER_SECTION ".dma_safe"
#endif

#if defined(ISLER_BUFFER_SECTION)
#define ISLER_BUF_ATTR __attribute__((aligned(4))) __attribute__((section(ISLER_BUFFER_SECTION)))
#else
#define ISLER_BUF_ATTR __attribute__((aligned(4)))
#endif

#ifndef __INTERRUPT // for v208
#define __INTERRUPT __attribute__((interrupt))
#endif

#define LL_RX              0x01
#define LL_TX              0x02
#define LL_STOP            0x08
#define LL_AUTO            0x01

// common fields
#define CTRL_CFG           BB0
#define CRCINIT1           BB1
#define LLSTATUS           LL2
#define LLINT_EN           LL3
#define CTRL_MOD           LL20
#define TXTUNE_CTRL        RF14
#define TXCTUNE_CO_CTRL    RF36
#define TXCTUNE_GA_CTRL    RF37
#define RXTUNE             RF39
#define TXCTUNE_CO         RF40
#define TXCTUNE_GA         RF50
#define BBSTATUS           BB14

// chip specific fields
#ifdef CH570_CH572
#define CRCPOLY1           BB2
#define ACCESSADDRESS1     BB3
#define CTRL_TX            BB13
#define CRCINIT2           BB22
#define CRCPOLY2           BB23
#define ACCESSADDRESS2     BB24
#define ISLER_TMR0         LL25 // 5 count down timers, at 2MHz.
#define INT_ISLER_TMR0     (1 << 17)
#define ISLER_TMR1         LL26
#define INT_ISLER_TMR1     (1 << 18)
#define ISLER_TMR2         LL27
#define INT_ISLER_TMR2     (1 << 19)
#define ISLER_TMR3         LL28
#define INT_ISLER_TMR3     (1 << 20)
#define ISLER_TMR4         LL29
#define INT_ISLER_TMR4     (1 << 21)
#define TXBUF              LL30
#define RXBUF              LL31
#define CTRL_MOD_RFSTOP    0xfffff8ff
#define DEVSETMODE_ON      ((BB->CTRL_CFG & 0xfffcffff) | 0x20000)
#define DEVSETMODE_OFF     ((BB->CTRL_CFG & 0xfffcffff) | 0x10000)
#define DEVMODE_TUNE       0x0558
#define DEVMODE_TX         0x0258
#define DEVMODE_RX         0x0158
#define CTRL_CFG_PHY_1M    ((BB->CTRL_CFG & 0xfffffcff) | 0x100)
#define CTRL_CFG_PHY_2M    (BB->CTRL_CFG & 0xfffffcff)
#define LL_STATUS_TX       0x20000
#define CTRL_CFG_START_TX  0x1000000
#elif defined(CH571_CH573)
#define TXBUF 		       DMA4
#define ACCESSADDRESS1     BB2
// BB->CTRL_TX:
// [26:21] = TX postfix dead time (us)
// [20:16] = TX postfix 0 carrier time (us)
// [11:9] = TX prefix 0 carrier time (us)
// [8:4] = TX dead carrier time (us)
// [3] not sure, maybe also dead carrier +1 us??  
// [2] = no apparent effect
#define CTRL_TX            BB11
#define RSSI               BB12 // ? couldn't find it, not sure
// This may be the same on all chips, but only confirmed on ch571/3 so far
#define BBINT_EN           BB13
#define ISLER_TMR0         LL24
#define INT_ISLER_TMR0     (1 << 14)
#define ISLER_TMR1         LL25
#define INT_ISLER_TMR1     (1 << 15)
// Registers LL26 - LL31 appear to be hardwired zero
// Writing seems harmless and simplifies the code flow
#define RXBUF              LL29
#define RFEND_TXCTUNE_INIT 0x180000
#define CTRL_MOD_RFSTOP    0xfffffff8
#define DEVMODE_TUNE       0x5d
#define DEVMODE_TX         0x5a
#define DEVMODE_RX         0x59
#define CTRL_CFG_PHY_1M    (BB->CTRL_CFG | 0x10000000)
#define LL_STATUS_TX       0x20000
#define CTRL_CFG_START_TX  (BB->CTRL_CFG & 0xefffffff)
#elif defined(CH582_CH583)
#define ACCESSADDRESS1     BB2
#define CTRL_TX            BB11
#define RSSI               BB12
#define ISLER_TMR0         LL25 // 3 count down timers, at 2MHz.
#define INT_ISLER_TMR0     (1 << 13)
#define ISLER_TMR1         LL26
#define INT_ISLER_TMR1     (1 << 14)
#define ISLER_TMR2         LL27
#define INT_ISLER_TMR2     (1 << 15)
#define TXBUF              LL28
#define RXBUF              LL29
#define RFEND_TXCTUNE_INIT 0x880000
#define CTRL_TX_TXPOWER    0x80010e78
#define CTRL_MOD_RFSTOP    0xfffffff8
#define DEVSETMODE_ON      ((BB->CTRL_CFG & 0xfffffe7f) | 0x100)
#define DEVSETMODE_OFF     ((BB->CTRL_CFG & 0xfffffe7f) | 0x80)
#define DEVMODE_TUNE       0x00dd
#define DEVMODE_TX         0x00da
#define DEVMODE_RX         0x00d9
#define CTRL_CFG_PHY_1M    ((BB->CTRL_CFG & 0xffff0fff) | 0x1000)
#define CTRL_CFG_PHY_2M    (BB->CTRL_CFG & 0xffff0fff)
#define CTRL_CFG_PHY_CODED ((BB->CTRL_CFG & 0xffff0fff) | 0x2000)
#define LL_STATUS_TX       0x2000
#define CTRL_CFG_START_TX  0x800000
#elif (defined(CH584_CH585) || defined(CH591_CH592))
#define ACCESSADDRESS1     BB2
#define CTRL_TX            BB11
#define RSSI               BB12
#define ISLER_TMR0         LL25
#define INT_ISLER_TMR0     (1 << 17)
#define ISLER_TMR1         LL26
#define INT_ISLER_TMR1     (1 << 18)
#define ISLER_TMR2         LL27
#define INT_ISLER_TMR2     (1 << 19)
#define ISLER_TMR3         LL28
#define INT_ISLER_TMR3     (1 << 20)
#define ISLER_TMR4         LL29
#define INT_ISLER_TMR4     (1 << 21)
#define TXBUF              LL30
#define RXBUF              LL31
#define CTRL_MOD_RFSTOP    0xfffff8ff
#define DEVSETMODE_ON      ((BB->CTRL_CFG & 0xfffffcff) | 0x280)
#define DEVSETMODE_OFF     ((BB->CTRL_CFG & 0xfffffcff) | 0x100)
#define DEVMODE_TUNE       0x0558
#define DEVMODE_TX         0x0258
#define DEVMODE_RX         0x0158
#define CTRL_CFG_PHY_1M    (BB->CTRL_CFG & 0xffffff7f)
#define CTRL_CFG_PHY_2M    (BB->CTRL_CFG | 0x80)
#define LL_STATUS_TX       0x20000
#define CTRL_CFG_START_TX  0x800000
#elif defined(CH32V20x)
#define CH32V208
#define ACCESSADDRESS1     BB2
#define CTRL_TX            BB11
#define RSSI               BB12
#define ISLER_TMR0         LL25 // 3 count down timers, at 2MHz.
#define INT_ISLER_TMR0     (1 << 13)
#define ISLER_TMR1         LL26
#define INT_ISLER_TMR1     (1 << 14)
#define ISLER_TMR2         LL27
#define INT_ISLER_TMR2     (1 << 15)
#define TXBUF              LL28
#define RXBUF              LL29
#define RFEND_TXCTUNE_INIT 0x100000
#define CTRL_TX_TXPOWER    0x80010ec8
#define CTRL_MOD_RFSTOP    0xfffffff8
#define DEVSETMODE_ON      ((BB->CTRL_CFG & 0xfffffe7f) | 0x100)
#define DEVSETMODE_OFF     ((BB->CTRL_CFG & 0xfffffe7f) | 0x80)
#define DEVMODE_TUNE       0x5d
#define DEVMODE_TX         0x5a
#define DEVMODE_RX         0x59
#define CTRL_CFG_PHY_1M    ((BB->CTRL_CFG & 0xffff0fff) | 0x1000)
#define CTRL_CFG_PHY_2M    (BB->CTRL_CFG & 0xffff0fff)
#define CTRL_CFG_PHY_CODED ((BB->CTRL_CFG & 0xffff0fff) | 0x2000)
#define LL_STATUS_TX       0x2000
#define CTRL_CFG_START_TX  0x800000
#else
#error "MCU_TARGET selected in Makefile is not supported"
#endif

// Keep the original LL->TMRn shorthand where it doesn't shadow an MCU
// timer peripheral. New code should use LL->ISLER_TMRn on all targets.
#ifndef TMR0
#define TMR0 ISLER_TMR0
#endif
#ifndef TMR1
#define TMR1 ISLER_TMR1
#endif
#if defined(ISLER_TMR2) && !defined(TMR2)
#define TMR2 ISLER_TMR2
#endif
#if defined(ISLER_TMR3) && !defined(TMR3)
#define TMR3 ISLER_TMR3
#endif
#if defined(ISLER_TMR4) && !defined(TMR4)
#define TMR4 ISLER_TMR4
#endif

#ifdef CH32V208
#define BB_BASE  (0x40024100) // Baseband, digital part of the PHY
#define LL_BASE  (0x40024200) // Link Layer, MAC
#define RF_BASE  (0x40025000) // Radio frontend, analog part of the PHY
#else
#define DMA_BASE (0x4000c000)
#define BB_BASE  (0x4000c100)
#define LL_BASE  (0x4000c200)
#define RF_BASE  (0x4000d000)
#endif

#define DMA ((DMA_Type *) DMA_BASE)
#define BB  ((BB_Type *)  BB_BASE)
#define LL  ((LL_Type *)  LL_BASE)
#define RF  ((RF_Type *)  RF_BASE)

#ifdef CH571_CH573
typedef struct {
	volatile uint32_t DMA0;
	volatile uint32_t DMA1;
	volatile uint32_t DMA2;
	volatile uint32_t DMA3;
	volatile uint32_t DMA4;
	volatile uint32_t DMA5;
	volatile uint32_t DMA6;
	volatile uint32_t DMA7;
} DMA_Type;
#endif

typedef struct {
	// bits 0..5 = Channel
	// bit 6 = disable whitening.
	// bit 8 = 1 during normal TX/operation, but clearing does not affect TX.  Note: 0 at reset, set in software.
	// bit 9 = settable, but unknown effect.
	// bit 10 = 1 during normal TX/operation, but clearing does not affect TX.  Note: 1 at reset, not touched in software.
	// bit 16 = cleared by firmware upon TX, but does not seem to have an effect on the TX.
	// bit 17 = settable, but unknown effect
	// bit 20 = settable, but unknown effect.
	// bit 24 = set at end of tx routine
	// bit 29-31 = settable, but unknown effect.
	volatile uint32_t BB0; // CTRL_CFG
	volatile uint32_t BB1; // CRCINIT1
	volatile uint32_t BB2; // ch570/2: CRCPOLY1, [ch582/3 ch591/2]: ACCESSADDRESS1
	volatile uint32_t BB3; // ch570/2 ACCESSADDRESS1
	volatile uint32_t BB4;
	volatile uint32_t BB5;
	volatile uint32_t BB6;
	volatile uint32_t BB7;
	volatile uint32_t BB8;
	volatile uint32_t BB9;
	volatile uint32_t BB10;
	volatile uint32_t BB11; // ch582/3, ch584/5, ch591/2: CTRL_TX
	volatile uint32_t BB12;

	// default, pre TX is a4000009
	// bit 0: Set normally, but cleared in software when TXing (maybe a ready bit?)
	// bit 1: Unset normally, but cleared anyway by software when TXing (maybe a fault bit?)
	// bit 2: Disables TX.
	// bit 4: Normally 0, but, if set to 1, seems to increase preamble length.
	// bit 8: Normally 0, but, if set, no clear effect.
	// bit 9: Normally 0, but, if set, no clear effect.
	// bits 24-30: TX Power.  Normally 0xA4
	// Oddly, bit 31 seems to maybe be always set.
	volatile uint32_t BB13; // ch570/2: CTRL_TX
	volatile uint32_t BB14;
	volatile uint32_t BB15;
	volatile uint32_t BB16;
	volatile uint32_t BB17;
	volatile uint32_t BB18;
	volatile uint32_t BB19;
	volatile uint32_t BB20;
	volatile uint32_t BB21;
	volatile uint32_t BB22; // ch570/2: CRCINIT2
	volatile uint32_t BB23; // ch570/2: CRCPOLY2
	volatile uint32_t BB24; // ch570/2: ACCESSADDRESS2
} BB_Type;

typedef struct {
	volatile uint32_t LL0;
	volatile uint32_t LL1;
	volatile uint32_t LL2; // STATUS
	volatile uint32_t LL3; // INT_EN
	volatile uint32_t LL4;
	volatile uint32_t LL5;
	volatile uint32_t LL6;
	volatile uint32_t LL7;
	volatile uint32_t LL8;
	volatile uint32_t LL9;
	volatile uint32_t LL10;
	volatile uint32_t LL11;
	volatile uint32_t LL12;
	volatile uint32_t LL13;
	volatile uint32_t LL14;
	volatile uint32_t LL15;
	volatile uint32_t LL16;
	volatile uint32_t LL17;
	volatile uint32_t LL18;
	volatile uint32_t LL19;

	// Controls a lot of higher-level functions.
	//  For Tuning: 0x30558
	//  For  Idle:  0x30000
	//  For Sending:0x30258
	// Bit 3: Somehow, enables BB
	// Bit 4: Normally 1, controls length/send times of BB, if unset, BB will double-send part of signals.
	// Bit 6: Normally 1, Unknown effect.
	// Bit 9: If 0, no output.
	// Bit 10: Somehow required for TX?
	// Bit 16-17: Normally 1, unknown effect. Seems to suppress odd carrier burst after message.
	volatile uint32_t LL20; // CTRL_MOD
	volatile uint32_t LL21;
	volatile uint32_t LL22;
	volatile uint32_t LL23;
	volatile uint32_t LL24; // ch571/3: TMR0
	volatile uint32_t LL25; // ch570/2, ch582/3, ch584/5, ch591/2: TMR0, ch571/3: TMR1
	volatile uint32_t LL26; // ch570/2, ch582/3, ch584/5, ch591/2: TMR1
	volatile uint32_t LL27; // ch570/2, ch582/3, ch584/5, ch591/2: TMR2
	volatile uint32_t LL28; // ch582/3, v208: TXBUF, ch570/2, ch582/3, ch584/5, ch591/2: TMR3
	volatile uint32_t LL29; // ch582/3, v208: RXBUF, ch570/2, ch582/3, ch584/5, ch591/2: TMR4
	volatile uint32_t LL30; // ch570/2, ch584/5, ch591/2: TXBUF
	volatile uint32_t LL31; // ch570/2, ch584/5, ch591/2: RXBUF
} LL_Type;

typedef struct {
	volatile uint32_t RF0;
	volatile uint32_t RF1;
	volatile uint32_t RF2;
	volatile uint32_t RF3;
	volatile uint32_t RF4;
	volatile uint32_t RF5;
	volatile uint32_t RF6;
	volatile uint32_t RF7;
	volatile uint32_t RF8;
	volatile uint32_t RF9;
	volatile uint32_t RF10;
	volatile uint32_t RF11;
	volatile uint32_t RF12;
	volatile uint32_t RF13;
	volatile uint32_t RF14; // TXTUNE_CTRL
	volatile uint32_t RF15;
	volatile uint32_t RF16;
	volatile uint32_t RF17;
	volatile uint32_t RF18;
	volatile uint32_t RF19;
	volatile uint32_t RF20;
	volatile uint32_t RF21;
	volatile uint32_t RF22;
	volatile uint32_t RF23;
	volatile uint32_t RF24;
	volatile uint32_t RF25;
	volatile uint32_t RF26;
	volatile uint32_t RF27;
	volatile uint32_t RF28;
	volatile uint32_t RF29;
	volatile uint32_t RF30;
	volatile uint32_t RF31;
	volatile uint32_t RF32;
	volatile uint32_t RF33;
	volatile uint32_t RF34;
	volatile uint32_t RF35;
	volatile uint32_t RF36; // TXCTUNE_CO_CTRL
	volatile uint32_t RF37; // TXCTUNE_GA_CTRL
	volatile uint32_t RF38;
	volatile uint32_t RF39; // RXTUNE
	volatile uint32_t RF40[10]; // TXCTUNE_CO[10]
	volatile uint32_t RF50[3]; // TXCTUNE_GA[3]
} RF_Type;

uint8_t channel_map[] = {1,2,3,4,5,6,7,8,9,10,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,0,11,39};
#define CO_MID (uint8_t)(RF->TXTUNE_CTRL & ~0xffffffc0)
#define GA_MID (uint8_t)((RF->TXTUNE_CTRL & ~0x80ffffff) >> 24)

#define PHY_1M 1
#define PHY_2M 2
#define PHY_S2 4
#define PHY_S8 8

void iSLERSetMode(uint32_t mode);
void iSLERStop();

ISLER_BUF_ATTR uint32_t LLE_BUF[0x110];
#ifdef CH571_CH573
ISLER_BUF_ATTR uint32_t LLE_BUF2[0x110];
#endif

volatile uint32_t tuneFilter;
volatile uint32_t tuneFilter2M;
volatile uint32_t tx_done;

#ifdef ISLER_CALLBACK_RX
void ISLER_CALLBACK_RX();
#else
volatile uint32_t rx_ready;
#endif
#ifdef ISLER_CALLBACK_TX
void ISLER_CALLBACK_TX();
#endif
#ifdef ISLER_CALLBACK_TMR0
void ISLER_CALLBACK_TMR0();
#endif
#ifdef ISLER_CALLBACK_TMR1
void ISLER_CALLBACK_TMR1();
#endif
#ifdef ISLER_CALLBACK_TMR2
void ISLER_CALLBACK_TMR2();
#endif
#ifdef ISLER_CALLBACK_TMR3
void ISLER_CALLBACK_TMR3();
#endif
#ifdef ISLER_CALLBACK_TMR4
void ISLER_CALLBACK_TMR4();
#endif

typedef struct {
	volatile uint32_t access_address;
	volatile uint32_t txbuf;
	volatile uint8_t channel;
	volatile uint8_t phy_mode;
	volatile uint8_t is_open;
} LinkConfig_t;
volatile LinkConfig_t gs_iSLERLink;

#if defined(CH591_CH592) && MCU_PACKAGE == 2 && defined(ISLER_CH592_POWER_9_DBM)
#define ISLER_CH592_ADV_POWER 1
static uint8_t isler_ch592_high_power;

typedef struct {
	uint8_t active, tx, rf23;
} iSLERAdvertisingPower;

// Call with the radio stopped and the LLE handler excluded. WCH changes
// only the advertiser from 63/1 to 59/7. Keep the change through SCAN_RSP.
static inline void iSLERBeginAdvertisingPower(iSLERAdvertisingPower *saved)
{
	saved->active = isler_ch592_high_power;
	if(!saved->active) return;
	uint32_t tx = BB->CTRL_TX;
	uint32_t rf = RF->RF23;
	saved->tx = (tx >> 25) & 63u;
	saved->rf23 = (rf >> 24) & 7u;
	BB->CTRL_TX = (tx & ~(63u << 25)) | (59u << 25);
	RF->RF23 = rf | (7u << 24);
}

// Preserve controller status changes and unrelated trim bits across the event.
static inline void iSLEREndAdvertisingPower(iSLERAdvertisingPower *saved)
{
	if(!saved->active) return;
	BB->CTRL_TX = (BB->CTRL_TX & ~(63u << 25)) | ((uint32_t)saved->tx << 25);
	RF->RF23 = (RF->RF23 & ~(7u << 24)) | ((uint32_t)saved->rf23 << 24);
	saved->active = 0;
}
#endif


#ifdef CH571_CH573
__INTERRUPT
void BB_IRQHandler() {
	if(BB->BBSTATUS & (1<<6)) {
		BB->BBSTATUS &= 0xffffff9f;
	}
	if(BB->BBSTATUS & (1<<1)) {
		BB->BBSTATUS = 0xfffffffd;
		BB->BB20 = 0x45;
	}
	if(BB->BBSTATUS & (1<<4)) {
		BB->BBSTATUS = 0xffffffef;
		BB->BB20 = 0;
	}
}
#endif

__HIGH_CODE
__INTERRUPT
void LLE_IRQHandler() {
	uint32_t status = LL->LLSTATUS;
#ifdef CH571_CH573
	if(status & (1<<9)) {
		LL->ISLER_TMR0 = 400;
		BB->CTRL_TX = (BB->CTRL_TX & 0xfffffffc) | 2;
		BB->CTRL_CFG |= 0x10000000;
		status |= 1; // XXX TODO: Figure out which bit is the RX bit.
	}
	LL->LLSTATUS = 0;
#else
	LL->LLSTATUS = status; // acknowledge
#endif

	asm volatile("fence" ::: "memory");
#ifdef ISLER_CALLBACK_LLE
	// A controller owning an AUTO transaction may consume the entire
	// completion before the single-packet handler stops RX.
	if(ISLER_CALLBACK_LLE(status)) return;
#endif
#if defined(INT_ISLER_TMR0) && defined(ISLER_CALLBACK_TMR0)
	if(status & INT_ISLER_TMR0) ISLER_CALLBACK_TMR0();
#endif
#if defined(INT_ISLER_TMR1) && defined(ISLER_CALLBACK_TMR1)
	if(status & INT_ISLER_TMR1) ISLER_CALLBACK_TMR1();
#endif
#if defined(INT_ISLER_TMR2) && defined(ISLER_CALLBACK_TMR2)
	if(status & INT_ISLER_TMR2) ISLER_CALLBACK_TMR2();
#endif
#if defined(INT_ISLER_TMR3) && defined(ISLER_CALLBACK_TMR3)
	if(status & INT_ISLER_TMR3) ISLER_CALLBACK_TMR3();
#endif
#if defined(INT_ISLER_TMR4) && defined(ISLER_CALLBACK_TMR4)
	if(status & INT_ISLER_TMR4) ISLER_CALLBACK_TMR4();
#endif

	if(status & LL_TX) {
		tx_done = status;
#ifdef ISLER_CALLBACK_TX
		ISLER_CALLBACK_TX();
#endif
	}
	else if(status & LL_RX) {
		BB->CTRL_TX |= 1;
		iSLERStop();

#ifdef ISLER_CALLBACK_RX
		ISLER_CALLBACK_RX();
#else
		rx_ready = status;
#endif
	}
}

// Opt in only for the CH570D keyboard experiment. Leave other CH570
// applications on their existing radio startup path.
#if defined(CH570_CH572) && MCU_PACKAGE == 0 && defined(CH57xD) && defined(FUNCONF_ISLER_CH570_BLE) && FUNCONF_ISLER_CH570_BLE
#define ISLER_CH570_BLE
#endif
#if ((defined(CH570_CH572) || defined(CH591_CH592)) && MCU_PACKAGE == 2) || defined(ISLER_CH570_BLE)
#define ISLER_BLE_TIMING_SUPPORTED
// The eight AUTO timing words do not have usable power-on values.
// A warm reset after running a different stack can mask this omission.
// Leave the interleaved even words and LL1 (manual startup) alone.
static inline void iSLERInitAutoTiming(void)
{
#ifdef CH591_CH592
	LL->LL5 = 140;
	LL->LL7 = 118;
	LL->LL9 = 140;
	LL->LL11 = 110;
	LL->LL13 = 140;
	LL->LL15 = 110;
	LL->LL17 = 140;
	LL->LL19 = 118;
#else
	LL->LL5 = 100;
	LL->LL7 = 110;
	LL->LL9 = 100;
	LL->LL11 = 100;
	LL->LL13 = 100;
	LL->LL15 = 100;
	LL->LL17 = 100;
	LL->LL19 = 110;
#endif
}
#endif

#if defined(ISLER_RF20_CALIBRATION) && !defined(ISLER_BLE_TIMING_SUPPORTED)
#error "RF20 experiment requires a supported keyboard target"
#endif

void iSLERDevInit(uint8_t TxPower) {
#if defined(ISLER_BLE_TIMING_SUPPORTED) && !defined(FUNCONF_ISLER_LEGACY_AUTO)
	iSLERInitAutoTiming();
#endif
#ifdef CH571_CH573
	// Flipped from blob nomenclature so LLE_BUF is RX on all chips
	DMA->DMA4 = (uint32_t)LLE_BUF2;
	DMA->DMA5 = (uint32_t)LLE_BUF2;
	DMA->DMA6 = (uint32_t)LLE_BUF;
	DMA->DMA7 = (uint32_t)LLE_BUF;
	DMA->DMA2 |= 0x2000;
	DMA->DMA3 |= 0x2000;
	DMA->DMA2 |= 0x1000;
	DMA->DMA3 |= 0x1000;
	DMA->DMA0 |= 2;
	DMA->DMA0 |= 0x20;
#endif

#if defined(CH591_CH592) && MCU_PACKAGE == 2 && defined(ISLER_CH592_POWER_9_DBM)
	isler_ch592_high_power = TxPower == ISLER_CH592_POWER_9_DBM;
	if(isler_ch592_high_power) {
		// WCH CH592 HAL startup masks. Keep the other system settings.
		SYS_SAFE_ACCESS(
			R32_MISC_CTRL |= 6u << 6;
			R32_POWER_MANAG |= 1u << 20;
		);
		RF->RF18 |= 1u << 31;
	}
#endif

#ifdef CH570_CH572
	LL->LL21 = 0;
	LL->LLINT_EN = 0x16000f;
#elif defined(CH571_CH573)
	LL->LL22 = 0xf6;
	LL->LLINT_EN = 0xc303;
	NVIC->FIBADDRR = 0x20000000;
	NVIC->VTFADDR[2] = (uint32_t)LLE_IRQHandler -NVIC->FIBADDRR;
#elif defined(CH582_CH583) || defined(CH32V208)
	LL->LLINT_EN = 0xf00f;
#elif defined(CH584_CH585) || defined(CH591_CH592)
	LL->LL21 = 0x0; // 0x14 ch591/2
	LL->LLINT_EN = 0x1f000f;
#endif

	LL->RXBUF = (uint32_t)LLE_BUF;
	LL->LLSTATUS = 0xffffffff;
	RF->RF10 = 0x480;

#ifdef CH570_CH572
#if MCU_PACKAGE == 2 || defined(ISLER_CH570_BLE)
	// Leaving RF18 bit 17 set degrades CH572 reception at 2M.
	RF->RF18 &= ~(1u << 17);
#ifdef ISLER_RF20_CALIBRATION
	// CH572 uses a filter offset of three before TX and RX calibration.
	RF->RF20 = (RF->RF20 & ~(7u << 8)) | (3u << 8);
#endif
#endif
	BB->BBSTATUS = 0x2020c;
	BB->BB15 = 0x50;
	BB->CTRL_TX = (BB->CTRL_TX & 0x1ffffff) | (TxPower | 0x40) << 0x19;
	BB->CTRL_CFG &= 0xfffffcff;
#elif defined(CH571_CH573)
	BB->CTRL_CFG = (TxPower << 8) | BB->CTRL_CFG | 0x1008000;
	BB->CTRL_CFG = (BB->CTRL_CFG & 0xffffc0ff) | (TxPower & 0x3f) << 8;
	SYS_SAFE_ACCESS(
		R16_AUX_POWER_ADJ = (TxPower < 0x15) ? (R16_AUX_POWER_ADJ & 0xffef):
												(R16_AUX_POWER_ADJ | 0x10);
		);
	BB->CTRL_TX = 0x10e78;
	BB->BB6 |= 0x8000;
	BB->BB6 = (BB->BB6 & 0xffff807f) | 0x3500;
	BB->BB13 = 0x152;
#elif defined(CH582_CH583) || defined(CH32V208)
	BB->CTRL_CFG |= 0x800000;
	BB->CTRL_CFG |= 0x10000000;
	BB->BB13 = 0x1d0;
	BB->CTRL_TX = TxPower << 0x19 | CTRL_TX_TXPOWER;
	BB->CTRL_TX = (BB->CTRL_TX & 0x81ffffff) | (TxPower & 0x3f) << 0x19;
	BB->BB8 = 0x90083;
#elif defined(CH584_CH585) || defined(CH591_CH592)
	BB->CTRL_CFG |= 0x800000;
	BB->BBSTATUS = 0x3ff; // ch584/5
	BB->BB13 = 0x50;
	BB->CTRL_TX = (BB->CTRL_TX & 0x81ffffff) | (TxPower & 0x3f) << 0x19;
	uint32_t uVar3 = 0x1000000;
	uint32_t uVar4 = RF->RF23 & 0xf8ffffff;
	uint32_t bb15 = 0x2020c;
#if defined(CH591_CH592) && MCU_PACKAGE == 2 && defined(ISLER_CH592_POWER_9_DBM)
	if(isler_ch592_high_power) {
		// Leave RF23[26:24] at 1, as in the lowest power range.
		BB->CTRL_TX |= 1u << 31;

		// BB15 adds 4 us before the preamble. Start TX eight half-us
		// ticks earlier for scan requests and responses respectively.
		bb15 = 0x20210;
		LL->LL5 = 132;
		LL->LL17 = 132;
	} else
#endif
	if(TxPower < 29) { // ch585: 27
		/* uVar3 and uVar4 are initialized properly already */
	}
	else if(TxPower < 35) {
		uVar3 = 0x3000000;
	}
	else if(TxPower < 59) {
		uVar3 = 0x5000000;
	}
	else {
		uVar4 = RF->RF23;
		uVar3 = 0x7000000;
	}
	RF->RF23 = uVar4 | uVar3;
	BB->BB15 = bb15;
	BB->BB4 = (BB->BB4 & 0xffffffc0) | 0xe;
#endif

	NVIC->VTFIDR[3] = 0x14;
}

__HIGH_CODE
void iSLERSetMode(uint32_t mode) {
#if !defined(CH571_CH573)
	if(mode) {
		BB->CTRL_CFG = DEVSETMODE_ON;
		RF->RF2 |= 0x330000;
	}
	else {
		BB->CTRL_CFG = DEVSETMODE_OFF;
		RF->RF2 &= 0xffcdffff;
	}
#ifdef CH582_CH583
	mode = (mode == 0) ? 0x80 : mode;
#elif (defined(CH570_CH572) || defined(CH591_CH592)) && !defined(FUNCONF_ISLER_LEGACY_LL20)
	// LL20 is a full word. Keep bits 16 and 17 even in idle mode.
	mode |= 0x30000u;
#endif
#endif // ! CH571_CH573
	LL->CTRL_MOD = mode;
}

uint32_t iSLERTXCTune(uint8_t channel) {
	// 0xbf = 2401 MHz
	RF->RF1 &= 0xfffffffe;
	RF->TXTUNE_CTRL = (RF->TXTUNE_CTRL & 0xfffe00ff) | (0xbf00 + (channel_map[channel] << 8));
	RF->RF1 |= 1;

	LL->ISLER_TMR0 = 8000;
	while(!(RF->TXCTUNE_CO_CTRL & (1 << 25)) || !(RF->TXCTUNE_CO_CTRL & (1 << 26))) {
		if(LL->ISLER_TMR0 == 0) {
			break;
		}
	}

	uint8_t nCO = (uint8_t)RF->TXCTUNE_CO_CTRL & 0x3f;
	uint8_t nGA = (uint8_t)(RF->TXCTUNE_GA_CTRL >> 10) & 0x7f;

	return (nGA << 24) | nCO;
}

void iSLERTXTune() {
	RF->RF1 &= 0xfffffeff;
	RF->RF10 &= 0xffffefff;
	RF->RF11 &= 0xffffffef;
	RF->RF2 |= 0x20000;
	RF->RF1 |= 0x10;

	// 2401 MHz
	uint32_t tune2401 = iSLERTXCTune(37);
	uint8_t nCO2401 = (uint8_t)(tune2401 & 0x3f);
	uint8_t nGA2401 = (uint8_t)(tune2401 >> 24) & 0x7f;

	// 2480 MHz
	uint32_t tune2480 = iSLERTXCTune(39);
	uint8_t nCO2480 = (uint8_t)(tune2480 & 0x3f);
	uint8_t nGA2480 = (uint8_t)(tune2480 >> 24) & 0x7f;

	// 2440 MHz
	uint32_t tune2440 = iSLERTXCTune(18);
	uint8_t nCO2440 = (uint8_t)(tune2440 & 0x3f);
	uint8_t nGA2440 = (uint8_t)(tune2440 >> 24) & 0x7f;

	uint32_t dCO0140 = nCO2401 - nCO2440;
	uint32_t dCO4080 = nCO2440 - nCO2480;
	uint8_t tune = 0;
	uint8_t int_points = sizeof(RF->TXCTUNE_CO) /2;
	uint8_t txctune_co[sizeof(RF->TXCTUNE_CO)] = {0};
	for(int f = 0; f < int_points; f++) {
		tune = (dCO0140 * (int_points -f)) / int_points;
		txctune_co[f] = tune | (tune << 4);
	}
	for(int f = int_points; f < sizeof(RF->TXCTUNE_CO); f++) {
		tune = (dCO4080 * (f -int_points)) / int_points;
		txctune_co[f] = tune | (tune << 4);
	}
	for(int i = 0; i < sizeof(txctune_co) /4; i++) {
		RF->TXCTUNE_CO[i] = ((uint32_t*)txctune_co)[i];
	}

	// This GA interpolating is not exactly what is done in EVT
	// Actually the reception on a BLE monitor is better when this is left out completely
	// This will need some proper experimentation by people with 2.4GHz SDRs
	uint32_t dGA0140 = nGA2401 - nGA2440;
	uint32_t dGA4080 = nGA2440 - nGA2480;
	int_points = sizeof(RF->TXCTUNE_GA) /2;
	uint8_t txctune_ga[sizeof(RF->TXCTUNE_GA)] = {0};
	for(int f = 1; f < int_points; f++) {
		tune = (dGA0140 * (int_points -f)) / int_points;
		txctune_ga[f] = tune | (tune << 4);
	}
	for(int f = int_points; f < sizeof(RF->TXCTUNE_GA) -1; f++) {
		tune = (dGA4080 * (f -int_points)) / int_points;
		txctune_ga[f] = tune | (tune << 4);
	}
	for(int i = 0; i < (sizeof(txctune_ga) /4); i++) {
		RF->TXCTUNE_GA[i] = ((uint32_t*)txctune_ga)[i];
	}

	RF->RF1 &= 0xffffffef;
	RF->RF1 &= 0xfffffffe;
	RF->RF10 |= 0x1000;
	RF->RF11 |= 0x10;
	RF->TXTUNE_CTRL = (RF->TXTUNE_CTRL & 0xffffffc0) | (tune2440 & 0x3f);
	RF->TXTUNE_CTRL = (RF->TXTUNE_CTRL & 0x80ffffff) | (tune2440 & 0x7f000000);

	// FTune
	RF->RF1 |= 0x100;
}

void iSLERRXTune() {
	RF->RF20 &= 0xfffeffff;
	RF->RF2 |= 0x200000;
#ifdef ISLER_RF20_CALIBRATION
	// Reset the filter while its clock is running. RF39[8] is DONE.
	RF->RF3 |= 1u << 4;
	RF->RF3 &= ~(1u << 4);
	__asm__ volatile("nop\n\tnop\n\tnop\n\tnop" ::: "memory");
	RF->RF3 |= 1u << 4;
#else
	RF->RF3 = (RF->RF3 & 0xffffffef) | 0x10;
#endif
	RF->RF1 |= 0x1000;

	LL->ISLER_TMR0 = 100;
#ifdef ISLER_RF20_CALIBRATION
	// WCH samples even if LL25 expires before DONE. Waiting for the
	// edge instead can select a different 1M code on the CH592F.
	while(LL->ISLER_TMR0 && !(RF->RXTUNE & (1u << 8))) {}
	__asm__ volatile("nop\n\tnop\n\tnop\n\tnop" ::: "memory");
#else
	while(LL->ISLER_TMR0 && ((RF->RXTUNE >> 8) & 1));
#endif

	tuneFilter = RF->RXTUNE & 0x1f;
	RF->RF20 |= 0x10000;
	RF->RF20 = (RF->RF20 & 0xffffffe0) | tuneFilter;
	RF->RF2 &= 0xffdfffff;
	tuneFilter2M = (tuneFilter +2 < 0x1f) ? (tuneFilter +2) : 0x1f;

	// RXADC
	RF->RF22 &= 0xfffeffff;
	RF->RF2 |= 0x10000;
	RF->RF3 = (RF->RF3 & 0xfffffeff) | 0x100;
	RF->RF1 = (RF->RF1 & 0xfffeffff) | 0x100000;
}

void iSLERTune() {
	iSLERSetMode(DEVMODE_TUNE);
	iSLERTXTune();
	iSLERRXTune();
	iSLERSetMode(0);
}

void iSLERSetChannel(uint8_t channel) {
#ifdef CH571_CH573
	BB->BB6 = (BB->BB6 & 0xf8ffffff) | 0x4000000;
	BB->BB6 = (BB->BB6 & 0xffffff83) | 0x1c;
#endif
	RF->RF11 &= 0xfffffffd;
	BB->CTRL_CFG = (BB->CTRL_CFG & 0xffffff80) | (channel & 0x7f);
}

void iSLERInit(uint8_t TxPower) {
#if defined(CH571_CH573) || defined(CH584_CH585) // maybe all?
	NVIC->IENR[0] = 0x1000;
	NVIC->IRER[0] = 0x1000;
#endif
	iSLERDevInit(TxPower);
	iSLERTune();
#ifdef ISLER_BLE_TIMING_SUPPORTED
	// On CH592 and CH572, leaving RF15 bit 29 set loses all TX on
	// indexed channel 13 on both PHYs. Preserve the other trim fields.
	RF->RF15 &= ~(1u << 29);
#endif
	NVIC->IPRIOR[0x15] |= 0x80;
	NVIC_EnableIRQ(LLE_IRQn);
}

__HIGH_CODE
void iSLERStop() {
	iSLERSetMode(0);
	if(LL->LL0 & (LL_RX | LL_TX)) {
		LL->CTRL_MOD &= CTRL_MOD_RFSTOP;
		LL->LL0 |= LL_STOP;
	}
}

__HIGH_CODE
int iSLERRSSI() {
#ifdef CH570_CH572
	uint8_t *tx_buf = (uint8_t*)LLE_BUF;
	int len = tx_buf[1];
	return (int8_t)tx_buf[len +4];
#else
	return (int8_t)(BB->RSSI >> 0xf);
#endif
}

__HIGH_CODE
int iSLERCRCOK() {
#if defined(CH570_CH572) || defined(CH584_CH585) || defined(CH591_CH592)
	uint8_t *tx_buf = (uint8_t*)LLE_BUF;
	int len = tx_buf[1];
	return (int8_t)!(tx_buf[len + 5] & 0x10);
#else
	// Unimplemented!
	return -1;
#endif
}

__HIGH_CODE
void iSLERLinkConfig(uint32_t access_address, uint8_t channel, uint8_t phy_mode, uint8_t *txbuf, uint8_t auto_mode) {
	// Set channel and tx buffer
	gs_iSLERLink.access_address = access_address;
	gs_iSLERLink.channel = channel;
	gs_iSLERLink.txbuf = (uint32_t)txbuf;
	gs_iSLERLink.phy_mode = phy_mode;

	iSLERSetChannel(channel);

	if (txbuf != NULL) {
#if defined(CH571_CH573)
		DMA->TXBUF = (uint32_t)txbuf;
#else
		LL->TXBUF = (uint32_t)txbuf;
#endif
	}

	// Set Access Address & CRC
	BB->ACCESSADDRESS1 = access_address;
	BB->CRCINIT1 = 0x555555;
#ifdef CH570_CH572
	BB->ACCESSADDRESS2 = access_address;
	BB->CRCINIT2 = 0x555555;
	BB->CRCPOLY1 = (BB->CRCPOLY1 & 0xff000000) | 0x80032d;
	BB->CRCPOLY2 = (BB->CRCPOLY2 & 0xff000000) | 0x80032d;
#endif

	// Set Global PHY Mode (CTRL_CFG)
#if defined(CH582_CH583) || defined(CH32V208)
	BB->CTRL_CFG = (phy_mode == PHY_2M) ? CTRL_CFG_PHY_2M:
				   (phy_mode == PHY_S2) ? CTRL_CFG_PHY_CODED:
				   (phy_mode == PHY_S8) ? CTRL_CFG_PHY_CODED:
										  CTRL_CFG_PHY_1M; 
	if(phy_mode > PHY_2M) { // coded phy
		BB->CTRL_CFG = (BB->CTRL_CFG & 0xffff3fff) | ((phy_mode == PHY_S2) ? 0x4000 : 0);
	}
#elif defined(CH571_CH573)
	BB->CTRL_CFG = CTRL_CFG_PHY_1M; // no 2M PHY on ch571/3
#else
	BB->CTRL_CFG = (phy_mode == PHY_2M) ? CTRL_CFG_PHY_2M:
										  CTRL_CFG_PHY_1M; 
#endif

	// Baseband Tuning
#ifdef CH570_CH572
#if MCU_PACKAGE == 2 || defined(ISLER_CH570_BLE)
	// Both TX and RX need the 1M setting restored after a 2M transfer.
	// Masking bit 26 alone leaves bit 25 clear until a hardware reset.
	BB->BB9 = (BB->BB9 & ~(3u << 25)) | (phy_mode == PHY_2M ? 0u : 1u << 25);
#else
	BB->BB9 &= (phy_mode == PHY_2M) ? 0xf9ffffff : 0xfbffffff;
#endif
	RF->RF20 = (RF->RF20 & 0xffffffe0) | ((phy_mode == PHY_2M) ? (tuneFilter2M & 0x1f) : (tuneFilter & 0x1f));
	BB->BB5 = (BB->BB5 & 0xffffffc0) | ((phy_mode == PHY_2M) ? 0xd : 0xb);
	BB->BB7 = (BB->BB7 & 0xff00fc00) | ((phy_mode == PHY_2M) ? 0x7f00a0 : 0x79009c);
#elif defined(CH582_CH583) || defined(CH32V208)
#if defined(CH582_CH583)
	BB->BB4 = (phy_mode < PHY_S2) ? 0x3722d0 : 0x3722df;
#elif defined(CH32V208)
	BB->BB4 = (phy_mode < PHY_S2) ? 0x3222d0 : 0x34a4df;
#endif
	BB->BB5 = (phy_mode < PHY_S2) ? 0x8101901 : 0x8301ff1;
	BB->BB6 = (phy_mode < PHY_S2) ? 0x31624 : 0x31619;
	BB->BB8 = (phy_mode < PHY_S2) ? 0x90083 : 0x90086;
	BB->BB9 = 0x1006310;
	BB->BB10 = (phy_mode < PHY_S2) ? 0x28be : 0x28de;
#elif defined(CH584_CH585) || defined(CH591_CH592)
	BB->BB6 = (BB->BB6 & 0xfffffc00) | ((phy_mode == PHY_2M) ? 0x13a : 0x132);
	BB->BB4 = (BB->BB4 & 0x00ffffff) | ((phy_mode == PHY_2M) ? 0x78000000 : 0x7f000000);
#endif

	if(auto_mode) {
		// switch between RX <-> TX automatically
		LL->LL1 |= LL_AUTO;
	}
	else {
		LL->LL1 &= ~LL_AUTO;
	}

	gs_iSLERLink.is_open = 1;
}

__HIGH_CODE
void iSLERLinkTX() {
	iSLERStop();
	iSLERSetMode(DEVMODE_TX);

#ifdef ISLER_BLE_TIMING_SUPPORTED
	// RF26 bit 24 can stay low throughout TX setup on CH572 and CH592.
	// Bound the poll by 100 us of elapsed time. Use ms ticks so HCLK/8
	// at 60 MHz retains the fractional tick per us. Keep a spin limit
	// for callers that stop SysTick.
	uint32_t start = funSysTick32();
	const uint32_t limit = (Ticks_from_Ms(1) + 9u) / 10u;
	for(uint32_t spins = Ticks_from_Us(100); spins && !(RF->RF26 & (1u << 24)); --spins) {
		if(TimeElapsed32u(funSysTick32(), start) >= limit) break;
	}
#else
	for( int timeout = Ticks_from_Us(100); !(RF->RF26 & 0x1000000) && timeout >= 0; timeout-- );
#endif

#if defined(CH584_CH585) || defined(CH591_CH592)
	BB->CTRL_CFG = (gs_iSLERLink.phy_mode == PHY_2M) ? CTRL_CFG_PHY_2M: CTRL_CFG_PHY_1M;
#endif

	tx_done = 0;
	BB->CTRL_CFG |= CTRL_CFG_START_TX;
	BB->CTRL_TX &= ~((1 << 0) | (1 << 1)); // TX specific: Clear bits 0-1
	asm volatile("fence" ::: "memory"); // Publish the DMA frame before starting TX.
	LL->LL0 = LL_TX;
}

__HIGH_CODE
void iSLERLinkRX(void) {
	iSLERStop();
	iSLERSetMode(DEVMODE_RX);

#ifdef CH571_CH573
	BB->CTRL_TX |= (1 << 1); // RX specific: Set bit 1
#elif defined(CH584_CH585) || defined(CH591_CH592)
	BB->CTRL_CFG = (gs_iSLERLink.phy_mode == PHY_2M) ? CTRL_CFG_PHY_2M: CTRL_CFG_PHY_1M;
#endif

#ifndef ISLER_CALLBACK_RX
	rx_ready = 0;
#endif
	LL->LL0 = LL_RX;
}

__HIGH_CODE
void iSLERTX(uint32_t access_address, uint8_t txbuf[], size_t len, uint8_t channel, uint8_t phy_mode) {
	// len includes the two-byte header. Never underflow or truncate it.
	if(!txbuf || len < 2 || len > 257) {
		tx_done = 0;
		return;
	}
	txbuf[1] = len - 2;
	iSLERLinkConfig(access_address, channel, phy_mode, txbuf, /*auto_mode*/0);
	iSLERLinkTX();

	// make it blocking using Idle, for more control over things use iSLERLink[Config,RX,TX]
#ifdef ISLER_IDLE_WHILE_TX
	while(!tx_done) {
		NVIC->SCTLR &= ~(1 << 2); // don't deep sleep
		NVIC->SCTLR &= ~(1 << 3); // wfi
		__WFI();
	}
#else
	for( int timeout = Ticks_from_Ms(5); !tx_done && timeout >= 0; timeout-- );
#endif
	gs_iSLERLink.is_open = 0;
}

__HIGH_CODE
void iSLERRX(uint32_t access_address, uint8_t channel, uint8_t phy_mode) {
	iSLERLinkConfig(access_address, channel, phy_mode, NULL, /*auto_mode*/0);
	iSLERLinkRX();
	gs_iSLERLink.is_open = 0;
}

#endif // CH32FUN_ISLER_H
