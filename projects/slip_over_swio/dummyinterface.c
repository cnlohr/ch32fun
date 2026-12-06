#include <stdio.h>
#include <stdlib.h>

#include <stdio.h>
#include <netinet/if_ether.h>  //For ETH_P_ALL
#include <linux/if_packet.h> //For PACKET_ADD_MEMBERSHIP, etc.
#include <linux/wireless.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/types.h>

#include <pthread.h>

#include <unistd.h>
#include <fcntl.h>
#include <string.h>

int sock_raw;
int is_tap;
int tunsock;

void * recvthread( void * v )
{
	while( 1 )
	{
		uint8_t buffer[8192];
		struct msghdr msg = { 0 };
		struct iovec iov[1] = { 0 };
		msg.msg_flags = 0;
		msg.msg_name = 0;
		msg.msg_namelen = 0;
		iov[0].iov_base = &buffer;
		iov[0].iov_len = sizeof( buffer );
		msg.msg_iov = iov;
		msg.msg_iovlen = 1;
		int data_size;
		if( is_tap )
		{
			data_size = read( tunsock, buffer, sizeof(buffer) );
		}
		else
		{
			data_size = recvmsg( sock_raw, &msg, 0 );
		}

		if( data_size < 0 )
		{
			fprintf( stderr, "Recvfrom error, failed to get packets\n");
			exit( -2 );
		}

		//fprintf( stderr, "PC->SLIP: %d\n", data_size );

#if 1
		uint8_t * d = (uint8_t*)buffer;
		uint8_t * dend = d + data_size;
		int i;
		uint8_t buf[8192];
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
			if( bp >= 8191 )
			{
				//fprintf( stderr, "WRITE OUT AT (PC->Device) %d  %02x%02x%02x%02x%02x%02x%02x\n", bp, buf[0], buf[1], buf[2], buf[3], buf[4], buf[5], buf[6] );
				//write( STDOUT_FILENO, buf, bp );
				fprintf( stderr, "Socket overrun\n" );
				bp = 0;
			}
		}
		buf[bp++] = 0xc0;
		//fprintf( stderr, "WRITE AT %d (from %d)\n", bp, data_size );
		write( STDOUT_FILENO, buf, bp );
		//fprintf( stderr, "WRITE OUT AT (PC->Device) %d %02x%02x%02x%02x%02x%02x%02x\n", bp, buf[0], buf[1], buf[2], buf[3], buf[4], buf[5], buf[6] );
#endif
	}
}

int main()
{
	//system( "ip link add tapslip2 type tap 2> /dev/null" );
	//system( "ifconfig tapslip2 up 2> /dev/null" );

//	system( "nmcli connection del dummyslip" );
//	system( "nmcli connection add type dummy ifname dummyslip ipv4.method shared con-name dummyslip" );
//	system( "nmcli connection up dummyslip" );

	const char * interface = "tapslip";
	is_tap = 1;

	if( is_tap )
	{
		struct ifreq ifr;
		int err;
#if 0
		int tunsock0 = open("/dev/net/tun", O_RDWR);
		if(tunsock0 == -1) {
		    perror("tapdev: tapdev_init: open");
		    exit(1);
		}
		memset(&ifr, 0, sizeof(ifr));
		int err;
		ifr.ifr_flags = IFF_TAP | IFF_NO_PI;

		strncpy(ifr.ifr_name, "tapslip2", IFNAMSIZ);
		if( (err = ioctl(tunsock0, TUNSETIFF, (void *) &ifr)) < 0 ) {
			printf( "Can't tunsock0 this[1]\n" );
		    close(tunsock0);
		    return err;
		}

#endif
		tunsock = open("/dev/net/tun", O_RDWR);
		if(tunsock == -1) {
		    perror("tapdev: tapdev_init: open");
		    exit(1);
		}

		memset(&ifr, 0, sizeof(ifr));
		ifr.ifr_flags = IFF_TAP | IFF_NO_PI;

		strncpy(ifr.ifr_name, "tapslip", IFNAMSIZ);
		if( (err = ioctl(tunsock, TUNSETIFF, (void *) &ifr)) < 0 ) {
			fprintf( stderr, "Can't tunsock this\n" );
		    close(tunsock);
		    return err;
		}

		fprintf( stderr, "\n" );
		fprintf( stderr, "\n" );
		system( "ip link set dev tapslip address 2e:bd:4d:92:53:29" );
		fprintf( stderr, "\n" );
		fprintf( stderr, "\n" );
		system( "ifconfig tapslip up 2> /dev/null" );
		system( "brctl addbr br0" );
		system( "brctl addif br0 tapslip" );
		system( "ifconfig br0 10.37.38.1 2> /dev/null" );
		system( "ifconfig br0 up" );
		system( "ifconfig tapslip up" );
	}


	system( "dnsmasq --port 0 --no-daemon --dhcp-range=10.37.38.10,10.37.38.254 --dhcp-leasefile=/dev/null -z --conf-file=/dev/null --interface br0 --log-debug &" );

	interface = "tapslip";
	struct ifreq ifr;
	struct sockaddr_ll sa;
	size_t if_name_len=strlen(interface);
	int ss = 0;

	if( is_tap )
	{
		sock_raw = socket( AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
	}
	else
	{
		sock_raw = socket( PF_PACKET, SOCK_RAW, htons(ETH_P_ALL) );
	}

	if( sock_raw < 0 )
	{
		fprintf( stderr, "Error: Can't open socket.\n" );
		return -1;
	}
	if (if_name_len<sizeof(ifr.ifr_name)) {
		memcpy(ifr.ifr_name,interface,if_name_len);
		ifr.ifr_name[if_name_len]=0;
	
	}
	else
	{
		close( sock_raw );
		fprintf( stderr, "Error: couldn't get name\n" );
		return -1;
	}

	ioctl( sock_raw, SIOCGIFINDEX, &ifr );

	memset( &sa, 0, sizeof( sa ) );
	sa.sll_family=AF_PACKET;
	sa.sll_protocol = 0x0000;//(is_tap)?htons(ETH_P_ALL):0x0000;
	sa.sll_ifindex = ifr.ifr_ifindex;
	sa.sll_hatype = 0;
//	sa.sll_pkttype = PACKET_HOST;
	bind( sock_raw,(const struct sockaddr *)&sa, sizeof( sa ) );

//#define PROMISC
#ifdef PROMISC
	ifr.ifr_flags |= IFF_PROMISC;
	ioctl(sock_raw, SIOCSIFFLAGS, &ifr);
#endif

	if( !is_tap )
	{
		// https://stackoverflow.com/questions/10070008/reading-from-pf-packet-sock-raw-with-read-misses-packets MAYBE?
		struct packet_mreq mr = { 0 };
		memset(&mr, 0, sizeof(mr));
		mr.mr_ifindex = sa.sll_ifindex;
		mr.mr_type = PACKET_MR_PROMISC;
		if (setsockopt(sock_raw, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mr, sizeof(mr)) < 0) {
			fprintf( stderr, "Error setting packet membership\n" );
		}


		memset(&ifr, 0, sizeof(struct ifreq));
		strncpy(ifr.ifr_name, interface, IFNAMSIZ-1);
		if( ioctl( sock_raw, SIOCGIFHWADDR, &ifr ) < 0 )
		{
			fprintf( stderr, "Error: Couldn't get self-MAC\n" );
			close( sock_raw );
			return -1;
		}

	}


	//This one is really useful on some OLD systems.  On newer systems, it breaks things.
	ss = setsockopt( sock_raw, SOL_SOCKET, SO_BINDTODEVICE, interface, strlen(interface) );

	if( ss < 0 )
	{
		fprintf( stderr, "Couldn't bind to device\n" );
		close( sock_raw );
		return -1;
	}



	pthread_t thd;
	pthread_create( &thd, 0, recvthread, 0 );

	uint8_t ethframebuffer[8192];
	int ethbufferplace = 0;
	int escape = 0;
	while(1)
	{
		int c = getchar();
		//fprintf( stderr, "%c", c );
		if( c == EOF )
		{
			fprintf( stderr, "End of pipe\n" );
			exit( -3 );
		}

		if( ethbufferplace >= sizeof( ethframebuffer ) ) { ethbufferplace = 2; }

		if( escape == 2 )
		{
			// Spin here until we are released.
			if( c == 0xc0 )
			{
				ethbufferplace = 0;
				escape = 0;
			}
		}
		else if( escape == 1 )
		{
			if( c == 0xDC )
			{
				ethframebuffer[ethbufferplace++] = 0xC0;
				escape = 0;
			}
			else if( c == 0xDD )
			{
				ethframebuffer[ethbufferplace++] = 0xDB;
				escape = 0;
			}
			else
				escape = 2;
		}
		else
		{
			if( c == 0xdb ) escape = 1;
			else if( c == 0xc0 )
			{
				// Send frame
				int rs;
				if( is_tap )
				{
					rs = write( tunsock, ethframebuffer, ethbufferplace );
					#if 0
sa.sll_halen = 0;
					sa.sll_addr[0] = 0xaa;
					sa.sll_addr[1] = 0xaa;
					sa.sll_addr[2] = 0xaa;
					sa.sll_addr[3] = 0xaa;
					sa.sll_addr[4] = 0xaa;
					sa.sll_addr[5] = 0xaa;
					rs = sendto( sock_raw, ethframebuffer, ethbufferplace, MSG_NOSIGNAL, &sa, sizeof(sa) );
#endif

				}
				else
					rs = send( sock_raw, ethframebuffer, ethbufferplace, MSG_NOSIGNAL );
				//fprintf( stderr, "Sending (%d) -> %d (%d)\n", ethbufferplace, rs, is_tap );
				ethbufferplace = 0;
			}

			else
			{
				ethframebuffer[ethbufferplace++] = c;
			}
		}
	}
	return 0;
}
