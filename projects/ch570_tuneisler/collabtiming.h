#ifndef _COLLABTIMING_H
#define _COLLABTIMING_H

// TODO:
//   When the sender has no confience
//   it will send a time to change channels
//   the receiver will assume it will be the next
//   channel, but in fact it will not be, it will
//   be a random channel.
//   consider this for future improvements.

#include <stdint.h>

typedef struct collabtimer_t
{
	// Gets updated by update event.
	int channel;
	int confidence;
	int rxthisframe;
	int txthisframe;
	uint32_t estavgping;
	uint32_t timeRemainingOnChannel;
	uint32_t timeRemainingBeforeTransmit;
} collabtimer;

// You must implement:
uint32_t CollabRandom(); // Doesn't have to be good, but should be uniform up to about 3x your TARGET_CHANNEL_TIME
void CollabTX( collabtimer * c, int channel, uint32_t marker );
void CollabChannelChange( collabtimer * c, int channel );
// SEEDPING (Rough ping guess for your system)
// TARGET_CHANNEL_TIME << Math will work out better if this is a power-of-2.
// MAX_CHANNELS

// You must call:
void CollabUpdate( collabtimer * c, uint32_t deltaTime );
void CollabRXEvent( collabtimer * c, uint32_t timeMarker );

// Tuning parameters:
//
// General observations:
//  Snookering reduces synch time by more than a factor of 2.
//  NOM_GOOD_CONF (max_cnanels*2) is slower than *3 in every factor I can find.

#ifndef NOM_GOOD_CONF
	#define NOM_GOOD_CONF ((MAX_CHANNELS)*3)
#endif

#define TUNE 0.5


void CollabUpdate( collabtimer * c, uint32_t deltaTime )
{
	int32_t remain = (c->timeRemainingOnChannel -= deltaTime);

	if( remain < 0 )
	{
		if( !c->rxthisframe )
		{
			if( c->confidence ) c->confidence--;
		}
		else
		{
			c->rxthisframe = 0;
		}

		// TODO: Update ping with est avg ping big.

		uint32_t advance = TARGET_CHANNEL_TIME;
		uint32_t collabAddRandAmount = CollabRandom() % (TARGET_CHANNEL_TIME/2-1); // Tuned, this seems close to optimal.

		// Measured this is about optimal - you would think adding a constant offset here would help, but it doesn't seem to.
		if( !c->confidence ) advance += collabAddRandAmount; 

		c->timeRemainingOnChannel += advance;
		c->timeRemainingBeforeTransmit = (TARGET_CHANNEL_TIME / 4) + collabAddRandAmount; // Tuned, seems close to optimal.
		c->txthisframe = 0;

		if( c->confidence )
		{
			c->channel++;
			if( c->channel >= MAX_CHANNELS ) c->channel = 0;
		}
		else
		{
			c->channel = CollabRandom() % MAX_CHANNELS;
		}

		// Snooker?
		CollabTX( c, CollabRandom() % MAX_CHANNELS, 0x80000000 | c->channel );

		CollabChannelChange( c, c->channel );
	}

	int32_t txremain = (c->timeRemainingBeforeTransmit -= deltaTime);
	if( txremain < 0 )
	{
		c->timeRemainingBeforeTransmit = TARGET_CHANNEL_TIME*4;

		// Send!
		CollabTX( c, c->channel, remain );

		c->txthisframe = 1;
	}
}

void CollabRXEvent( collabtimer * c, uint32_t pairMarker )
{

	uint32_t pmvalue = (pairMarker & 0x7fffffff);
	int isSnooker = pairMarker >> 31;
	uint32_t pmtime = pmvalue + c->estavgping;
	if( isSnooker ) // Possible getting snookered.
	{
		c->channel = pmvalue;
		c->timeRemainingOnChannel = TARGET_CHANNEL_TIME;
		if( c->confidence < MAX_CHANNELS / 2 ) c->confidence = MAX_CHANNELS / 2;
		return;
	}

	if( c->confidence == 0 )
	{
		c->estavgping = SEEDPING;
		c->timeRemainingOnChannel = pmtime;
		c->confidence = NOM_GOOD_CONF;
	}
	else
	{
		int disagree = pmtime - c->timeRemainingOnChannel;
		disagree >>= 1;
		c->timeRemainingOnChannel += disagree;
		c->estavgping -= disagree>>6;
		c->confidence = NOM_GOOD_CONF;
	}
	c->rxthisframe = 1;
	if( !c->txthisframe )
	{
		c->timeRemainingBeforeTransmit = c->timeRemainingOnChannel - (TARGET_CHANNEL_TIME / 4) - (CollabRandom() % (TARGET_CHANNEL_TIME-1))/2;
	}
}



#endif

