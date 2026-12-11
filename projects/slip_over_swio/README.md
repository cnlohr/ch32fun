## SLIP-over-SWIO test

WARNING: This only works on Linux, because it relies heavily on tap network devices.  You must have `dnsmasq` installed to your system for this to work.

Default build is for a ch32v003.

### Structure

This stack creates a TAP device, `tapslip` and `br0` that contains `tapslip`, which it then assigns the address of `10.37.38.1` to.  It then attaches a `dnsmasq` DHCP server to grant the slave processor an IP.

Then, it creates a fifo pair, to connect the `tapgateway` to `minichlink` over its `stdin` and `stdout` interface (debugprintf over SWIO).

The firmware on the 003 then decodes all input as packets, and sends back packets via printf() to minichlink.

### Usage


```
$ make clean all
```

then, to run the link

```
$ sudo make test
(mkfifo fifo0 fifo1 2>/dev/null)||(true)
./tapgateway > fifo0 < fifo1 &
../../ch32fun/../minichlink/minichlink -T < fifo0 > fifo1


minichlink version - 6097208c5220741be998cd2a0cf628dde54f002c


device br0 already exists; can't create bridge with the same name
dnsmasq: started, version 2.91 DNS disabled
dnsmasq: compile time options: IPv6 GNU-getopt DBus no-UBus i18n IDN2 DHCP DHCPv6 no-Lua TFTP conntrack ipset nftset auth DNSSEC loop-detect inotify dumpfile
dnsmasq-dhcp: DHCP, IP range 10.37.38.10 -- 10.37.38.254, lease time 1h
dnsmasq-dhcp: DHCP, sockets bound exclusively to interface br0
Found CH570-funprog
Programmer firmware version 5.40-308f
Interface Setup
Detected CH32V003
Flash Storage: 16 kB
Part UUID: a8-4b-ab-cd-10-5e-bc-46
Part Type: 00-31-05-00
Read protection: disabled
Terminal started

dnsmasq-dhcp: DHCPDISCOVER(br0) 46:bc:5e:10:4b:a8 
dnsmasq-dhcp: DHCPOFFER(br0) 10.37.38.68 46:bc:5e:10:4b:a8 
```

As you can see, the ch32v003 should attempt to pull an IP address.

