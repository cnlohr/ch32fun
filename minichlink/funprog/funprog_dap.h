// 
// Janksys-DAP (SWD-only) 
//
// My sort of I looked at a datasheet and scope and made a library DAP implementation.
// cnlohr 2026, MIT, BSD, CC0, or Public Domain, you choose.
//
// References: https://www.silabs.com/documents/public/application-notes/an0062.pdf
// https://support.arm.com/documentation/ihi0031/a/Overview-of-the-ARM-Debug-Interface-and-its-components/The-external-interface--the-Debug-Port--DP-/The-Serial-Wire-Debug-Port--SW-DP-?lang=en

#ifndef FUNPROG_DAP_H
#define FUNPROG_DAP_H

//static inline void SendBitRVSWD( struct SWIOState * state, int val )
//static inline int ReadBitRVSWD( struct SWIOState * state )
//static inline void ConfigureIOForRVSWD(struct SWIOState * state)

#if 0
struct SWIOState
{
	// Set these before calling any functions
	int t1coeff;
	int pinmaskD;
	int pinmaskC;
	int opmode; // 0 for undefined, 1 for SWIO, 2 for SWD
	enum RiscVChip target_chip_type;
	int sectorsize;

	FUNPROG_SWIO_ADDITIONAL_STATE

	// Zero the rest of the structure.
	uint32_t statetag;
	uint32_t lastwriteflags;
	uint32_t currentstateval;
	uint32_t flash_unlocked;
	uint32_t autoincrement;
	uint32_t clock_set;
	uint32_t no_autoexec;
#if CH5xx_SUPPORT
	int microblob_running; // < 0 - not running, 0+ - current address in flash microblob is ready to write data to
	int writing_flash;
#endif
	enum ProtocolSpeed protocol_speed;
};
#endif

/*
	First word (LSB first)
		* Start 1
		* AP/DP 1: Access Port / 0: Debug Port
		* R/W   1: Read (Target->Host) 0: Write
		* AB2   Address Bit 2
		* AB3	Address Bit 3
		* Parity (xor bits 1-4, if odd, set bit)
		* Stop	0 
		* Park	1
*/

void SWDDAPWriteReq( struct SWIOState * state, uint32_t req, uint32_t len )
{
	SendBitRVSWD( state, 1 );
	uint_least8_t parity = 0;

	// LSB first
	do
	{
		uint_least8_t bit = req & 1;
		parity ^= bit;
		SendBitRVSWD( state, bit );
		req>>=1;
		len--;
	} while( len );
	SendBitRVSWD( state, parity );
	SendBitRVSWD( state, 0 );
	SendBitRVSWD( state, 1 );
}

void SWDDAPWriteN( struct SWIOState * state, uint32_t req, int len )
{
	// LSB first
	do
	{
		uint_least8_t bit = req & 1;
		parity ^= bit;
		SendBitRVSWD( state, bit );
		req>>=1;
		len--;
	} while( len );
	SendBitRVSWD( state, parity );
}

uint32_t SWDDAPReadN( struct SWIOState * state, unsigned ct )
{
	uint32_t r = 0;
	do
	{
		r <<= 1;
		r |= ReadBitRVSWD( state );
		ct--;
	} while( ct );
	return r;
}

int SWDDAPCommandWrite( struct SWIOState * state, uint_least8_t request, uint32_t wdata )
{
	SWDDAPWriteReq( state, request );
	ReadBitRVSWD( state );
	printf( "CW: %d\n", SWDDAPReadN( state, 3 ) );
	// TODO: Possibly fail here.
	ReadBitRVSWD( state );
	SWDDAPWrite32( state, wdata, 32 );
	return 0;
}

int SWDDAPCommandRead( struct SWIOState * state, uint_least8_t request, uint32_t * rdata )
{
	SWDDAPWriteReq( state, request );
	ReadBitRVSWD( state );
	printf( "CW: %d\n", SWDDAPReadN( state, 3 ) );
	// TODO: Possibly fail here.
	ReadBitRVSWD( state );
	uint_least8_t parityCheck = 0;
	uint32_t r = 0;
	uint_least8_t len = 32;
	do
	{
		r <<= 1;
		uint_least8_t b = ReadBitRVSWD( state );
		r |= b;
		parityCheck ^= b;
		len--;
	} while( len );
	uint32_t rb = SWDDAPReadN( state, 32 );
	uint_least8_t parity = ReadBitRVSWD( state );
	printf( "Parity: %d %d\n", parity, parityCheck );
	return 0;
}

int InitializeSWDDAP( struct SWIOState * state )
{
	POWER_SETUP;
	state.opmode = 2;
	state.statetag = 0;

//static inline void SendBitRVSWD( struct SWIOState * state, int val )
//static inline int ReadBitRVSWD( struct SWIOState * state )
	ConfigureIOForRVSWD(state);
	
	SWDDAPWrite32( state, 0xE79E, 16 ); // DAP-to-SWD
	SWDDAPCommandWrite( 0x5a, 8 );
	int r = int SWDDAPCommandRead( struct SWIOState * state, uint_least8_t request, uint32_t * rdata )

	return 0;
}



#endif
