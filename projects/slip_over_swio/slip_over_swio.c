#include "ch32fun.h"
#include <stdio.h>

#define SFHIP_WARN( x... ) 
	//printf( x )
#define DEBUGPRINT( x... ) 
	//printf( x )

#define SFHIP_IMPLEMENTATION
#define HIP_PHY_HEADER_LENGTH_BYTES 0
#define SFHIP_TCP_SOCKETS 4
#define SFHIP_MTU 536

#include "sfhip.h"

#define HTTP_PORT 80

sfhip hip = {
	.ip = 0,
	.mask = 0,
	.gateway = 0,
	.self_mac = { { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } }, // will be populated from part uuid by eth driver
	.hostname = "ch32v003",
	.need_to_discover = 1, // start w/ DHCP DISCOVER
};

static sfhip_phy_packet_mtu scratchTX __attribute__( ( aligned( 4 ) ) );
static uint8_t stagingRX[SFHIP_MTU];
static int handleRX;
static sfhip_phy_packet_mtu scratchRX __attribute__( ( aligned( 4 ) ) );

const char http_response[] = "HTTP/1.1 200 OK\r\n"
							 "Content-Type: text/plain\r\n"
							 "Content-Length: 22\r\n"
							 "Connection: close\r\n"
							 "\r\n"
							 "Hello from CH32V003!\r\n";

// track which sockets have already sent their HTTP response
static bool response_sent[SFHIP_TCP_SOCKETS] = { false };

void sfhip_got_dhcp_lease( sfhip *hip, sfhip_address addr )
{
	//uint32_t ip = HIPNTOHL( addr );
	//printf( "\xff\xff\xff\xff\xff\xff******* \nGot IP: %lu.%lu.%lu.%lu\n\xc0", ( ip >> 24 ) & 0xFF, ( ip >> 16 ) & 0xFF, ( ip >> 8 ) & 0xFF, ip & 0xFF );
	//DEBUGPRINT( "HTTP server ready at http://%lu.%lu.%lu.%lu/\n\n", ( ip >> 24 ) & 0xFF, ( ip >> 16 ) & 0xFF, ( ip >> 8 ) & 0xFF, ip & 0xFF );
}

// called by sfhip when a new TCP connection arrives
// 0 to accept, -1 to reject
int sfhip_tcp_accept_connection( sfhip *hip, int sockno, int localport, hipbe32 remote_host )
{
	if ( localport == HIPHTONS( HTTP_PORT ) ) return 0;
	return -1;
}

// called when TCP data arrives or connection state changes
sfhip_length_or_tcp_code sfhip_tcp_event(
	sfhip *hip, int sockno, uint8_t *ip_payload, int ip_payload_length, int max_out_payload, int acked )
{
	// if we received data and haven't sent our response yet, send it now
	if ( ip_payload_length > 0 && !response_sent[sockno] )
	{
		response_sent[sockno] = true;
		int response_len = sizeof( http_response ) - 1; // -1 to exclude null term
		if ( response_len > max_out_payload ) response_len = max_out_payload;
		memcpy( ip_payload, http_response, response_len );
		// DEBUGPRINT( "." ); // debug: dot per request
		return response_len;
	}

	// was ACKed, close conn
	if ( acked > 0 && response_sent[sockno] ) return SFHIP_TCP_OUTPUT_FIN;

	return 0; // no action needed
}


void sfhip_tcp_socket_closed( sfhip *hip, int sockno )
{
	response_sent[sockno] = false;
}


/////////////////////////////////////////////////////////////////////////////////////
// SLIP PHY

void handle_debug_input( int numbytes, uint8_t * data )
{
	uint8_t * p = (uint8_t*)stagingRX;
	static uint32_t ppl = 0;
	static int escape = 0;

	uint8_t * dend = data + numbytes;
	for( ; data != dend; )
	{
		uint8_t c = *(data++);

		if( ppl >= SFHIP_MTU ) { escape = 2; }

		if( escape == 0 )
		{
			if( c == 0xdb )
			{
				escape = 1;
			}
			else if( c == 0xc0 )
			{
				// EOP!
				memcpy( &scratchRX, stagingRX, ppl );
				handleRX = ppl;
				ppl = 0;
			}
			else
			{
				p[ppl++] = c;
			}
		}
		else if( escape == 1 )
		{
			if( c == 0xDC )
			{
				p[ppl++] = 0xC0;
				escape = 0;
			}
			else if( c == 0xDD )
			{
				p[ppl++] = 0xDB;
				escape = 0;
			}
			else escape = 2;
		}
		else if( escape == 2 )
		{
			// On packet error wait for EOP.
			if( c == 0xc0 )
			{
				ppl = 0;
				escape = 0;
			}
		}

	}
}

int sfhip_send_packet( sfhip *hip, sfhip_phy_packet *data, int length )
{
	// Force packet to be in tx scratch.
	if( data != (sfhip_phy_packet*)&scratchTX )
	{
		memcpy( &scratchTX, data, length );
		data = (sfhip_phy_packet*)&scratchTX;
	}
	uint8_t * d = (uint8_t*)data;
	uint8_t * dend = d + length;
	char buf[8];
	int bp = 0;
	int esc = 0;
	for( ; d != dend; )
	{
		if( esc )
		{
			buf[bp++] = esc;
			esc = 0;
		}
		else
		{
			uint8_t c = *(d++);
			if( c == 0xc0 )
			{
				buf[bp++] = 0xdb;
				esc = 0xdc; // ESC ESC_END
			}
			else if( c == 0xdb )
			{
				buf[bp++] = 0xdb;
				esc = 0xdd; // ESC ESC_ESC
			}
			else
			{
				buf[bp++] = c;
			}
		}

		// Check to flush buf.
		if( bp >= 7 )
		{
			_write( 0, buf, bp );
			bp = 0;
		}
	}
	buf[bp++] = 0xc0;
	_write( 0, buf, bp );

	return 0;
}

///////////////////////////////////////////////////////////////////////////////////////

int main( void )
{
	SystemInit();

//	eth_get_mac_address( (uint8_t *)&hip.self_mac );
	((uint32_t*)&hip.self_mac.mac[0])[0] =  ESIG->UNIID2;
	((uint16_t*)&hip.self_mac.mac[0])[2] =  ESIG->UNIID1>>16;
	hip.self_mac.mac[0] = (hip.self_mac.mac[0] & 0xfc) | 2; // Locally administered.

	// Need to printf.
	//DEBUGPRINT( "\xff\xff\xff\xff\xff\xff******* MAC: %02x:%02x:%02x:%02x:%02x:%02x\n\xc0", hip.self_mac.mac[0], hip.self_mac.mac[1], hip.self_mac.mac[2],
	//	hip.self_mac.mac[3], hip.self_mac.mac[4], hip.self_mac.mac[5] );

	const uint32_t ticks_per_ms = Ticks_from_Ms( 1 );
	const uint32_t ticks_per_poll = Ticks_from_Ms( 100 );
	uint32_t tick_time = SysTick->CNT;

	while ( 1 )
	{
		uint32_t now = SysTick->CNT;

		if ( TimeElapsed32( now, tick_time ) > 0 )
		{
			sfhip_tick( &hip, &scratchTX, 1 );
			tick_time = now + ticks_per_ms;
		}


		if( handleRX )
		{
			//printf( "\xff\xff\xff\xff\xff\xff******* %d [%02x %02x]  \xc0", handleRX, ((uint8_t*)&scratchRX)[0], ((uint8_t*)&scratchRX)[1] );
			sfhip_accept_packet( &hip, &scratchRX, handleRX );
			handleRX = 0;
		}

		poll_input();
	}
}

