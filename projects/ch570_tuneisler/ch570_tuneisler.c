/*

 Tuning assistant, flash two ch570's with this, let them sync up,
 then tune your RF, maximizing your signal.  Well, exploring what
 you can do with your RX path.

 Both sides printf current RSSI on all received channels.

 Recommended usage: 
  # make clean all monitor | dyngraph -l 10

*/

#include "ch32fun.h"
#include "iSLER.h"
#include <stdio.h>

#define RANDOM_STRENGTH 2
#include "lib_rand.h"

//#define MAX_CHANNELS 5
//uint32_t scanplan[MAX_CHANNELS] = { 0, 8, 17, 27, 36 };
#define MAX_CHANNELS 40
uint32_t scanplan[MAX_CHANNELS] = {
	37, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 38,
	11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
	22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
	33, 34, 35, 36, 39 };

#define TARGET_CHANNEL_TIME 40000 // In HCLK ticks
#define SEEDPING (TARGET_CHANNEL_TIME/1000)
#define NOM_GOOD_CONF ((MAX_CHANNELS)*10)


#include "collabtiming.h"

#define PHY_MODE       PHY_2M
#define ACCESS_ADDRESS 0xa5be895a

// On some chips, the iSLER buffer needs to be in a special section of memory.
// This section may be uninitialized, so we manually copy our initial data into it at runtime.
ISLER_BUF_ATTR uint8_t adv[18];

int8_t lastRSSI[MAX_CHANNELS];
int setChannel;
collabtimer collab;

uint32_t CollabRandom()
{
	return rand();
}


void CollabChannelChange( collabtimer * c, int channel )
{
	char cts[12];
	int l = sprintf( cts, "%d ", lastRSSI[setChannel] );
	_write( 0, cts, l );

	setChannel = channel;
	iSLERRX( ACCESS_ADDRESS, scanplan[channel], PHY_MODE);

	if( channel == 0 || c->confidence == 0 )
	{
		printf( "\n" );
	}
}

void CollabTX( collabtimer * c, int channel, uint32_t marker )
{
	*((uint32_t*)(adv+8)) = marker;
	//printf( "TX on %d %d\n", channel, (int)marker );
	iSLERTX( ACCESS_ADDRESS, adv, sizeof(adv), scanplan[channel], PHY_MODE);
	Delay_Us(5);
	iSLERTX( ACCESS_ADDRESS, adv, sizeof(adv), scanplan[channel], PHY_MODE);
	Delay_Us(5);
	iSLERTX( ACCESS_ADDRESS, adv, sizeof(adv), scanplan[channel], PHY_MODE);
	iSLERRX( ACCESS_ADDRESS, scanplan[setChannel], PHY_MODE);
}

void RunFunction() __HIGH_CODE __attribute__((noreturn));
void RunFunction()
{
	uint32_t now, last;
	last = now = SysTick->CNT;
	while(1)
	{
		now = SysTick->CNT;
		if( rx_ready )
		{
			uint8_t *frame = (uint8_t*)LLE_BUF;
			int rssi = iSLERRSSI();

			if( iSLERCRCOK() )
			{
				if( frame[2] == 0x66 && frame[3] == 0x55 && frame[4] == 0x44 )
				{
					// Process data.
					//void CollabRXEvent( collabtimer * c, uint32_t timeMarker );
					uint32_t marker = *(uint32_t*)(frame+8);
					//printf( "RX: %d %d\n", setChannel, rssi );
					lastRSSI[setChannel] = rssi;
					CollabRXEvent( &collab, marker );
				}
			}

			iSLERRX(ACCESS_ADDRESS, scanplan[setChannel], PHY_MODE);
		}

		CollabUpdate( &collab, now - last );
		last = now;
	}
}

int main()
{
	SystemInit();

	funGpioInitAll();

	iSLERInit(LL_TX_POWER_0_DBM);


	const uint8_t adv_data[] = {
		0x02, 0x0c, // header for LL: PDU + frame length
		0x66, 0x55, 0x44, 0x33, 0x22, 0x11, // MAC (reversed)
		0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa }; // 0x09: "Complete Local Name"

	memcpy(adv, adv_data, sizeof(adv_data));

	RunFunction();
}
