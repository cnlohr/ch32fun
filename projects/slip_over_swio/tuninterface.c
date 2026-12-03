// https://stackoverflow.com/questions/1003684/how-to-interface-with-the-linux-tun-driver

#include <fcntl.h>     /* O_RDWR */
#include <stdio.h>     /* perror(), printf(), fprintf() */
#include <stdlib.h>    /* exit(), malloc(), free() */
#include <string.h>    /* memset(), memcpy() */
#include <sys/ioctl.h> /* ioctl() */
#include <unistd.h>    /* read(), close() */

/* includes for struct ifreq, etc */
#include <linux/if.h>
#include <linux/if_tun.h>
#include <sys/socket.h>
#include <sys/types.h>

int main()
{
	char* devname = "tun_minislip";

	struct ifreq ifr;
	int fd, err;

	if ((fd = open("/dev/net/tun", O_RDWR)) == -1) {
		perror("open /dev/net/tun");
		exit(1);
	}
	memset(&ifr, 0, sizeof(ifr));
	ifr.ifr_flags = IFF_TUN;
	strncpy(ifr.ifr_name, devname, IFNAMSIZ); // devname = "tun0" or "tun1", etc

	/* ioctl will use ifr.if_name as the name of TUN
	* interface to open: "tun0", etc. */
	if ((err = ioctl(fd, TUNSETIFF, (void*)&ifr)) == -1)
	{
		perror("ioctl TUNSETIFF");
		close(fd);
		exit(1);
	}

	fprintf( stderr, "%s connected\n", ifr.ifr_name );
	sleep(100);

	return fd;
}
