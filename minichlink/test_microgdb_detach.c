// Exercise the actual minichlink socket and RSP code with a fake debug target.
#include "minichlink.h"
#include <assert.h>
#include <stdint.h>

static int port;
static const char *MICROGDBSTUB_MEMORY_MAP = "";
#define MICROGDBSTUB_PORT port
#define MICROGDBSTUB_IMPLEMENTATION
#define MICROGDBSTUB_SOCKETS
#include "microgdbstub.h"

struct target
{
	int connections;
	int releases;
	int polls;
	int running;
};

void RVNetConnect( void *dev )
{
	struct target *target = dev;
	target->connections++;
	target->running = 0;
}

void RVHandleDisconnect( void *dev )
{
	struct target *target = dev;
	target->releases++;
	target->running = 1;
}

void RVNetPoll( void *dev )
{
	( (struct target *)dev )->polls++;
}
int RVSendGDBHaltReason( void *dev )
{
	return 0;
}
int RVGetNumRegisters( void *dev )
{
	return 0;
}
int RVReadCPURegister( void *dev, int reg, uint32_t *value )
{
	return -1;
}
int RVWriteCPURegister( void *dev, int reg, uint32_t value )
{
	return -1;
}
int RVDebugExec( void *dev, enum HaltResetResumeType type, int set_pc, uint32_t pc )
{
	return -1;
}
int RVReadMem( void *dev, uint32_t address, uint8_t *data, int len )
{
	return -1;
}
int RVHandleBreakpoint( void *dev, int set, uint32_t address )
{
	return -1;
}
int RVWriteRAM( void *dev, uint32_t address, uint32_t len, uint8_t *data )
{
	return -1;
}
void RVCommandResetPart( void *dev, int mode )
{
	assert( 0 );
}
void RVHandleGDBBreakRequest( void *dev )
{
	assert( 0 );
}
void RVHandleUnsolicitedGDBBreakRequest( void *dev )
{
	assert( 0 );
}
void RVHandleKillRequest( void *dev )
{
	assert( 0 );
}
int RVErase( void *dev, uint32_t address, uint32_t len )
{
	return -1;
}
int RVWriteFlash( void *dev, uint32_t address, uint32_t len, uint8_t *data )
{
	return -1;
}

static int connect_client( struct target *target )
{
	struct sockaddr_in addr = {
		.sin_family = AF_INET, .sin_port = htons( port ), .sin_addr.s_addr = htonl( INADDR_LOOPBACK ) };
	int client = socket( AF_INET, SOCK_STREAM, 0 );
	assert( client >= 0 );
	struct timeval deadline = { .tv_sec = 2 };
	assert( setsockopt( client, SOL_SOCKET, SO_RCVTIMEO, &deadline, sizeof( deadline ) ) == 0 );
	assert( connect( client, (struct sockaddr *)&addr, sizeof( addr ) ) == 0 );
	assert( MicroGDBPollServer( target ) == 0 );
	assert( !target->running );
	return client;
}

static void detach( int client, struct target *target, int releases )
{
	const char request[] = "$D#44";
	const char expected[] = "+$OK#9a";
	char reply[sizeof( expected ) - 1];
	const int polls = target->polls;

	assert( send( client, request, sizeof( request ) - 1, 0 ) == sizeof( request ) - 1 );
	struct pollfd input = { .fd = serverSocket, .events = POLLIN };
	assert( poll( &input, 1, 2000 ) == 1 );
	assert( MicroGDBPollServer( target ) == 0 );
	assert( target->running && target->releases == releases );
	assert( target->polls == polls );
	assert( recv( client, reply, sizeof( reply ), MSG_WAITALL ) == sizeof( reply ) );
	assert( memcmp( reply, expected, sizeof( reply ) ) == 0 );
}

static void close_client( int client, struct target *target, int releases )
{
	assert( shutdown( client, SHUT_WR ) == 0 );
	struct pollfd input = { .fd = serverSocket, .events = POLLIN };
	assert( poll( &input, 1, 2000 ) == 1 );
	assert( MicroGDBPollServer( target ) == 0 );
	assert( target->running && target->releases == releases );
	assert( close( client ) == 0 );
}

int main( void )
{
	struct target target = { 0 };
	assert( MicroGDBStubStartup( &target ) == 0 );
	struct sockaddr_in addr;
	socklen_t len = sizeof( addr );
	assert( getsockname( serverSocket, (struct sockaddr *)&addr, &len ) == 0 );
	port = ntohs( addr.sin_port );

	int client = connect_client( &target );
	detach( client, &target, 1 );
	detach( client, &target, 1 ); // Retransmission still gets OK.
	close_client( client, &target, 1 ); // FIN after explicit detach.

	client = connect_client( &target );
	close_client( client, &target, 2 ); // FIN without detach still releases.

	client = connect_client( &target );
	detach( client, &target, 3 );
	MicroGDBExitServer( &target ); // Shutdown after detach also does no target I/O.
	assert( target.connections == 3 && target.running && target.releases == 3 );
	assert( close( client ) == 0 );
	assert( close( serverSocket ) == 0 );

	assert( MicroGDBStubStartup( &target ) == 0 );
	client = connect_client( &target );
	MicroGDBExitServer( &target ); // Shutdown without detach still releases.
	assert( target.connections == 4 && target.running && target.releases == 4 );
	assert( close( client ) == 0 );
	assert( close( serverSocket ) == 0 );

	puts( "minichlink detach regression passed" );
	return 0;
}
