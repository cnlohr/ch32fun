// ch32v208 10base-t, define CH32V208_ETH_IMPLEMENTATION before including this in one C file
//
// eth_config_t cfg = { .rx_callback = on_packet, .broadcast_filter = true };
// eth_init( &cfg );
//
// call eth_process_rx() in the main loop and eth_poll_link() every 50-100 ms
// see examples_v20x/eth_raw_icmp and examples_v20x/eth_sfhip

#ifndef CH32V208_ETH_H
#define CH32V208_ETH_H

#include <stdbool.h>
#include <stdint.h>

#ifndef ETH_RX_BUF_COUNT
#define ETH_RX_BUF_COUNT 4  // one buffer stays with DMA
#endif
#ifndef ETH_TX_BUF_COUNT
#define ETH_TX_BUF_COUNT 2  // includes the frame on the wire
#endif
#ifndef ETH_MAX_PACKET_SIZE
#define ETH_MAX_PACKET_SIZE 1536
#endif
#ifndef ETH_RX_BUF_SIZE
#define ETH_RX_BUF_SIZE ETH_MAX_PACKET_SIZE
#endif
#ifndef ETH_TX_BUF_SIZE
#define ETH_TX_BUF_SIZE ETH_MAX_PACKET_SIZE
#endif

#define ETH_MAC_ADDR_LEN 6

typedef void (*eth_rx_callback_t)( const uint8_t *packet, uint16_t length );
typedef void (*eth_link_callback_t)( bool link_up );
typedef void (*eth_activity_callback_t)( void );

typedef struct
{
	uint8_t *mac_addr; // leave NULL for the factory MAC
	eth_rx_callback_t rx_callback;
	eth_link_callback_t link_callback;
	eth_activity_callback_t activity_callback; // runs in the IRQ, don't call the driver here
	bool promiscuous_mode;
	bool broadcast_filter; // true to accept broadcasts (needed for ARP)
	bool multicast_filter; // true to accept multicasts
} eth_config_t;

#ifdef __cplusplus
extern "C" {
#endif

// use a single foreground caller
int eth_init( const eth_config_t *config );
void eth_get_mac_address( uint8_t *mac_addr );
void eth_poll_link( void );
bool eth_is_link_up( void );

// packet data is valid until the callback returns or you call eth_release_rx_packet()
// when polling manually, release each packet before getting the next one
void eth_process_rx( void );
const uint8_t *eth_get_rx_packet( uint16_t *length );
void eth_release_rx_packet( void );

// include the ethernet header, hardware adds padding and FCS
// both send calls return -1 for invalid input or a full queue
int eth_send_packet( const uint8_t *packet, uint16_t length );

// for zero-copy, fill the buffer and call eth_send_packet_zerocopy() before any other send
// returns NULL if the queue is full
uint8_t *eth_get_tx_buffer( uint16_t *max_length );
int eth_send_packet_zerocopy( uint16_t length );

#ifdef ETH_ENABLE_STATS
typedef struct
{
	uint32_t rx_packets, tx_packets;
	uint32_t rx_errors, tx_errors;
	uint32_t rx_dropped, tx_dropped;
} eth_stats_t;

void eth_get_stats( eth_stats_t *stats );
void eth_reset_stats( void );
#endif

#ifdef __cplusplus
}
#endif
#endif // CH32V208_ETH_H

#ifdef CH32V208_ETH_IMPLEMENTATION
#undef CH32V208_ETH_IMPLEMENTATION

#include "ch32fun.h"
#include <string.h>

#if ETH_RX_BUF_COUNT < 2 || ETH_TX_BUF_COUNT < 1
#error "Need at least two RX buffers and one TX buffer"
#endif
#if ETH_MAX_PACKET_SIZE < 1 || ETH_MAX_PACKET_SIZE > 65535 || ETH_RX_BUF_SIZE < ETH_MAX_PACKET_SIZE
#error "ETH_MAX_PACKET_SIZE must fit MAMXFL and each RX buffer"
#endif
#if ETH_TX_BUF_SIZE < 1 || ETH_TX_BUF_SIZE > 65535
#error "Invalid ETH_TX_BUF_SIZE"
#endif

// round the stride up so every DMA buffer is word aligned
static uint8_t eth_rx_buf[ETH_RX_BUF_COUNT][(ETH_RX_BUF_SIZE + 3) & ~3] __attribute__((aligned(4)));
static uint8_t eth_tx_buf[ETH_TX_BUF_COUNT][(ETH_TX_BUF_SIZE + 3) & ~3] __attribute__((aligned(4)));

static struct
{
	unsigned rx_head, rx_tail;
	volatile uint16_t rx_len[ETH_RX_BUF_COUNT]; // zero means free
	unsigned tx_head, tx_tail;
	volatile unsigned tx_pending;
	uint16_t tx_len[ETH_TX_BUF_COUNT];

	uint8_t mac[ETH_MAC_ADDR_LEN];
	eth_rx_callback_t rx_callback;
	eth_link_callback_t link_callback;
	eth_activity_callback_t activity_callback;
	bool link_up;
	uint8_t mdix, retry;
	volatile bool link_changed;
	volatile uint8_t crc_errors;
#ifdef ETH_ENABLE_STATS
	eth_stats_t stats;
#endif
} eth_state;

static uint16_t eth_phy_read( uint8_t reg )
{
	ETH10M->MIERGADR = reg;
	return ETH10M->MIRD;
}

static void eth_phy_write( uint8_t reg, uint16_t value )
{
	R32_ETH_MIWR = reg | RB_ETH_MIWR_MIIWR | ((uint32_t)value << RB_ETH_MIWR_DATA_SHIFT);
}

static void eth_autoneg( uint8_t mdix )
{
	eth_state.mdix = mdix;
	eth_phy_write( PHY_BMCR, PHY_BMCR_RESET );
	Delay_Us( 100 );
	eth_phy_write( PHY_MDIX, mdix );
	eth_phy_write( PHY_BMCR, PHY_BMCR_AN_ENABLE | PHY_BMCR_AN_RESTART );
}

int eth_init( const eth_config_t *config )
{
	if( !config ) return -1;
	NVIC_DisableIRQ( ETH_IRQn );
	memset( &eth_state, 0, sizeof(eth_state) );
	eth_state.rx_callback = config->rx_callback;
	eth_state.link_callback = config->link_callback;
	eth_state.activity_callback = config->activity_callback;

	RCC->APB2PCENR |= RCC_APB2Periph_AFIO;
	RCC->CFGR0 |= RCC_ETHPRE;
	EXTEN->EXTEN_CTR |= EXTEN_ETH_10M_EN;
	ETH10M->ECON1 = RB_ETH_ECON1_TXRST | RB_ETH_ECON1_RXRST;
	ETH10M->ECON1 = 0;
	ETH10M->ECON2 = RB_ETH_ECON2_DEFAULT;

	// factory MAC and MAADRL1..6 are both in reverse byte order
	const uint8_t *factory = (const uint8_t *)ROM_CFG_USERADR_ID;
	volatile uint8_t *mac = &R8_ETH_MAADRL1;
	for( int i = 0; i < ETH_MAC_ADDR_LEN; i++ )
	{
		eth_state.mac[i] = config->mac_addr ? config->mac_addr[i] : factory[5-i];
		mac[5-i] = eth_state.mac[i];
	}

	uint8_t filter = RB_ETH_ERXFCON_EN | RB_ETH_ERXFCON_UCEN;
	if( config->broadcast_filter ) filter |= RB_ETH_ERXFCON_BCEN;
	if( config->multicast_filter ) filter |= RB_ETH_ERXFCON_MCEN;
	ETH10M->ERXFCON = config->promiscuous_mode ? 0 : filter;
	ETH10M->MACON1 = RB_ETH_MACON1_MARXEN;
	ETH10M->MACON2 = PADCFG_AUTO_3 | RB_ETH_MACON2_TXCRCEN;
	ETH10M->MAMXFL = ETH_MAX_PACKET_SIZE;
	ETH10M->ERXST = (uintptr_t)eth_rx_buf[0];
	ETH10M->ECON1 = RB_ETH_ECON1_RXEN;

	eth_autoneg( MDIX_MODE_AUTO );
	Delay_Ms( 100 );
	ETH10M->EIR = 0xff;
	ETH10M->ESTAT = RB_ETH_ESTAT_INT | RB_ETH_ESTAT_BUFER;
	ETH10M->EIE = RB_ETH_EIE_INTIE | RB_ETH_EIE_LINKIE | RB_ETH_EIE_R_EN50 |
		RB_ETH_EIE_RXIE | RB_ETH_EIE_RXERIE | RB_ETH_EIE_TXIE | RB_ETH_EIE_TXERIE;
	NVIC_EnableIRQ( ETH_IRQn );
	return 0;
}

void eth_get_mac_address( uint8_t *mac_addr )
{
	if( mac_addr ) memcpy( mac_addr, eth_state.mac, ETH_MAC_ADDR_LEN );
}

bool eth_is_link_up( void )
{
	return eth_state.link_up;
}

// crossover and polarity workarounds from WCHNET_LinkProcess
void eth_poll_link( void )
{
	uint16_t status = eth_phy_read( PHY_BMSR );
	if( !(status & PHY_BMSR_LINK_STATUS) )
	{
		eth_state.retry = 0;
		if( !eth_state.link_up ) return;
		eth_state.link_up = false;
		ETH10M->ERXFCON &= ~RB_ETH_ERXFCON_CRCEN;
		if( eth_state.link_callback ) eth_state.link_callback( false );
		eth_autoneg( MDIX_MODE_AUTO );
		return;
	}

	if( eth_state.link_up )
	{
		if( eth_state.crc_errors == 3 )
		{
			eth_phy_write( PHY_MDIX, eth_phy_read( PHY_MDIX ) ^ MDIX_PN_POLARITY_REVERSED );
			ETH10M->ERXFCON &= ~RB_ETH_ERXFCON_CRCEN;
			eth_state.crc_errors = 0;
		}
		return;
	}

	if( !(status & PHY_BMSR_AN_COMPLETE) ) return;
	uint16_t partner = eth_phy_read( PHY_ANLPAR );
	if( !partner )
	{
		// no partner advertisement despite AN_COMPLETE, try the next crossover mode
		if( eth_state.link_changed && eth_state.retry ) eth_state.retry = 10;
		eth_state.link_changed = false;
		if( eth_state.retry && --eth_state.retry ) return;
		eth_state.retry = 10;
		eth_autoneg( eth_state.mdix == MDIX_MODE_MDI ? MDIX_MODE_AUTO : eth_state.mdix + 1 );
		return;
	}

	if( partner & eth_phy_read( PHY_ANAR ) & PHY_ANLPAR_10BASE_TFD )
		ETH10M->MACON2 |= RB_ETH_MACON2_FULDPX;
	else
		ETH10M->MACON2 &= ~RB_ETH_MACON2_FULDPX;

	eth_state.crc_errors = 0;
	ETH10M->ERXFCON |= RB_ETH_ERXFCON_CRCEN;
	eth_state.link_up = true;
	if( eth_state.link_callback ) eth_state.link_callback( true );
}

// volatile lengths alone don't order accesses to the packet data
static inline void eth_compiler_barrier( void )
{
	__asm volatile( "" ::: "memory" );
}

static inline bool eth_lock( void )
{
	bool enabled = NVIC_GetStatusIRQ( ETH_IRQn );
	NVIC_DisableIRQ( ETH_IRQn );
	eth_compiler_barrier();
	return enabled;
}

static inline void eth_unlock( bool enabled )
{
	eth_compiler_barrier();
	if( enabled ) NVIC_EnableIRQ( ETH_IRQn );
}

#ifdef ETH_ENABLE_STATS
#define ETH_COUNT(field) (eth_state.stats.field++)

void eth_get_stats( eth_stats_t *stats )
{
	if( !stats ) return;
	bool enabled = eth_lock();
	*stats = eth_state.stats;
	eth_unlock( enabled );
}

void eth_reset_stats( void )
{
	bool enabled = eth_lock();
	memset( &eth_state.stats, 0, sizeof(eth_state.stats) );
	eth_unlock( enabled );
}
#else
#define ETH_COUNT(field) ((void)0)
#endif

static void eth_tx_start( void )
{
	unsigned tail = eth_state.tx_tail;
	ETH10M->ETXLN = eth_state.tx_len[tail];
	ETH10M->ETXST = (uintptr_t)eth_tx_buf[tail];
	ETH10M->ECON1 |= RB_ETH_ECON1_TXRTS;
}

uint8_t *eth_get_tx_buffer( uint16_t *max_length )
{
	if( eth_state.tx_pending == ETH_TX_BUF_COUNT ) return NULL;
	if( max_length ) *max_length = ETH_TX_BUF_SIZE;
	return eth_tx_buf[eth_state.tx_head];
}

static int eth_queue_tx( const uint8_t *packet, uint16_t length )
{
	uint8_t *buf = eth_get_tx_buffer( NULL );
	if( !buf || !length || length > ETH_TX_BUF_SIZE )
	{
		ETH_COUNT( tx_dropped );
		return -1;
	}

	if( packet ) memcpy( buf, packet, length );
	eth_state.tx_len[eth_state.tx_head] = length;
	eth_state.tx_head = (eth_state.tx_head + 1) % ETH_TX_BUF_COUNT;

	// use the count since TXRTS can clear before the IRQ runs
	bool enabled = eth_lock();
	if( eth_state.tx_pending++ == 0 ) eth_tx_start();
	eth_unlock( enabled );
	return 0;
}

int eth_send_packet( const uint8_t *packet, uint16_t length )
{
	if( !packet )
	{
		ETH_COUNT( tx_dropped );
		return -1;
	}
	return eth_queue_tx( packet, length );
}

int eth_send_packet_zerocopy( uint16_t length )
{
	return eth_queue_tx( NULL, length );
}

const uint8_t *eth_get_rx_packet( uint16_t *length )
{
	unsigned tail = eth_state.rx_tail;
	uint16_t len = eth_state.rx_len[tail];
	if( !length || !len ) return NULL;
	eth_compiler_barrier();
	*length = len;
	return eth_rx_buf[tail];
}

void eth_release_rx_packet( void )
{
	unsigned tail = eth_state.rx_tail;
	if( !eth_state.rx_len[tail] ) return;
	ETH_COUNT( rx_packets );
	eth_compiler_barrier();
	eth_state.rx_len[tail] = 0;
	eth_state.rx_tail = (tail + 1) % ETH_RX_BUF_COUNT;
}

void eth_process_rx( void )
{
	uint16_t len;
	const uint8_t *packet;
	while( (packet = eth_get_rx_packet( &len )) )
	{
		if( eth_state.rx_callback ) eth_state.rx_callback( packet, len );
		eth_release_rx_packet();
	}
}

void ETH_IRQHandler( void ) __attribute__((interrupt, used));
void ETH_IRQHandler( void )
{
	uint8_t flags = ETH10M->EIR;
	ETH10M->EIR = flags;

	if( flags & (RB_ETH_EIR_RXIF | RB_ETH_EIR_RXERIF) )
	{
		uint16_t len = ETH10M->ERXLN;
		uint8_t status = ETH10M->ESTAT;
		const uint8_t errors = RB_ETH_ESTAT_BUFER | RB_ETH_ESTAT_RXCRCER |
			RB_ETH_ESTAT_RXNIBBLE | RB_ETH_ESTAT_RXMORE;
		unsigned head = eth_state.rx_head;
		unsigned next = (head + 1) % ETH_RX_BUF_COUNT;

		if( (flags & RB_ETH_EIR_RXERIF) || (status & errors) || !len || len > ETH_RX_BUF_SIZE )
		{
			if( (status & RB_ETH_ESTAT_RXCRCER) && (ETH10M->ERXFCON & RB_ETH_ERXFCON_CRCEN) &&
				eth_state.crc_errors < 3 ) eth_state.crc_errors++;
			if( status & RB_ETH_ESTAT_BUFER ) ETH10M->ESTAT = RB_ETH_ESTAT_BUFER;
			if( !(ETH10M->ECON1 & RB_ETH_ECON1_RXEN) ) ETH10M->ECON1 |= RB_ETH_ECON1_RXEN;
			ETH_COUNT( rx_errors );
		}
		else if( eth_state.rx_len[next] )
		{
			// ring full, let DMA reuse the current buffer
			ETH_COUNT( rx_dropped );
		}
		else
		{
			ETH10M->ERXST = (uintptr_t)eth_rx_buf[next];
			eth_state.rx_head = next;
			eth_state.rx_len[head] = len;
			if( eth_state.activity_callback ) eth_state.activity_callback();
		}
	}

	// both flags can refer to the same packet
	if( (flags & (RB_ETH_EIR_TXIF | RB_ETH_EIR_TXERIF)) && eth_state.tx_pending )
	{
		eth_state.tx_tail = (eth_state.tx_tail + 1) % ETH_TX_BUF_COUNT;
		if( --eth_state.tx_pending ) eth_tx_start();
		if( flags & RB_ETH_EIR_TXERIF )
		{
			ETH_COUNT( tx_errors );
		}
		else
		{
			ETH_COUNT( tx_packets );
			if( eth_state.activity_callback ) eth_state.activity_callback();
		}
	}

	if( flags & RB_ETH_EIR_LINKIF ) eth_state.link_changed = true;
}

#undef ETH_COUNT
#endif // CH32V208_ETH_IMPLEMENTATION
