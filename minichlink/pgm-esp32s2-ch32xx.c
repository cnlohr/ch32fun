#ifdef _WIN32
#include <winsock2.h>
#include <iphlpapi.h>	
#define sleep(x) Sleep(x * 1000)
#else
#include <netdb.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/time.h>
#endif

#include <stdint.h>
#include "hidapi.c"
#include "minichlink.h"
#include "ch5xx.h"
#include "chips.h"
#include "http/cnsslclient.h"
#include "http/cnhttpclient.h"
#include "serial_dev.h"
#include "terminalhelp.h"

#include <errno.h>
#include <signal.h>

#include "http/mdns.h"

#include "funprog/funprog_version.h"

#define CURRENT_VERSION ((PROGRAMMER_VERSION_MAJOR*10)+PROGRAMMER_VERSION_MINOR)

// Something about buffers. Previously we had buffers for HID only.
// The first byte there represents the report ID when sending,
// but in receiver buffer we filled it with length of reply data in bytes.
// Now we added 2 more transport options and header requirements are different there.
// Also we want to be able to receive buffers of more than 254 bytes.
// So as of now we leave constant 2 bytes header at the beginning of buffers,
// but for reverse compatibility HID is still uses only 1 byte header
// this why we add offset for it. Serial will be using 2 bytes header for length.
// Websocket doesn't need custom header, because it already has one at the protocol level

#define FUNPROG_BUFFER_SIZE      512
#define FUNPROG_HEADER_SIZE      2
#define FUNPROG_HID_OFFSET       (FUNPROG_HEADER_SIZE-1)
#define FUNPROG_WS_OFFSET        (FUNPROG_HEADER_SIZE)

#define FUNPROG_MDNS_TIMEOUT_US  500000

#define PROGRAMMER_TYPE_UNKNOWN  0
#define PROGRAMMER_TYPE_ESP32S2  1
#define PROGRAMMER_TYPE_CH32V003 2
#define PROGRAMMER_TYPE_CH570    3
#define PROGRAMMER_TYPE_ESP32    4
#define PROGRAMMER_TYPE_SWADGE   5
#define PROGRAMMER_TYPE_ATMEGA   6

#define HAS_MCO                  (1 << 12)
#define HAS_BLE                  (1 << 11)
#define HAS_WEB_UI               (1 << 10)
#define HAS_WEBSOCKET            (1 << 9)
#define HAS_USB_VENDOR           (1 << 8)
#define HAS_USB_HID              (1 << 7)
#define HAS_UPDI_SUPPORT         (1 << 5)
#define HAS_CH5xx_UNLOCK         (1 << 3)
#define HAS_CH5xx_OPTIONS        (1 << 2)
#define HAS_CH5xx_EEPROM         (1 << 1)
#define HAS_CH5xx_SUPPORT        (1 << 0)

typedef struct funprog_packet {
	size_t len;
	uint8_t * header;
	union
	{
		struct
		{
			uint8_t dummy;
			uint8_t header[1];
		} hid;
		struct
		{
			uint8_t header[2];
		} ws;
		struct
		{
			uint8_t header[2];
		} serial;
	};
	uint8_t data[FUNPROG_BUFFER_SIZE];
} funprog_packet_t;

char * programmer_name_string[7] = {
	"Unknown programmer",
	"ESP32S2-funprog",
	"rv003-funprog",
	"CH570-funprog",
	"ESP32-funprog",
	"ESP32S2-swadge",
	"ATMEGA-funprog",
};

#define DETAILED_DEBUG 0

enum FunprogTransport {
	TRANSPORT_USB_HID = 0,
	TRANSPORT_USB_VENDOR = 1,
	TRANSPORT_WEBSOCKET = 2,
	TRANSPORT_BLUETOOTH = 3,
	TRANSPORT_SERIAL = 4,
};

struct ESP32ProgrammerStruct
{
	void * internal;

	hid_device * hd;
	uint32_t state;
	// uint8_t commandbuffer[512];
	funprog_packet_t commandbuffer;
	uint32_t commandbuffersize; // Maximum possible request size
	int programmer_type;
	int commandplace; // Place in a buffer where next command/data will be written
	// uint8_t replybuffer[512];
	funprog_packet_t replybuffer;
	int replybuffersize; // Maximum possible reply size
	int replysize; // Expected reply size
	int replylen; // Reply length of received report

	int dev_version;
	int capabilities;
	enum FunprogTransport transport;
	struct cnhttpclientrequest * httpreq;
	struct cnhttpclientresponse * httpresp;
	serial_dev_t * serial;
};

int DefaultDelayUS( void * dev, int us );
int ESPFlushLLCommands( void * dev );

static inline int SRemain( struct ESP32ProgrammerStruct * e )
{
	return e->commandbuffersize - e->commandplace; // We will need room for EOF, but we can use this to detect overflows.
}

static inline void Write4LE( struct ESP32ProgrammerStruct * e, uint32_t val )
{
	if( SRemain( e ) < 4 ) return;
	uint8_t * d = e->commandbuffer.data + e->commandplace;
	d[0] = val & 0xff;
	d[1] = (val>>8) & 0xff;
	d[2] = (val>>16) & 0xff;
	d[3] = (val>>24) & 0xff;
	e->commandplace += 4;
}

static inline void Write2LE( struct ESP32ProgrammerStruct * e, uint16_t val )
{
	if( SRemain( e ) < 2 ) return;
	uint8_t * d = e->commandbuffer.data + e->commandplace;
	d[0] = val & 0xff;
	d[1] = (val>>8) & 0xff;
	e->commandplace += 2;
}

static inline void Write1( struct ESP32ProgrammerStruct * e, uint8_t val )
{
	if( SRemain( e ) < 1 ) return;
	uint8_t * d = e->commandbuffer.data + e->commandplace;
	d[0] = val & 0xff;
	e->commandplace ++;
}


static int ESPWriteReg32( void * dev, uint8_t reg_7_bit, uint32_t value )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( SRemain( eps ) < 5 ) ESPFlushLLCommands( eps );

	if( (eps->dev_version >> 8) > 4 ) reg_7_bit -= 1;
	Write1( eps, (reg_7_bit<<1) | 1 );
	Write4LE( eps, value );
	return 0;
}

int ESPReadReg32( void * dev, uint8_t reg_7_bit, uint32_t * commandresp )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( (eps->dev_version >> 8) > 4 ) reg_7_bit -= 1;
	ESPFlushLLCommands( eps );
	Write1( eps, (reg_7_bit<<1) | 0 );

	eps->replysize = 5;
	ESPFlushLLCommands( eps );


	if( eps->replylen < 5 )
	{
		return -9;
	}
	else
	{
		memcpy( commandresp, eps->replybuffer.data+1, 4 );
		return 0;
	}
}

int ESPReadAllCPURegisters( void * dev, uint32_t * regret )
{
	struct InternalState * iss = (struct InternalState*)(((struct ProgrammerStructBase*)dev)->internal);
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	ESPFlushLLCommands( dev );

	Write2LE( eps, 0x05fe ); // Void ESP's internal high level state.
	iss->statetag = STTAG( "RER2" ); // Void local high level state.

	ESPWriteReg32( dev, DMABSTRACTAUTO, 0x00000000 ); // Disable Autoexec.
	MCF.DetermineChipType( dev );
	int i;
	for( i = 0; i < iss->nr_registers_for_debug; i++ )
	{
		ESPWriteReg32( dev, DMCOMMAND, 0x00220000 | 0x1000 | i ); // Read xN into DATA0.
		Write1( eps, (DMDATA0<<1) | 0 );
	}
	ESPWriteReg32( dev, DMCOMMAND, 0x00220000 | 0x7b1 ); // Read xN into DATA0.
	Write1( eps, (DMDATA0<<1) | 0 );
	eps->replysize = iss->nr_registers_for_debug;
	ESPFlushLLCommands( eps );
	if( eps->replylen != (iss->nr_registers_for_debug+1)*5 )
	{
		fprintf( stderr, "Error: Weird reply trying to read all CPU registers (%d/%d)\n", eps->replylen, (iss->nr_registers_for_debug+1)*5 );
		return -1;
	}
	uint8_t * e = eps->replybuffer.data;
	for( i = 0; i < iss->nr_registers_for_debug + 1; i++ )
	{
		if( *e )
		{
			fprintf( stderr, "Error reading reg at %d %d\n", i, *e );
			return -2;
		}
		e++;
		memcpy( regret + i, e, 4 );
		e += 4;
	}
	return 0;
}

int DefaultReadBinaryBlob( void * dev, uint32_t address_to_read_from, uint32_t read_size, uint8_t * blob );
int ESPReadBinaryBlob( void * dev, uint32_t address_to_read_from, uint32_t read_size_in, uint8_t * blob )
{
	int read_size = read_size_in;
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	uint32_t address_to_read_from_2 = address_to_read_from;
	uint8_t * blob_2 = blob;
	int r = 0;

	if( read_size == 0 )
	{
		return 0;
	}

	if( address_to_read_from_2 & 3 )
	{
		// We have to read out the first few bits.
		int nrb2r = 4 - (address_to_read_from_2 & 3);
		if( nrb2r > read_size ) nrb2r = read_size;
		r = DefaultReadBinaryBlob( dev, address_to_read_from_2, nrb2r, blob_2 ); // Correct me if I'm wrong, but before the change id didn't make sense
		if( r )	return r;
		address_to_read_from_2 += nrb2r;
		blob_2 += nrb2r;
		read_size -= nrb2r;
	}

	if( read_size <= 0 )
	{
		return 0;
	}

	int words = read_size / 4;

	ESPFlushLLCommands( dev );
	int w = 0;
	int words_this_group = 0;
	while( w <= words )
	{
		if( w < words )
		{
			Write2LE( eps, 0x09fe );
			Write4LE( eps, address_to_read_from_2 );
			address_to_read_from_2 += 4;
			read_size -= 4;
			words_this_group++;
		}
		if( ( SRemain( eps ) < 8 ) || ( words_this_group * 5 > eps->replybuffersize - 4 ) || w == words )
		{
			eps->replysize = words_this_group * 5;
			ESPFlushLLCommands( dev );
			uint8_t * resp = eps->replybuffer.data;
			int i;
			for( i = 0; i < words_this_group; i++ )
			{
				if( resp[0] )
				{
					return resp[0];
				}
				memcpy( blob_2, resp + 1, 4 );
				resp += 5;
				blob_2 += 4;
			}
			words_this_group = 0;
		}
		w++;
	}
	if( read_size > 0 )
	{
		r = DefaultReadBinaryBlob( dev, address_to_read_from_2, read_size, blob_2 );
		if( r )	return r;
	}

	return 0;
}

int FunReadBinaryBlob( void * dev, uint32_t address_to_read_from, uint32_t read_size_in, uint8_t * blob )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( eps->dev_version < 0x532 ) return ESPReadBinaryBlob( dev, address_to_read_from, read_size_in, blob );
	if( read_size_in == 0 )
	{
		return 0;
	}

	int to_read = read_size_in;
	int pos = 0;

	ESPFlushLLCommands( dev );
	while( to_read )
	{
		uint16_t read_len = (to_read > (eps->replybuffersize - 2))?(eps->replybuffersize - 2):to_read;
		Write2LE( eps, 0x14fe );
		Write4LE( eps, address_to_read_from + pos );
		Write2LE( eps, read_len );
		eps->replysize = read_len + 1;
		ESPFlushLLCommands( dev );

		if( eps->replylen < read_len )
		{
			return -9;
		}

		if( eps->replybuffer.data[0] )
		{
			return (int8_t)eps->replybuffer.data[0];
		}

		memcpy( blob+pos, &eps->replybuffer.data[1], read_len );
		to_read -= read_len;
		pos += read_len;
	}

	return 0;
}


int ESPFlushLLCommands( void * dev )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( eps->commandplace > eps->commandbuffersize )
	{
		fprintf( stderr, "Error: Command buffer overflow: %d\n", eps->commandplace );
		return -5; 
	}

	if( eps->commandplace == 0 ) return 0;
	
	int r;

	if( eps->transport == TRANSPORT_USB_HID )
	{
		uint8_t descriptor = 0xad; // Default ID, should work on all legacy firmwares
		int buffer_size = eps->commandbuffersize;

		if( (eps->dev_version >> 8) >= 5 )
		{
			if( !(eps->capabilities&(PROGRAMMER_TYPE_SWADGE<<12)) )
			{
				if( (eps->commandplace) <= 7 )
				{
					descriptor = 0xaa;
					buffer_size = 8;
				}
				else if ( (eps->commandplace) <= 63 )
				{
					descriptor = 0xab;
					buffer_size = 64;
				}
				else if ( (eps->commandplace) <= 78 )
				{
					descriptor = 0xad;
					buffer_size = 79;
				}
				else if ( (eps->commandplace) <= 127 )
				{
					descriptor = 0xac;
					buffer_size = 128;
				}
				else
				{
					descriptor = 0xae;
					buffer_size = 264;
				}
			}
			else if( (eps->capabilities&(PROGRAMMER_TYPE_SWADGE<<12)) )
			{
				if ( (eps->commandplace) <= 78 )
				{
					descriptor = 0xad;
					buffer_size = 79;
				}
				else
				{
					descriptor = 0xae;
					buffer_size = 264;
				}
			}
		}

		eps->commandbuffer.hid.header[0] = descriptor; // Key report ID
		memset( eps->commandbuffer.data + eps->commandplace, 0xff, buffer_size - eps->commandplace );

#if DETAILED_DEBUG
		int i;
		printf( "CHAL: %d", eps->commandplace );
		for( i = 0; i < eps->commandplace; i++ )
		{
			if( ( i & 0xff ) == 0 ) printf( "\n" );
			printf( "%02x ", eps->commandbuffer.data[i] );
		}
		printf("\n" );
#endif

		r = hid_send_feature_report( eps->hd, eps->commandbuffer.hid.header, buffer_size);

		if( r < 0 )
		{
			fprintf( stderr, "Error: Got error %d when sending hid feature report.\n", r );
			exit( -9 );
		}
	retry_hid:
		// fprintf( stderr, "replysize = %d\n", eps->replysize );
		if( eps->replysize < 7 ) eps->replysize = 7;
		eps->replybuffer.hid.header[0] = descriptor; // Key report ID
		if( eps->replysize > buffer_size ) buffer_size = eps->replysize;
		// r = hid_get_feature_report( eps->hd, eps->replybuffer, eps->replysize + 1 ); // This is small optimization, but it doesn't gain us much. Will try it with bigger read/write amounts and remove it if it proves insignificant.

		r = hid_get_feature_report( eps->hd, eps->replybuffer.hid.header, buffer_size+sizeof(eps->replybuffer.hid.header) );

#if DETAILED_DEBUG
		printf( "RESP: %d %d", (int)r, (int)eps->replybuffer.hid.header[0] );
		for( int i = 0; i < eps->replybuffer.hid.header[0]; i++ )
		{
			if( (i % 16) == 0 ) printf( "\n" );
			printf( "%02x ", eps->replybuffer.data[i] );
		}
		printf( "\n" );
#endif

		if( eps->replybuffer.hid.header[0] == 0xff ) goto retry_hid;
		if( r < 0 )
		{
			fprintf( stderr, "Error: Got error %d when getting hid feature report. (Size %d/%d)\n", r, eps->commandbuffersize, eps->replybuffersize );
			return r;
		}
		eps->replylen = eps->replybuffer.hid.header[0];
	}
	else if( eps->transport == TRANSPORT_WEBSOCKET )
	{
#if DETAILED_DEBUG
		printf( "CHAL: %d", eps->commandplace );
		for( int i = 0; i < eps->commandplace; i++ )
		{
			if( ( i & 0xff ) == 0 ) printf( "\n" );
			printf( "%02x ", eps->commandbuffer.data[i] );
		}
		printf("\n" );
#endif
retry_ws:
		r = CNHTTPClientWSSend( eps->httpresp, (const char*)eps->commandbuffer.ws.header, eps->commandplace+sizeof(eps->commandbuffer.ws.header), 2 );

		if( r < 0 )
		{
			fprintf( stderr, "Error: Got error %d when sending data to websocket.\n", r );
			exit( -9 );
		}
		int len = CNHTTPClientWSRecv( eps->httpresp, (char*)eps->replybuffer.header, eps->replybuffersize+sizeof(eps->replybuffer.header) );
		if( eps->replybuffer.ws.header[0] == 0xff ) goto retry_ws;

		if( len < 0 )
		{
			fprintf( stderr, "Error: Got error %d when receiving data from websocket.\n", r );
			exit( -9 );
		}
#if DETAILED_DEBUG
		printf( "RESP: %d %d", (int)r, len );
		printf( " [%02x %02x] ", eps->replybuffer.ws.header[0], eps->replybuffer.ws.header[1] );
		for( int i = 0; i < len-2; i++ )
		{
			if( (i % 16) == 0 ) printf( "\n" );
			printf( "%02x ", eps->replybuffer.data[i] );
		}
		printf( "\n" );
#endif
		eps->replylen = eps->replybuffer.ws.header[0]<<8 | eps->replybuffer.ws.header[1]; // Include the header byte.
	}
	else if( eps->transport == TRANSPORT_SERIAL )
	{
		int len = eps->commandplace;
		int serial_retries = 10;
		// if( len < 8 ) {
		// 	memset(eps->commandbuffer+len+1, 0xff, 8-len);
		// 	len = 8;
		// }
		eps->commandbuffer.serial.header[0] = (len >> 8);
		eps->commandbuffer.serial.header[1] = len;

#if DETAILED_DEBUG
		printf( "CHAL: %d", eps->commandplace );
		for( int i = 0; i < len; i++ )
		{
			if( ( i & 0xff ) == 0 ) printf( "\n" );
			printf( "%02x ", eps->commandbuffer.data[i] );
		}
		printf("\n" );
#endif

		serial_dev_write( eps->serial, eps->commandbuffer.serial.header, len+2 );
	retry_serial_read:
		r = serial_dev_read( eps->serial, eps->replybuffer.serial.header, 2);
		if( r == -1 )
		{
			fprintf( stderr, "Failed to read len form serial\n" );
			return -1;
		}
		len = (eps->replybuffer.serial.header[0]<<8) | eps->replybuffer.serial.header[1];
		if( !len && eps->replysize && serial_retries-- ) 
		{
			// fprintf(stderr, "len = %u, replysize = %u retry_serial_read\n", len, eps->replysize);
			goto retry_serial_read;
		}
		r = serial_dev_read( eps->serial, eps->replybuffer.data, len);
		if( r == -1 )
		{
			fprintf( stderr, "Failed to read data form serial\n" );
			return -1;
		}
#if DETAILED_DEBUG
		printf( "RESP: %d %d", (int)r, len );
		for( int i = 0; i < len-2; i++ )
		{
			if( (i % 16) == 0 ) printf( "\n" );
			printf( "%02x ", eps->replybuffer.data[i] );
		}
		printf( "\n" );
#endif
		eps->replylen = len; // Include the header byte.
		// serial_dev_flush_rx(eps->serial);
	}
	else
	{
		return -1;
	}

	eps->commandplace = 0;
	eps->replysize = 0;
	
	return r;
}

int ESPControl3v3( void * dev, int bOn )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( SRemain( eps ) < 2 )
		ESPFlushLLCommands( eps );

	if( bOn )
		Write2LE( eps, 0x03fe );
	else
		Write2LE( eps, 0x02fe );
	return 0;
}

int ESPReadWord( void * dev, uint32_t address_to_read, uint32_t * data )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( SRemain( eps ) < 6 )
		ESPFlushLLCommands( eps );

	Write2LE( eps, 0x09fe );
	Write4LE( eps, address_to_read );
	eps->replysize += 5;{}
	ESPFlushLLCommands( eps );

	if( eps->replylen < 5 )
	{
		return -9;
	}
	int tail = eps->replylen-5;
	memcpy( data, eps->replybuffer.data + tail + 1, 4 );
	return (int8_t)eps->replybuffer.data[tail];
}

int ESPWriteWord( void * dev, uint32_t address_to_write, uint32_t data )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( SRemain( eps ) < 10 )
		ESPFlushLLCommands( eps );

	Write2LE( eps, 0x08fe );
	Write4LE( eps, address_to_write );
	Write4LE( eps, data );
	eps->replysize += 2;
	return 0;
}


static int ESPDelayUS( void * dev, int microseconds )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	if( SRemain( eps ) < 6 )
		ESPFlushLLCommands( eps );

	Write2LE( eps, 0x04fe );
	Write2LE( eps, microseconds );
	return 0;
}


static int ESPWaitForFlash( void * dev )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	if( SRemain( eps ) < 2 )
		ESPFlushLLCommands( eps );
	Write2LE( eps, 0x06fe );
	return 0;
}

static int ESPWaitForDoneOp( void * dev, int ignore )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	if( SRemain( eps ) < 2 )
		ESPFlushLLCommands( dev );
	Write2LE( eps, 0x07fe );
	return 0;
}


int ESPExit( void * dev )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	ESPFlushLLCommands( dev );
	Write2LE( eps, 0xeffe );
	ESPFlushLLCommands( dev );
	if( eps->transport == TRANSPORT_USB_HID )
	{
		hid_close( eps->hd );
	}
	else if( eps->transport == TRANSPORT_SERIAL )
	{
		serial_dev_close( eps->serial );
	}
	else if( eps->transport == TRANSPORT_WEBSOCKET )
	{
		CNHTTPClientCleanup( eps->httpresp );
		CNSSLShutdown();
	}
	free( eps );
	return 0;
}

int ESPBlockWrite64( void * dev, uint32_t address_to_write, const uint8_t * data )
{
	int writeretry = 0;
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	ESPFlushLLCommands( dev );

retry:
	if( (eps->dev_version >= 0x500) && InternalIsMemoryErased( (struct InternalState*)eps->internal, address_to_write ) )
	{
		Write2LE( eps, 0x12fe );
		Write1( eps, 64 );
		Write1( eps, 0 );
	}
	else
	{
		Write2LE( eps, 0x0bfe );
	}

	Write4LE( eps, address_to_write );

	int i;
	int timeout = 0;
	for( i = 0; i < 64; i++ ) Write1( eps, data[i] );

	InternalMarkMemoryNotErased( (struct InternalState*)eps->internal, address_to_write );

	do
	{
		eps->replysize = 2;
		ESPFlushLLCommands( dev );
		timeout++;
		if( timeout > 1000 )
		{
			fprintf( stderr, "Error: Timed out block-writing 64\n" );
			return -49;
		}
	} while( eps->replylen < 1 );

	if( eps->replybuffer.data[0] )
	{
		fprintf( stderr, "Error: Got code %d from funprog write algo. %d - [%02x %02x %02x]\n", (char)eps->replybuffer.data[0], eps->replylen, eps->replybuffer.data[1], eps->replybuffer.data[2], eps->replybuffer.data[3] );
		if( writeretry < 10 )
		{
			writeretry++;
			goto retry;
		}
	}

	return (char)eps->replybuffer.data[0];
}

int ESPVoidHighLevelState( void * dev )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	Write2LE( eps, 0x05fe );
	ESPFlushLLCommands( dev );
	DefaultVoidHighLevelState( dev );
	return 0;
}

int ESPVendorCommand( void * dev, const char * cmd )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	char command[10] = { 0 };
	char tbuf[10] = { 0 };
	int fields[10];
	char c;
	int i = 0;
	int f = 0;
	uint16_t len = (uint16_t)(strlen(cmd) & 0xffff);
	const char * cmd_orig = cmd;

	while( (c = *cmd++) )
	{
		if( c == ':' ) break;
		if( c == '\0' ) break;
		if( i + 1 >= sizeof( command )) break;
		command[i++] = c;
		command[i] = 0;
	}
	i = 0;
	f = 0;
	while( 1 )
	{
		c = *cmd++;
		if( c == ':' || c == '\0' )
		{
			fields[f++] = SimpleReadNumberInt( tbuf,  0 );
			puts( tbuf );
			if( f == 10 ) break; 
			tbuf[0] = 0;
			i = 0;
			if( c == '\0' ) break;
			continue;
		}
		if( i + 1 >= sizeof( tbuf )) break;
		tbuf[i++] = c;
		tbuf[i] = 0;
	}
	ESPFlushLLCommands( dev );
	if( strcasecmp( command, "ECLK" ) == 0 )
	{
		fprintf( stderr, "Got Vendor Command \"ECLK\"\n" );
		if( !(eps->capabilities & HAS_MCO) )
		{
			fprintf(stderr, "This programmer doesn't have MCO function\n" );
			return -1;
		}
		fprintf( stderr, "Setting up external clock on pin.\n" );
		if( f < 5 )
		{
			fprintf( stderr, "Error: Need fields :use_apll:sdm0:sdm1:sdm2:odiv try 1:0:0:8:3 for 24MHz\n" );
			fprintf( stderr, "Definition:\nuse_apll = Configures APLL = 480 / 4 = 120\n\
			                  40 * (SDM2 + SDM1/(2^8) + SDM0/(2^16) + 4) / ( 2 * (ODIV+2) );\n\
			                  Datasheet recommends that numerator is between 300 and 500MHz.\n" );
			return -9;
		}
		Write2LE( dev, 0x0cfe );
		Write1( dev, fields[0] );
		Write1( dev, fields[1] );
		Write1( dev, fields[2] );
		Write1( dev, fields[3] );
		Write1( dev, fields[4] );
		Write1( dev, 0 );
		Write1( dev, 0 );
		Write1( dev, 0 );
		ESPFlushLLCommands( dev );
	}
	else
	{
		if( len > eps->commandbuffersize - eps->commandplace - 4 )
		{
			fprintf( stderr, "Vendor command is too long\n" );
			return -1;
		}
		fprintf( stderr, "Got Custom Vendor Command: \"%s\"\n", cmd_orig );
		Write2LE( dev, 0xeefe );
		Write2LE( dev, len );
		for( int i = 0; i < len; i++) Write1( dev, cmd_orig[i] );
		ESPFlushLLCommands( dev );
	}
	return 0;
}

int ESPBinaryVendorCommand( void * dev, const uint8_t * command, unsigned len, uint8_t ** obptr, unsigned maxoutlen )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	ESPFlushLLCommands( dev );

	if( SRemain( dev ) < 4 + len )
		return -4;

	memset( eps->replybuffer.data, 0, sizeof(eps->replybuffer.data) );
	Write2LE( dev, 0xeefe );
	Write2LE( dev, len );
	memcpy( eps->commandbuffer.data + eps->commandplace, command, len );
	eps->commandplace += len;
	ESPFlushLLCommands( dev );

	if( obptr )
	{
		if( maxoutlen < eps->replylen )
			return -5;

		uint8_t * bd = eps->replybuffer.data;
		memcpy( *obptr, bd, eps->replylen );
		*obptr += eps->replylen;
	}

	return eps->replylen;
}


int ESPPollTerminal( void * dev, uint8_t * buffer, int maxlen, uint32_t leaveflagA, int leaveflagB )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	ESPFlushLLCommands( dev );
	Write1( dev, 0xfe );
	Write1( dev, 0x0d );
	Write4LE( dev, leaveflagA );
	Write4LE( dev, leaveflagB );
	Write1( dev, 0xff );

	eps->replysize = eps->replybuffersize;
	ESPFlushLLCommands( dev );

	int rlen = eps->replylen;
	if( rlen < 1 ) return -8;

#if 0
	int i;

	printf( "RESP (ML %d): %d\n", maxlen,eps->replybuffer[0] );

	for( i = 0; i < eps->replybuffer[0]; i++ )
	{
		printf( "%02x ", eps->replybuffer[i+1] );
		if( (i % 16) == 15 ) printf( "\n" );
	}
	printf( "\n" );
#endif

	int errc = eps->replybuffer.data[0];
	if( errc > 7 ) return -7;

	if( rlen - 1 >= maxlen ) return -6; 

	memcpy( buffer, eps->replybuffer.data + 1, rlen - 1 );

	return rlen - 1;
}

extern void ch570_disable_read_protection( void * dev );
void esp_ch570_disable_read_protection( void * dev )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( !(eps->capabilities & HAS_CH5xx_UNLOCK) ) return ch570_disable_read_protection( dev );

	ESPFlushLLCommands( eps );
	Write2LE( eps, 0x27fe );
	ESPFlushLLCommands( eps );
}

extern int ch5xx_read_eeprom(void * dev, uint32_t addr, uint8_t* buffer, uint32_t len);
int esp_ch5xx_read_eeprom( void * dev, uint32_t addr, uint8_t* buffer, uint8_t len )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( !(eps->capabilities & HAS_CH5xx_EEPROM) || eps->dev_version < 0x532 ) return ch5xx_read_eeprom( dev, addr, buffer, len );

	if( len == 0 )
	{
		return 0;
	}

	int to_read = len;
	int pos = 0;

	ESPFlushLLCommands( dev );
	while( to_read )
	{
		uint16_t read_len = (to_read > (eps->replybuffersize - 2))?(eps->replybuffersize - 2):to_read;
		Write2LE( eps, 0x23fe );
		Write4LE( eps, addr + pos );
		Write2LE( eps, read_len );
		eps->replysize = read_len + 1;
		ESPFlushLLCommands( dev );

		if( eps->replylen < read_len )
		{
			return -9;
		}

		if( eps->replybuffer.data[0] )
		{
			return (int8_t)eps->replybuffer.data[0];
		}

		memcpy( buffer+pos, &eps->replybuffer.data[1], read_len );
		to_read -= read_len;
		pos += read_len;
	}

	return 0;
}

extern int ch5xx_read_options_bulk( void * dev, uint32_t addr, uint8_t* buffer, uint32_t len );
int esp_ch5xx_read_options_bulk( void * dev, uint32_t addr, uint8_t* buffer, uint32_t len )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	if( !(eps->capabilities & HAS_CH5xx_OPTIONS) || eps->dev_version < 0x532 ) return ch5xx_read_options_bulk( dev, addr, buffer, len );

	if( len == 0 )
	{
		return 0;
	}

	int to_read = len;
	int pos = 0;

	ESPFlushLLCommands( dev );
	while( to_read )
	{
		uint16_t read_len = (to_read > (eps->replybuffersize - 2))?(eps->replybuffersize - 2):to_read;
		Write2LE( eps, 0x24fe );
		Write4LE( eps, addr + pos );
		Write2LE( eps, read_len );
		eps->replysize = read_len + 1;
		ESPFlushLLCommands( dev );

		if( eps->replylen < read_len )
		{
			return -9;
		}

		if( eps->replybuffer.data[0] )
		{
			return (int8_t)eps->replybuffer.data[0];
		}

		memcpy( buffer+pos, &eps->replybuffer.data[1], read_len );
		to_read -= read_len;
		pos += read_len;
	}

	return 0;
}

int esp_ch5xx_write_flash(void * dev, uint32_t start_addr, uint8_t* data, uint32_t len, uint8_t mode)
{
	int writeretry = 0;
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	ESPFlushLLCommands( dev );

	uint32_t pos = 0;
	while( pos < len )
	{
retry:

		if( mode == 0 )
			Write2LE( eps, 0x20fe );
		else
			Write2LE( eps, 0x21fe );
		Write4LE( eps, start_addr + pos );
		Write1( eps, 0 ); // Optional byte for specifying write length

		int i;
		int timeout = 0;
		for( i = 0; i < 256; i++ ) Write1( eps, data[i + pos] );
		// fprintf( stderr, "%d\n", eps->commandplace);
		// fprintf( stderr, "%02x %02x %02x %02x %02x %02x %02x %02x\n", eps->commandbuffer[0], eps->commandbuffer[1], eps->commandbuffer[2], eps->commandbuffer[3], eps->commandbuffer[4], eps->commandbuffer[5], eps->commandbuffer[6], eps->commandbuffer[7] );

		do
		{
			eps->replysize = 2;
			ESPFlushLLCommands( dev );
			timeout++;
			if( timeout > 1000 )
			{
				fprintf( stderr, "Error: Timed out writhing flash to ch5xx\n" );
				return -49;
			}
		} while( eps->replylen < 1 );

		if( eps->replybuffer.data[0] )
		{
			fprintf( stderr, "Error: Got code %d from funprog write algo. %d [%02x %02x %02x]\n", (char)eps->replybuffer.data[0], eps->replylen, eps->replybuffer.data[1], eps->replybuffer.data[2], eps->replybuffer.data[3] );
			for (int i = 0; i < 256; i++)
			{
				fprintf(stderr, "%02x ", data[i + pos]);
			}
			fprintf(stderr, "\n");
			return -1;
			if( writeretry < 10 )
			{
				writeretry++;
				goto retry;
			}
		}
		fprintf( stderr, "." );
		pos += 256;
	}

	return (char)eps->replybuffer.data[0];
}

void esp_ch5xx_end_write( void * dev )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	ESPFlushLLCommands( eps );
	Write2LE( eps, 0x22fe );
	ESPFlushLLCommands( eps );
}

int ESPSetClock( void * dev, uint32_t clock )
{
	struct InternalState * iss = (struct InternalState*)(((struct ProgrammerStructBase*)dev)->internal);
	if( iss->debugger ) return 0;
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	if( iss->target_chip->protocol == PROTOCOL_CH5xx )
	{
		if( SRemain( eps ) < 6 )
			ESPFlushLLCommands( eps );

		Write2LE( eps, 0x28fe );
		Write4LE( eps, clock );
		eps->replysize += 2;
		ESPFlushLLCommands( eps );
		return (int8_t)eps->replybuffer.data[0];
	}
	return 0;
}

int ESPCH5xxErase( void * dev, uint32_t addr, uint32_t len, int type )
{
	struct InternalState * iss = (struct InternalState*)(((struct ProgrammerStructBase*)dev)->internal);
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	
	enum MemoryArea area = DEFAULT_AREA;
	if( type == 1 )
	{
		printf("Whole-chip erase\n");
		addr = iss->target_chip->flash_offset;
		len = iss->target_chip->flash_size;
	}
	else
	{
		if( iss->current_area == 0 ) DetectMemoryArea( dev, addr );
		area = iss->current_area;
	}

	if( SRemain( eps ) < 11 )
			ESPFlushLLCommands( eps );

	Write2LE( eps, 0x25fe );
	Write4LE( eps, addr );
	Write4LE( eps, len );
	Write1( eps, (uint8_t)area );
	eps->replysize += 2;
	ESPFlushLLCommands( eps );

	return (int8_t)eps->replybuffer.data[0];
}

int ESPCH5xxWriteBinaryBlob(void * dev, uint32_t address_to_write, uint32_t blob_size, const uint8_t * blob) {
	struct InternalState * iss = (struct InternalState*)(((struct ProgrammerStructBase*)dev)->internal);

	int ret = 0;

	if (blob_size == 0) return 0;

	if (!iss->current_area || iss->debugger) DetectMemoryArea(dev, address_to_write);
	if (!CheckMemoryLocation(dev, 0, address_to_write, blob_size)) {
		fprintf(stderr, "Data doesn't fit into memory location\n");
		return -1;
	}

	MCF.SetClock(dev, 0);

	uint8_t write_mode = 0;

	uint32_t sector_size = iss->target_chip->sector_size;
	if (iss->current_area == RAM_AREA) sector_size = 4;
	uint8_t* start_pad = malloc(sector_size);
	uint8_t* end_pad = malloc(sector_size);
	
	uint32_t spad = address_to_write - ((address_to_write / sector_size) * sector_size);
	uint32_t epad = (address_to_write + blob_size) - ((address_to_write + blob_size) / sector_size) * sector_size;
	uint32_t new_blob_size = blob_size;

	if (iss->target_chip_type == CHIP_CH570) {
		uint32_t options = 0;
		MCF.ReadWord(dev, 0x40001058, &options);
		if ((options&0x800000) || (options&0x200000)) {
			printf("Flash is write/read protected. You may need to remove protection using 'minichlink -p' %08x\n", options); 
			return -1;
		}
	}

	if (iss->current_area == PROGRAM_AREA || iss->current_area == BOOTLOADER_AREA) {
		if (iss->current_area == BOOTLOADER_AREA) {
			uint8_t info_reg = 0;
			MCF.ReadByte(dev, R8_GLOB_CFG_INFO, &info_reg);
			if (!(info_reg & (1<<5))) {
				fprintf(stderr, "You need to be in bootloader mode to flash to BOOTLOADER partition.\n R8_GLOB_CFG_INFO = %02x\n", info_reg);
				ret = -2;
				goto end;
			} else {
				write_mode = 0;
			}
		} else {
			if (!iss->debugger) write_mode = 1;
			else write_mode = 0;
		}

		// Uncomment this if you want to use the non-blob (manaul) operations.
		//write_mode = 0;

		if (spad) {
			if (spad + blob_size <= sector_size) {
				MCF.ReadBinaryBlob(dev, (address_to_write - spad), sector_size, start_pad);
				memcpy(start_pad + spad, blob, blob_size);
				epad = 0;
			} else {
				MCF.ReadBinaryBlob(dev, (address_to_write - spad), spad, start_pad);
				memcpy(start_pad + spad, blob, sector_size - spad);
			}
			if (new_blob_size >= sector_size - spad) new_blob_size -= sector_size - spad;
			else new_blob_size = 0;
		}
		if (epad) {
			if (new_blob_size) memcpy(end_pad, blob + (blob_size - epad), epad);
			MCF.ReadBinaryBlob(dev, (address_to_write + blob_size), sector_size - epad, end_pad + epad);
			if (new_blob_size >= epad) new_blob_size -= epad;
			else new_blob_size = 0;
		}

		ESPCH5xxErase(dev, address_to_write, blob_size, 0);
		if (spad) {
			esp_ch5xx_write_flash(dev, address_to_write - spad, start_pad, sector_size, write_mode);
			if (spad + blob_size > sector_size)
				esp_ch5xx_write_flash(dev, address_to_write + (sector_size - spad), (uint8_t*)(blob + (sector_size - spad)), new_blob_size, write_mode);
		} else {
			esp_ch5xx_write_flash(dev, address_to_write, (uint8_t*)(blob), new_blob_size, write_mode);
		}
		if (epad) esp_ch5xx_write_flash(dev, (address_to_write + blob_size) - epad, end_pad, sector_size, write_mode);
		
		// ch5xx_verify_data(dev, address_to_write, blob, blob_size);
	} else if (iss->current_area == BOOTLOADER_AREA) {
		fprintf(stderr, "Can't write to Bootloader area on these chips (yet?)\n");
		ret = -2;
		goto end;
	} else if (iss->current_area == OPTIONS_AREA) {
		
		if (spad) {
			if (spad + blob_size <= sector_size) {
				esp_ch5xx_read_options_bulk(dev, (address_to_write - spad), start_pad, sector_size);
				memcpy(start_pad + spad, blob, blob_size);
				epad = 0;
			} else {
				esp_ch5xx_read_options_bulk(dev, (address_to_write - spad), start_pad, spad);
				memcpy(start_pad + spad, blob, sector_size - spad);
			}
			if (new_blob_size >= sector_size - spad) new_blob_size -= sector_size - spad;
			else new_blob_size = 0;
		}
		if (epad) {
			if (new_blob_size) memcpy(end_pad, blob + (blob_size - epad), epad);
			esp_ch5xx_read_options_bulk(dev, (address_to_write + blob_size), end_pad + epad, sector_size - epad);
			if (new_blob_size >= epad) new_blob_size -= epad;
			else new_blob_size = 0;
		}

		ESPCH5xxErase(dev, address_to_write, blob_size, 0);
		if (spad) {
			esp_ch5xx_write_flash(dev, address_to_write - spad, start_pad, sector_size, write_mode);
			if (spad + blob_size > sector_size)
				esp_ch5xx_write_flash(dev, address_to_write + (sector_size - spad), (uint8_t*)(blob + (sector_size - spad)), new_blob_size, write_mode);
		} else {
			esp_ch5xx_write_flash(dev, address_to_write, (uint8_t*)(blob), new_blob_size, write_mode);
		}
		if (epad) esp_ch5xx_write_flash(dev, (address_to_write + blob_size) - epad, end_pad, sector_size, write_mode);
		
	} else if (iss->current_area == EEPROM_AREA) {

		if (spad) {
			if (spad + blob_size <= sector_size) {
				esp_ch5xx_read_eeprom(dev, (address_to_write - spad), start_pad, sector_size);
				memcpy(start_pad + spad, blob, blob_size);
				epad = 0;
			} else {
				esp_ch5xx_read_eeprom(dev, (address_to_write - spad), start_pad, spad);
				memcpy(start_pad + spad, blob, sector_size - spad);
			}
			if (new_blob_size >= sector_size - spad) new_blob_size -= sector_size - spad;
			else new_blob_size = 0;
		}
		if (epad) {
			if (new_blob_size) memcpy(end_pad, blob + (blob_size - epad), epad);
			esp_ch5xx_read_eeprom(dev, (address_to_write + blob_size), end_pad + epad, sector_size - epad);
			if (new_blob_size >= epad) new_blob_size -= epad;
			else new_blob_size = 0;
		}

		ESPCH5xxErase(dev, address_to_write, blob_size, 0);
		if (spad) {
			esp_ch5xx_write_flash(dev, address_to_write - spad, start_pad, sector_size, write_mode);
			if (spad + blob_size > sector_size)
				esp_ch5xx_write_flash(dev, address_to_write + (sector_size - spad), (uint8_t*)(blob + (sector_size - spad)), new_blob_size, write_mode);
		} else {
			esp_ch5xx_write_flash(dev, address_to_write, (uint8_t*)(blob), new_blob_size, write_mode);
		}
		if (epad) esp_ch5xx_write_flash(dev, (address_to_write + blob_size) - epad, end_pad, sector_size, write_mode);

	} else if (iss->current_area == RAM_AREA) {
		if (spad) {
			for (int i = 0; i < spad; i++) {
				ret = MCF.WriteByte(dev, address_to_write+i, *((uint8_t*)(blob+i)));
				if (ret) {
					fprintf(stderr, "Error on WriteByte while writing to RAM.\n");
					goto end;
				}
			}
		} 
		for (int i = 0; i < blob_size-spad-epad; i += 4) {
			ret = MCF.WriteWord(dev, address_to_write+spad+i, *((uint32_t*)(blob+spad+i)));
			if (ret) {
				fprintf(stderr, "Error on WriteWord while writing to RAM.\n");
				goto end;
			}
		}
		if (epad) {
			uint32_t epad_address = address_to_write + blob_size - epad;
			for (int i = 0; i < spad; i++) {
				ret = MCF.WriteByte(dev, epad_address + i, *((uint8_t*)(blob + epad_address + i)));
				if (ret) {
					fprintf(stderr, "Error on WriteByte while writing to RAM.\n");
					goto end;
				}
			}
		}
	} else {
		fprintf(stderr, "Unknown memory region. Not writing.\n");
		ret = -2;
		goto end;
	}

	fprintf(stderr, "\nDone writing\n");
end:
	free(start_pad);
	free(end_pad);

	esp_ch5xx_end_write( dev );

	return ret;
}

int ESPCH5xxReadBinaryBlob( void * dev, uint32_t address_to_read_from, uint32_t read_size, uint8_t* blob )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct*)dev;
	struct InternalState * iss = (struct InternalState*)(((struct ProgrammerStructBase*)dev)->internal);
	int ret = 0;
	
	if (!iss->current_area) DetectMemoryArea(dev, address_to_read_from);
	if (!CheckMemoryLocation(dev, 0, address_to_read_from, read_size)) {
		fprintf(stderr, "Requested location should be within one memory area. Aborting\n");
		ret = -1;
		goto end;
	}
	MCF.SetClock(dev, 0);
	if (iss->current_area == OPTIONS_AREA) {
		if( eps->capabilities & HAS_CH5xx_OPTIONS )
			ret = esp_ch5xx_read_options_bulk(dev, address_to_read_from, blob, read_size);
		else
			ret = ch5xx_read_options_bulk(dev, address_to_read_from, blob, read_size);
	} else if (iss->current_area == EEPROM_AREA) {
		if( eps->capabilities & HAS_CH5xx_EEPROM )
			ret = esp_ch5xx_read_eeprom(dev, address_to_read_from, blob, read_size);
		else
			ret = ch5xx_read_eeprom(dev, address_to_read_from, blob, read_size);
	} else if (iss->current_area == PROGRAM_AREA || iss->current_area == RAM_AREA || iss->current_area == BOOTLOADER_AREA) {
		if( eps->dev_version >= 0x532 )
		{
			ret = FunReadBinaryBlob( dev, address_to_read_from, read_size, blob );
		}
		else
		{
			ret = ESPReadBinaryBlob( dev, address_to_read_from, read_size, blob );
		}
	} else {
		fprintf(stderr, "Unknown memory region. Not reading.\n");
		ret = -2;
		goto end;
	}

	if (!ret) fprintf(stderr, "Done reading\n");
end:
	return ret;
}

int ESPDetermineChipTypeOLD( void * dev )
{
	struct InternalState * iss = (struct InternalState*)(((struct ProgrammerStructBase*)dev)->internal);
	if( iss->target_chip == NULL )
	{
		uint32_t rr;
		if( MCF.ReadReg32( dev, DMHARTINFO, &rr ) )
		{
			fprintf( stderr, "Error: Could not get hart info.\n" );
			return -1;
		}

		uint32_t data0offset = 0xe0000000 | ( rr & 0x7ff );

		MCF.WriteReg32( dev, DMCONTROL, 0x80000001 ); // Make the debug module work properly.
		MCF.WriteReg32( dev, DMCONTROL, 0x80000001 ); // Initiate halt request.

		// Tricky, this function needs to clean everything up because it may be used entering debugger.
		uint32_t old_data0;
		MCF.ReadReg32( dev, DMDATA0, &old_data0 );
		MCF.WriteReg32( dev, DMCOMMAND, 0x00221008 ); // Copy data from x8.
		uint32_t old_x8;
		MCF.ReadReg32( dev, DMDATA0, &old_x8 );

		uint32_t vendorid = 0;
		uint32_t marchid = 0;

		MCF.WriteReg32( dev, DMABSTRACTCS, 0x08000700 ); // Clear out any dmabstractcs errors.

		MCF.WriteReg32( dev, DMABSTRACTAUTO, 0x00000000 );
		MCF.WriteReg32( dev, DMCOMMAND, 0x00220000 | 0xf12 );
		MCF.WriteReg32( dev, DMCOMMAND, 0x00220000 | 0xf12 ); // Need to double-read, not sure why.
		MCF.ReadReg32( dev, DMDATA0, &marchid );

		MCF.WriteReg32( dev, DMPROGBUF0, 0x90024000 ); // c.ebreak <<== c.lw x8, 0(x8)
		MCF.WriteReg32( dev, DMDATA0, 0x1ffff704 ); // Special chip ID location.
		MCF.WriteReg32( dev, DMCOMMAND, 0x00271008 ); // Copy data to x8, and execute.
		MCF.WaitForDoneOp( dev, 0 );

		MCF.WriteReg32( dev, DMCOMMAND, 0x00221008 ); // Copy data from x8.
		MCF.ReadReg32( dev, DMDATA0, &vendorid );

		uint32_t chip_type = (vendorid & 0xfff00000)>>20;
		uint32_t flash_size_address = 0x1ffff7e0;
		uint8_t read_protection = 0;
		if( data0offset == 0xe00000f4 )
		{
			// Only known processor with this signature = 0 is qingke-v2.
			switch( chip_type )
			{
			case 0x002: iss->target_chip = &ch32v002; break;
			case 0x004: iss->target_chip = &ch32v004; break;
			case 0x005: iss->target_chip = &ch32v005; break;
			case 0x006: iss->target_chip = &ch32v006; break;
			case 0x641: iss->target_chip = &ch641; break;
			default:    iss->target_chip = &ch32v003; break; // not usually 003
			}
			// Examples:
			// 00000012 = CHIP_CH32V003
			// 00620620 = CHIP_CH32V006
		}
		else if( data0offset == 0xe0000380 )
		{
			// All other known chips.
			switch( chip_type )
			{
				case 0x103:
					// V103 Special chip ID location: 0x1ffff884
					// CH32V103C8T6-0x25004102
					// CH32V103R8T6-0x2500410F
					// L103 Special chip ID location: 0x1ffff704
					// CH32L103C8T6-0x103107x0
					// CH32L103F8P6-0x103A07x0
					// CH32L103G8R6-0x103B07x0
					// CH32L103K8U6-0x103207x0
					// CH32L103F8U6-0x103D07x0
					// can be find in DBGMCU_GetCHIPID in \EVT\EXAM\SRC\Peripheral\src\chxxx_dbgmcu.c
					iss->target_chip = &ch32v103;
					break;
				case 0x035: case 0x033:
					iss->target_chip = &ch32x035;
					break;
				case 0x203:
					iss->target_chip = &ch32v203;
					break;
				case 0x208:
					iss->target_chip = &ch32v208;
					break;
				case 0x303:
					iss->target_chip = &ch32v303;
					break;
				case 0x305:
					iss->target_chip = &ch32v305;
					break;
				case 0x307:
					iss->target_chip = &ch32v307;
					break;
				case 0x643:
					iss->target_chip = &ch643;
					break;
			}
		}

		if( iss->target_chip == NULL )
		{
			fprintf( stderr, "Unknown chip type.  Report as bug with picture of chip.\n" );
			fprintf( stderr, "Vendorid: %08x\n", vendorid );
			fprintf( stderr, "marchid : %08x\n", marchid );
			fprintf( stderr, "HARTINFO: %08x\n", rr );
			return -2;
		}
		else
		{
			if( read_protection == 0 )
			{
				uint32_t one;
				int two;
				MCF.WriteReg32( dev, DMDATA0, 0x4002201c );
				MCF.WriteReg32( dev, DMCOMMAND, 0x00271008 ); // Copy data to x8, and execute.
				MCF.WaitForDoneOp( dev, 1 );
				MCF.WriteReg32( dev, DMCOMMAND, 0x00221008 ); // Copy data from x8.
				MCF.ReadReg32( dev, DMDATA0, &one );
				MCF.WriteReg32( dev, DMDATA0, 0x40022020 );
				MCF.WriteReg32( dev, DMCOMMAND, 0x00271008 ); // Copy data to x8, and execute.
				MCF.WaitForDoneOp( dev, 1 );
				MCF.WriteReg32( dev, DMCOMMAND, 0x00221008 ); // Copy data from x8.
				MCF.ReadReg32( dev, DMDATA0, (uint32_t*)&two );
				
				if( (one & 2) || two != -1 ) read_protection = 1;
			}

			uint32_t rr = 0;
			if( iss-> target_chip && flash_size_address )
			{
				MCF.WriteReg32( dev, DMDATA0, flash_size_address );
				MCF.WriteReg32( dev, DMCOMMAND, 0x00271008 ); // Copy data to x8, and execute.
				MCF.WaitForDoneOp( dev, 1 );
				MCF.WriteReg32( dev, DMCOMMAND, 0x00221008 ); // Copy data from x8.
				MCF.ReadReg32( dev, DMDATA0, &rr );

				iss->flash_size = (rr & 0xFFFF) * 1024;
			}

			iss->target_chip_type = iss->target_chip->family_id;
			if( iss->flash_size == 0 ) iss->flash_size = iss->target_chip->flash_size;
			iss->ram_base = iss->target_chip->ram_base;
			iss->ram_size = iss->target_chip->ram_size;
			iss->sector_size = iss->target_chip->sector_size;
			iss->nr_registers_for_debug = 32; // Maybe add a core type variable to RiscVChip_s?
			if( iss->target_chip_type == CHIP_CH32V00x ||
			    iss->target_chip_type == CHIP_CH32V003 ||
			    iss->target_chip_type == CHIP_CH641 )
			{
				iss->nr_registers_for_debug = 16;
			}
			
			uint8_t uuid[8];
			if( MCF.GetUUID( dev, uuid ) ) fprintf( stderr, "Couldn't read UUID\n" );
			fprintf( stderr, "Detected %s\n", iss->target_chip->name_str );
			fprintf( stderr, "Flash Storage: %d kB\n", iss->flash_size/1024 );
			fprintf( stderr, "Part UUID: %02x-%02x-%02x-%02x-%02x-%02x-%02x-%02x\n", uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5], uuid[6], uuid[7] );
			fprintf( stderr, "Read protection: %s\n", (read_protection > 0)?"enabled":"disabled" );
		}

		// Cleanup
		MCF.WriteReg32( dev, DMDATA0, old_x8 );
		MCF.WriteReg32( dev, DMCOMMAND, 0x00231008 ); // Copy data to x8
		MCF.WriteReg32( dev, DMDATA0, old_data0 );
		iss->statetag = STTAG( "XXXX" );
	}
	return 0;
}

int ESPDetermineChipType( void * dev )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;
	struct InternalState * iss = (struct InternalState*)(((struct ProgrammerStructBase*)dev)->internal);
	if( iss->target_chip == NULL )
	{
		if( SRemain( dev ) < 6 )
			ESPFlushLLCommands( dev );

		Write2LE( dev, 0x10fe );
		ESPFlushLLCommands( dev );

		if( eps->replylen < 6 )
		{
			return -9;
		}

		uint16_t reply = *((uint16_t*)&eps->replybuffer.data[5]);
		uint32_t sevenf_id = *((uint32_t*)&eps->replybuffer.data[1]);
		uint32_t read_protection = reply & 0x8000;
		uint32_t chip_id_address = 0x1ffff7c4;
		uint32_t flash_size_address = 0x1ffff7e0;

		switch ( reply & 0x7FFF )
		{
			case 0x564:
				iss->target_chip = &ch564;
				iss->target_chip_id = sevenf_id;
				flash_size_address = 0;
				break;
			case 0x565:
				iss->target_chip = &ch565;
				iss->target_chip_id = 0x65 << 24;
				flash_size_address = 0;
				break;
			case 0x569:
				iss->target_chip = &ch569;
				iss->target_chip_id = 0x69 << 24;
				flash_size_address = 0;
				break;
			case 0x570:
				iss->target_chip = &ch570;
				iss->target_chip_id = 0x70 << 24;
				flash_size_address = 0;
				if( eps->dev_version <= 0x514 ) // v.5.2
				{
					uint32_t options;
					MCF.ReadWord( dev, 0x40001058, &options );
					if( (options&0x800000) || (options&0x200000) ) read_protection = 1;
				}
				break;
			case 0x571:
				iss->target_chip = &ch571;
				iss->target_chip_id = 0x71 << 24;
				flash_size_address = 0;
				break;
			case 0x572:
				iss->target_chip = &ch572;
				iss->target_chip_id = 0x72 << 24;
				flash_size_address = 0;
				if( eps->dev_version <= 0x514 ) // v.5.2
				{
					uint32_t options;
					MCF.ReadWord( dev, 0x40001058, &options );
					if( (options&0x800000) || (options&0x200000) ) read_protection = 1;
				}
				break;
			case 0x573:
				{
					uint32_t ch573_variant = 0;
					esp_ch5xx_read_options_bulk( dev, 0x7f00c, (uint8_t*)&ch573_variant, 4 );
					if( (int)(ch573_variant << 18) < 0 )
					{
						iss->target_chip = &ch573q;
						iss->target_chip_id = 0x73550000;
					}
					else
					{
						iss->target_chip = &ch573;
						iss->target_chip_id = 0x73 << 24;
					}
					flash_size_address = 0;
				}
				break;
			case 0x581:
				iss->target_chip = &ch581;
				iss->target_chip_id = 0x81 << 24;
				flash_size_address = 0;
				break;
			case 0x582:
				iss->target_chip = &ch582;
				iss->target_chip_id = 0x82 << 24;
				flash_size_address = 0;
				break;
			case 0x583:
				iss->target_chip = &ch583;
				iss->target_chip_id = 0x83 << 24;
				flash_size_address = 0;
				break;
			case 0x585:
				iss->target_chip = &ch585;
				iss->target_chip_id = 0x93 << 24;
				flash_size_address = 0;
				break;
			case 0x592:
				iss->target_chip = &ch592;
				iss->target_chip_id = 0x92 << 24;
				flash_size_address = 0;
				break;
			case 0x641:
				iss->target_chip = &ch641;
				break;
			case 0x643:
				iss->target_chip = &ch643;
				break;
			case 0x645:
				iss->target_chip = &ch645;
				break;
			case ((2 << 12) | 0x30):
				iss->target_chip = &ch32m030;
				iss->target_chip_id = sevenf_id;
				flash_size_address = 0x1ffff3a0;
				break;
			case ((4 << 12) | 0x35):
				iss->target_chip = &ch32x035;
				chip_id_address = sevenf_id;
				break;
			case ((1 << 12) | 0x103):
				iss->target_chip = &ch32l103;
				chip_id_address = sevenf_id;
				break;
			case ((3 << 12) | 0x2):
				iss->target_chip = &ch32v002;
				chip_id_address = 0x1ffff704;
				flash_size_address = 0;
				break;
			case ((3 << 12) | 0x3):
				iss->target_chip = &ch32v003;
				break;
			case ((3 << 12) | 0x4):
				iss->target_chip = &ch32v004;
				chip_id_address = 0x1ffff704;
				flash_size_address = 0;
				break;
			case ((3 << 12) | 0x5):
				iss->target_chip = &ch32v005;
				chip_id_address = 0x1ffff704;
				flash_size_address = 0;
				break;
			case ((3 << 12) | 0x6):
				iss->target_chip = &ch32v006;
				chip_id_address = 0x1ffff704;
				flash_size_address = 0;
				break;
			case ((3 << 12) | 0x7):
				iss->target_chip = &ch32v007;
				chip_id_address = 0x1ffff704;
				flash_size_address = 0;
				break;
			case ((3 << 12) | 0x103):
				iss->target_chip = &ch32v103;
				chip_id_address = 0x1ffff884;
				break;
			case ((3 << 12) | 0x203):
				iss->target_chip = &ch32v203;
				chip_id_address = 0x1ffff704;
				break;
			case ((3 << 12) | 0x208):
				iss->target_chip = &ch32v208;
				chip_id_address = 0x1ffff704;
				break;
			case ((3 << 12) | 0x303):
				iss->target_chip = &ch32v303;
				chip_id_address = 0x1ffff704;
				break;
			case ((3 << 12) | 0x305):
				iss->target_chip = &ch32v305;
				chip_id_address = 0x1ffff704;
				break;
			case ((3 << 12) | 0x307):
				iss->target_chip = &ch32v307;
				chip_id_address = 0x1ffff704;
				break;
			case ((3 << 12) | 0x317):
				iss->target_chip = &ch32v317;
				chip_id_address = 0x1ffff704;
				break;
			default:
				iss->target_chip = NULL;
				break;
		}
		if( iss->target_chip == NULL)
		{
			uint32_t hartinfo = 0;
			ESPReadReg32( dev, DMHARTINFO, &hartinfo );
			fprintf( stderr, "Unknown chip type.  Report as bug with picture of chip.\n" );
			fprintf( stderr, "marchid : %08x\n", reply );
			fprintf( stderr, "HARTINFO: %08x\n", hartinfo );
			return -2;
		}
		else
		{
			if( iss->target_chip->protocol == PROTOCOL_UNSUPPORTED )
			{
				fprintf( stderr, "Detected %s chip, but it's not supported yet. Aborting\n", iss->target_chip->name_str );
				return -3;
			}

			uint32_t rr = 0;
			if( !iss->target_chip_id )
			{
				ESPReadWord( dev, chip_id_address, &rr);
				iss->target_chip_id = rr;
			}
		
			if( flash_size_address )
			{
				ESPReadWord( dev, flash_size_address, &rr);
				iss->flash_size = (rr & 0xFFFF) * 1024;
			}
			
			iss->target_chip_type = iss->target_chip->family_id;
			if( iss->flash_size == 0 ) iss->flash_size = iss->target_chip->flash_size;
			iss->ram_base = iss->target_chip->ram_base;
			iss->ram_size = iss->target_chip->ram_size;
			iss->sector_size = iss->target_chip->sector_size;
			iss->nr_registers_for_debug = 32; // Maybe add a core type variable to RiscVChip_s?
			if( iss->target_chip_type == CHIP_CH32V00x || 
			    iss->target_chip_type == CHIP_CH32V003 ||  
			    iss->target_chip_type == CHIP_CH641 )
			{
				iss->nr_registers_for_debug = 16;
			}
			if( iss->target_chip->protocol == PROTOCOL_CH5xx )
			{
				if( eps->capabilities & HAS_CH5xx_SUPPORT )
				{
					MCF.WriteBinaryBlob = ESPCH5xxWriteBinaryBlob;
					MCF.Erase = ESPCH5xxErase;
					MCF.ReadBinaryBlob = ESPCH5xxReadBinaryBlob;
				}
				else
				{
					MCF.WriteBinaryBlob = CH5xxWriteBinaryBlob;
					MCF.Erase = CH5xxErase;
					MCF.ReadBinaryBlob = CH5xxReadBinaryBlob;
				}
				MCF.ConfigureNRSTAsGPIO = CH5xxConfigureNRSTAsGPIO;
			}

			uint8_t * part_type = (uint8_t*)&iss->target_chip_id;
			uint8_t uuid[8];
			if( MCF.GetUUID( dev, uuid ) ) fprintf( stderr, "Couldn't read UUID\n" );
			fprintf( stderr, "Detected %s\n", iss->target_chip->name_str );
			fprintf( stderr, "Flash Storage: %d kB\n", iss->flash_size/1024 );
			fprintf( stderr, "Part UUID: %02x-%02x-%02x-%02x-%02x-%02x-%02x-%02x\n", uuid[0], uuid[1], uuid[2], uuid[3], uuid[4], uuid[5], uuid[6], uuid[7] );
			fprintf( stderr, "Part Type: %02x-%02x-%02x-%02x\n", part_type[3], part_type[2], part_type[1], part_type[0] );
			fprintf( stderr, "Read protection: %s\n", (read_protection > 0)?"enabled":"disabled" );
		}
	}
	return 0;
}

static int ESPResetInterface( void * dev )
{
	struct ESP32ProgrammerStruct * eps = (struct ESP32ProgrammerStruct *)dev;

	Write2LE( dev, 0x0afe ); // Reset programmer internals
	ESPFlushLLCommands( dev );
	Write2LE( dev, 0x0efe ); // Trigger Init.
	ESPFlushLLCommands( dev );
	return (int8_t)eps->replybuffer.data[0];
}

int ESPSetupInterface( void * dev )
{
	if( ESPResetInterface( dev ) ) return -1;

	struct InternalState * iss = (struct InternalState*)(((struct ProgrammerStructBase*)dev)->internal);

	int retries = MINICHLINK_SETUP_MAX_RETRIES;

retry:
	MCF.WriteReg32( dev, DMSHDWCFGR, 0x5aa50000 | (1<<10) ); // Shadow Config Reg
	MCF.WriteReg32( dev, DMCFGR, 0x5aa50000 | (1<<10) ); // CFGR (1<<10 == Allow output from slave)
	MCF.WriteReg32( dev, DMSHDWCFGR, 0x5aa50000 | (1<<10) ); // sometimes doing this just once isn't enough
	MCF.WriteReg32( dev, DMCFGR, 0x5aa50000 | (1<<10) ); // And this is about as fast as checking, so why not.
	MCF.WriteReg32( dev, DMCONTROL, 0x80000001 ); // Make the debug module work properly.
	MCF.WriteReg32( dev, DMCONTROL, 0x80000001 );
	MCF.WriteReg32( dev, DMCONTROL, 0x80000001 );
	// Why do we repeat this commands? Because in some cases they can be lost, if debug module is still starting
	// and it's better to be send these crucial commands twice fot better chance for success.

	// Read back chip status.  This is really basic.
	uint32_t reg = 0;
	int r = MCF.ReadReg32( dev, DMSTATUS, &reg );
	if( r >= 0 )
	{
		// Valid R.
		if( reg == 0x00000000 || reg == 0xffffffff )
		{
			fprintf( stderr, "Error: Setup chip failed. Got code %08x\n", reg );
			if (retries--) goto retry;
			return -9;
		}
	}
	else
	{
		fprintf( stderr, "Error: Could not read dmstatus. r = %d\n", r );
		return r;
	}

	iss->statetag = STTAG( "STRT" );
	return 0;
}

struct funprogw {
	char ip[18];
	char mac[18];
	char model[20];
	char version[8];
	char label[16];
};

struct funprogw funprogs_found[16];
uint8_t funprogs_n = 0;

static int mdns_query_callback(int sock, const struct sockaddr* from, size_t addrlen, mdns_entry_type_t entry,
               uint16_t query_id, uint16_t rtype, uint16_t rclass, uint32_t ttl, const void* data,
               size_t size, size_t name_offset, size_t name_length, size_t record_offset,
               size_t record_length, void* user_data) {
	
	(void)sizeof(sock);
	(void)sizeof(query_id);
	(void)sizeof(name_length);
	(void)sizeof(user_data);

	static mdns_record_txt_t txtbuffer[128];

	if( entry == MDNS_ENTRYTYPE_ANSWER )
	{
		// fprintf(stderr, "entry type = %d\n", entry);
		int ret = getnameinfo(from, (socklen_t)addrlen, funprogs_found[funprogs_n].ip, 17, NULL, 0, NI_NUMERICHOST);
		if( ret ) return 0;
		funprogs_n++;
	}
	
	if( entry != MDNS_ENTRYTYPE_ADDITIONAL ) return 0;
	// static char entrybuffer[256];
	// mdns_string_t entrystr = mdns_string_extract(data, size, &name_offset, entrybuffer, sizeof(entrybuffer));
	
	if( rtype == MDNS_RECORDTYPE_TXT )
	{
		size_t parsed = mdns_record_parse_txt( data, size, record_offset, record_length, txtbuffer,
		                                       sizeof(txtbuffer) / sizeof(mdns_record_txt_t) );
		for( size_t itxt = 0; itxt < parsed; ++itxt )
		{
			if( txtbuffer[itxt].value.length )
			{
				if( !strncmp(txtbuffer[itxt].key.str, "label", txtbuffer[itxt].key.length) )
				{
					memcpy(funprogs_found[funprogs_n-1].label, txtbuffer[itxt].value.str, txtbuffer[itxt].value.length);
				}
				else if( !strncmp(txtbuffer[itxt].key.str, "mac", txtbuffer[itxt].key.length) )
				{
					memcpy(funprogs_found[funprogs_n-1].mac, txtbuffer[itxt].value.str, txtbuffer[itxt].value.length);
				}
				else if( !strncmp(txtbuffer[itxt].key.str, "model", txtbuffer[itxt].key.length) )
				{
					memcpy(funprogs_found[funprogs_n-1].model, txtbuffer[itxt].value.str, txtbuffer[itxt].value.length);
				}
				else if( !strncmp(txtbuffer[itxt].key.str, "version", txtbuffer[itxt].key.length) )
				{
					memcpy(funprogs_found[funprogs_n-1].version, txtbuffer[itxt].value.str, txtbuffer[itxt].value.length);
				}
				// printf( "%.*s TXT %.*s = %.*s\n", MDNS_STRING_FORMAT(entrystr), MDNS_STRING_FORMAT(txtbuffer[itxt].key),
				//        MDNS_STRING_FORMAT(txtbuffer[itxt].value) );
			}
			// else
			// {
			// 	printf( "%.*s TXT %.*s\n", MDNS_STRING_FORMAT(entrystr), MDNS_STRING_FORMAT(txtbuffer[itxt].key) );
			// }
		}
	}
	return 0;
}

int ESPMdnsQuery( void * dev, mdns_query_t * query )
{
	int sockets[32];
	int query_id[32];
	int num_sockets = open_client_sockets( sockets, sizeof(sockets) / sizeof(sockets[0]), 0 );
	if( num_sockets <= 0 )
	{
		fprintf( stderr, "Failed to open any client sockets\n" );
		return -1;
	}
	// fprintf( stderr, "Looking for funprogs on the network.\nOpened %d socket%s for mDNS query\n", num_sockets, num_sockets > 1 ? "s" : "" );
	fprintf( stderr, "Looking for funprogs on the network.\n" );

	size_t capacity = 2048;
	void* buffer = malloc(capacity);
	void* user_data = 0;
	// const char* record_name = "PTR";
	query->type = MDNS_RECORDTYPE_PTR;
	// fprintf( stderr, "Sending query : %s %s\n", query->name, record_name );
	
	for( int isock = 0; isock < num_sockets; ++isock )
	{
		query_id[isock] = mdns_multiquery_send( sockets[isock], query, 1, buffer, capacity, 0 );
		// query_id[isock] = mdns_query_send( sockets[isock], query->type, query->name,  1, buffer, capacity, 0 );
		
		if( query_id[isock] < 0 ) fprintf( stderr, "Failed to send mDNS query: %s\n", strerror(errno) );
	}

	// This is a simple implementation that loops for 5 seconds or as long as we get replies
	int res;
	// fprintf( stderr, "Reading mDNS query replies\n" );
	int records = 0;
	do {
		struct timeval timeout;
		timeout.tv_sec = 0;
		timeout.tv_usec = FUNPROG_MDNS_TIMEOUT_US;

		int nfds = 0;
		fd_set readfs;
		FD_ZERO( &readfs );
		for( int isock = 0; isock < num_sockets; ++isock )
		{
			if (sockets[isock] >= nfds) nfds = sockets[isock] + 1;
			FD_SET(sockets[isock], &readfs);
		}

		res = select( nfds, &readfs, 0, 0, &timeout );
		if( res > 0 )
		{
			for( int isock = 0; isock < num_sockets; ++isock )
			{
				if( FD_ISSET(sockets[isock], &readfs) )
				{
					size_t rec = mdns_query_recv(sockets[isock], buffer, capacity, mdns_query_callback, user_data, query_id[isock]);
					
					if (rec > 0) records += rec;
				}
				FD_SET( sockets[isock], &readfs );
			}
		}
	} while( res > 0 );

	free( buffer );

	for( int isock = 0; isock < num_sockets; ++isock )
	{
		mdns_socket_close( sockets[isock] );
	}

	return 0;
}

void * TryInit_ESP32S2CHFUN(const init_hints_t * init_hints)
{
	struct ESP32ProgrammerStruct * eps = malloc( sizeof( struct ESP32ProgrammerStruct ) );
	memset( eps, 0, sizeof( *eps ) );
	uint32_t id = 0;

	if( init_hints->serial_port && strlen(init_hints->serial_port) )
	{
		if( init_hints->serial_port[0] == 'u' || init_hints->serial_port[0] == 'U' )
		{
			eps->transport = TRANSPORT_USB_HID;
			id = SimpleReadNumberInt(init_hints->serial_port+2, 0x12065d10);
		}
		else if( init_hints->serial_port[0] == 's' || init_hints->serial_port[0] == 'S' )
		{
			eps->transport = TRANSPORT_SERIAL;
		}
		else if( init_hints->serial_port[0] == 'w' || init_hints->serial_port[0] == 'W' )
		{
			eps->transport = TRANSPORT_WEBSOCKET;
		}
	}
	else
	{
		if( init_hints->specific_programmer && (!strcmp(init_hints->specific_programmer, "funprogw") || !strcmp(init_hints->specific_programmer, "wfunprog")) )
		{
			eps->transport = TRANSPORT_WEBSOCKET;
		}
		else
		{
			eps->transport = TRANSPORT_USB_HID;
			id = SimpleReadNumberInt(init_hints->serial_port, 0x12065d10);
		}
	}
	
	if( eps->transport == TRANSPORT_USB_HID )
	{
		eps->commandbuffer.header = eps->commandbuffer.hid.header;
		eps->replybuffer.header = eps->replybuffer.hid.header;
		hid_init();

		const char * psn = init_hints->programmer_serial_number;
		wchar_t * serial_match = 0;
		int print_serial = 0;
		if( psn )
		{
			if( strcmp( psn, "+" ) == 0 ) // Special code for just showing the serial number.
			{
				print_serial = 1;
			}
			else
			{
				serial_match = alloca( strlen( psn ) * 2 + 4 );
				int i;
				for( i = 0; i < strlen( psn ); i++ )
					serial_match[i] = psn[i];
				serial_match[i] = 0; 
			}
		}

		hid_device * hd = hid_open( 0x303a, 0x4004, L"s2-ch32xx-pgm-v0"); // third parameter is "serial"
		if( hd )
		{
			eps->commandbuffersize = 255;
			eps->replybuffersize = 255;
			eps->programmer_type = PROGRAMMER_TYPE_ESP32S2;
		}
		else if( !!( hd = hid_open( 0x1206, 0x5D10, L"RVSWDIO003-01") ) )
		{
			eps->commandbuffersize = 79;
			eps->replybuffersize = 79;
			eps->programmer_type = PROGRAMMER_TYPE_CH32V003;
		}
		else if( !!( hd = hid_open( 0x1209, 0x570f, serial_match) ) )
		{
			// Actually CH570, but close enough to 003.
			eps->commandbuffersize = 255;
			eps->replybuffersize = 255;
			eps->programmer_type = PROGRAMMER_TYPE_CH570;
		}
		else if( !!( hd = hid_open( 0x303a, 0x4004, serial_match) ) ||
		         !!( hd = hid_open( 0x1206, 0x5D10, serial_match) ) )
		{
			eps->commandbuffersize = 79;
			eps->replybuffersize = 79;
		}
		else if( !!( hd = hid_open( id>>16, id&0xFFFF, serial_match) ) )
		{
			fprintf( stderr, "VID:0x%04x, PID:0x%04x\n", id>>16, id&0xFFFF );
			eps->commandbuffersize = 79;
			eps->replybuffersize = 79;
			eps->programmer_type = PROGRAMMER_TYPE_CH32V003;
		}
		else
		{
			free( eps );
			return 0;
		}

		eps->hd = hd;

		if( print_serial )
		{
			wchar_t ser[257];
			int r = hid_get_serial_number_string( hd, ser, sizeof(ser)/sizeof(ser[0])-1 );
			if( r == 0 )
				fprintf( stderr, "Programmer Serial: \"%ls\"\n", ser );
			else
				fprintf( stderr, "Could not get programmer serial number.\n" );
		}
	}
	else if( eps->transport == TRANSPORT_WEBSOCKET )
	{
		eps->commandbuffer.header = eps->commandbuffer.ws.header;
		eps->replybuffer.header = eps->replybuffer.ws.header;
		char * host;
		int selected = 0;
#ifdef _WIN32
			if( WinsockInit() ) return 0;
#endif
		if( !init_hints->address || strlen(init_hints->serial_port) < 3 )
		{
			mdns_query_t funprog_q = {.name = "_funprog._tcp.local"};
			funprog_q.length = strlen(funprog_q.name);
			ESPMdnsQuery( eps, &funprog_q );
			if( !funprogs_n )
			{
				fprintf( stderr, "No funprogs found on the network\n" );
				return 0;
			}
			else if( funprogs_n > 1 && StdinIsConsole() )
			{
				fprintf(stderr, "Found multiple funprogs:\n");
				for( int i = 0; i < funprogs_n; i ++ )
				{
					fprintf(stderr, "[%d] %s - %s v.%s - %s %s\n", i, funprogs_found[i].ip, funprogs_found[i].model, funprogs_found[i].version, funprogs_found[i].mac, funprogs_found[i].label);
				}
				char user_choice[3];
			retry_input:
				fprintf( stderr, "Type number of one of the above: " );
				
				ReadKBInputToBuf(user_choice, sizeof(user_choice), '\n', 1);
				selected = atoi(user_choice);
				if( (selected+1) > funprogs_n )
				{
					fprintf( stderr, "Please select a number in the range of found funprogs\n" );
					goto retry_input;
				}
			}
			else if( funprogs_n == 1 )
			{
				fprintf(stderr, "%s - %s v.%s - %s %s\n", funprogs_found[0].ip, funprogs_found[0].model, funprogs_found[0].version, funprogs_found[0].mac, funprogs_found[0].label);
			}
			host = malloc( strlen(funprogs_found[selected].ip)+9 );
			sprintf( host, "ws://%s/ws", funprogs_found[selected].ip );
		}
		else
		{
			char buff[256];
			const char *p = strstr(init_hints->serial_port+2, "://");
			sscanf(p ? p + 3 : init_hints->serial_port+2, "%255[^:/?#]", buff);
			host = malloc(strlen(buff)+9);
			sprintf(host, "ws://%s/ws", buff);
			// fprintf(stderr, "%s\n%s\n", init_hints->serial_port+2, host);
		}

		eps->httpreq = malloc( sizeof(struct cnhttpclientrequest) );
		memset( eps->httpreq, 0, sizeof(struct cnhttpclientrequest) );
		eps->httpreq->URL = (const char*)host;
		eps->httpresp = CNHTTPClientTransact( eps->httpreq );
		// I think I would like to have a custom response from esp32 here with a maximum buffer size
		// But this requires "CONFIG_HTTPD_WS_PRE_HANDSHAKE_CB_SUPPORT" option, that is missing in 5.2.5
		// https://github.com/espressif/esp-idf/blob/master/components/esp_http_server/include/esp_http_server.h
		// Since I would still need to rework buffer fillining in this file first, I'll leave it as is
		// printf( "%d: %d: %s\n", eps->httpresp->code, eps->httpresp->payloadlen, eps->httpresp->payload );
		if( eps->httpresp->code != 101 )
		{
			fprintf(stderr, "Failed to connect to websocket\n");
			CNHTTPClientCleanup( eps->httpresp );
			CNSSLShutdown();
			free( eps->httpreq );
			free( eps );
			
			return 0;
		}

		eps->commandbuffersize = 264;
		eps->replybuffersize = 264;
	}
	else if( eps->transport == TRANSPORT_SERIAL )
	{
		eps->commandbuffer.header = eps->commandbuffer.serial.header;
		eps->replybuffer.header = eps->replybuffer.serial.header;
		
		const char *	serial_to_open;
		if (init_hints && init_hints->serial_port != NULL)
		{
			serial_to_open = init_hints->serial_port+2;
		}
		else
		{
			return 0;
		}

		eps->serial = malloc(sizeof(serial_dev_t));

		if( serial_dev_create(eps->serial, serial_to_open, 115200) )
		{
			fprintf( stderr, "Failed to create serial context\n" );
			return 0;
		}

		if( serial_dev_open(eps->serial) )
		{
			fprintf( stderr, "Failed to open serial device: %s\n", serial_to_open );
			return 0;
		}

		// DTR reset.
		if( serial_dev_do_dtr_reset(eps->serial) )
		{
			fprintf( stderr, "Failed to DTR reset\n" );
			return 0;
		}

		// Flush anything that might be in the RX buffer.
		if( serial_dev_flush_rx(eps->serial) )
		{
			fprintf( stderr, "Failed to flush rx\n" );
			return 0;
		}

		char init_byte = 0;
		serial_dev_read( eps->serial, &init_byte, 1);
		if( init_byte == '!' )
		{
			fprintf(stderr, "Initialized!\n");
			eps->commandbuffersize = 264;
			eps->replybuffersize = 264;
			serial_dev_read( eps->serial, &init_byte, 1);

			if( init_byte < 7 ) eps->programmer_type = init_byte;
			else eps->programmer_type = 0;

			if( init_hints->serial_port[0] == 'S' && (eps->programmer_type == PROGRAMMER_TYPE_ATMEGA || eps->programmer_type == PROGRAMMER_TYPE_ESP32) )
			{
// I couldn't make switching baud rate work reliably (almost at all) on my macos vm.
// If anyone with macos wants to fix this, please do it.
// Switching to higher rate will make programmer 2-3 times faster
#if !defined(__APPLE__)
				fprintf( stderr, "Switching to 500000 baud\n");
				char cmd[] = {0x00, 0x0b, 0xfe, 0xee, 0x07, 0x00, 0x62, 0x35, 0x30, 0x30, 0x30, 0x30, 0x30};
#else
				fprintf( stderr, "Switching to 460800 baud\n");
				char cmd[] = {0x00, 0x0b, 0xfe, 0xee, 0x07, 0x00, 0x62, 0x34, 0x36, 0x30, 0x38, 0x30, 0x30};
#endif
				serial_dev_write( eps->serial, cmd, sizeof(cmd) );
				serial_dev_read( eps->serial, &init_byte, 1);
				if( init_byte != '?' )
				{
					fprintf( stderr, "Failed to switch to a higher baud rate. Continuing with the default one %c %02x.\n", init_byte, init_byte );
				}
				else
				{
					serial_dev_write( eps->serial, "!", 1 );
#if !defined(__APPLE__)
					if( serial_dev_set_baud( eps->serial, 500000 ) )
#else
					if( serial_dev_set_baud( eps->serial, 460800 ) )
#endif
					{
						fprintf( stderr, "Failed to switch to a higher baud rate\n" );
						return 0;
					}
				}
				serial_dev_flush_rx( eps->serial );
			}
		}
		else
		{
			return 0;
		}
	}
	else
	{
		return 0;
	}
	
	eps->commandplace = 0;
	eps->dev_version = 0;

	ESPFlushLLCommands( eps );

	// Force programmer mode.
	Write1( eps, 0xfe );
	Write1( eps, 0xfd );
	Write1( eps, 0x00 );
	eps->replysize = 5;
	ESPFlushLLCommands( eps );

	if( eps->replylen > 1 )
	{
		if( (eps->replylen > 3) && ((eps->replybuffer.data[0] > 4) && (eps->replybuffer.data[2] > 0)) )
		{
			eps->dev_version = (eps->replybuffer.data[0] << 8) | eps->replybuffer.data[2];
			eps->capabilities = (eps->replybuffer.data[3] << 8) | eps->replybuffer.data[4];
			eps->programmer_type = eps->replybuffer.data[3] >> 4;
		}
		else
		{
			eps->dev_version = eps->replybuffer.data[0] << 8;
			eps->capabilities = (eps->programmer_type << 12) | ((eps->replybuffer.data[0] > 4)?0x1f:0);
		}
		fprintf( stderr, "Found %s\n", programmer_name_string[eps->programmer_type] );
		fprintf( stderr, "Programmer firmware version %d.%02d-%04x\n", (uint8_t)(eps->dev_version >> 8), (uint8_t)eps->dev_version&0xff, eps->capabilities );
		if( (uint16_t)(((uint8_t)(eps->dev_version >> 8) * 100) + (uint8_t)(eps->dev_version&0xff)) < (uint16_t)CURRENT_VERSION )
		{
			fprintf( stderr, "%u\n", CURRENT_VERSION );
			fprintf( stderr, "There is newer version of programmer firmware available - v.%d.%d\n", CURRENT_VERSION/100, CURRENT_VERSION%100 );
		}
	}
	else if( eps->replylen < 1 || !eps->programmer_type )
	{
		fprintf( stderr, "Error. Couldn't determine programmer type/version. \nExiting...\n" );
		return 0;
	}

	memset( &MCF, 0, sizeof( MCF ) );
	MCF.WriteReg32 = ESPWriteReg32;
	MCF.ReadReg32 = ESPReadReg32;
	MCF.FlushLLCommands = ESPFlushLLCommands;
	MCF.DelayUS = ESPDelayUS;
	MCF.Control3v3 = ESPControl3v3;
	MCF.Exit = ESPExit;
	MCF.VoidHighLevelState = ESPVoidHighLevelState;
	MCF.VendorCommand = ESPVendorCommand;
	MCF.ResetInterface = ESPResetInterface;
	MCF.SetupInterface = ESPSetupInterface;

#if 1
	// These are optional. Disabling these is a good mechanism to make sure the core functions still work.
	// Comment these out to test the reference algorithm.
	// DO NOT Comment them out piecemeal because there are state assumptions built into these functions.
	MCF.PollTerminal = ESPPollTerminal;
	MCF.WriteWord = ESPWriteWord;
	MCF.ReadWord = ESPReadWord;
	MCF.WaitForFlash = ESPWaitForFlash;
	MCF.WaitForDoneOp = ESPWaitForDoneOp;
	MCF.BlockWrite64 = ESPBlockWrite64;
	MCF.BinaryVendorCommand = ESPBinaryVendorCommand;
	if( (eps->dev_version >= 0x532) )
	{
		MCF.ReadBinaryBlob = FunReadBinaryBlob;
	}
	else
	{
		MCF.ReadBinaryBlob = ESPReadBinaryBlob;
	}
	MCF.ReadAllCPURegisters = ESPReadAllCPURegisters;
#endif

	if( (eps->dev_version >> 8) > 4 )
	{
		eps->commandbuffersize = 264;
		eps->replybuffersize = 250;
		MCF.DetermineChipType = ESPDetermineChipType;
		// MCF.SetClock = ESPSetClock;
		MCF.SetClock = CH5xxSetClock; // Temporary fallback to generic function, untill we update the programmer firmware
	}
	else
	{
		MCF.DetermineChipType = ESPDetermineChipTypeOLD;
	}

	return eps;
}
