# minichlink

A free, open mechanism to use the a variety of programmers for flashing and debugging all of WCH chips supported by ch32fun.

## WCH-LinkE

A $4 official programming dongle suitable for working with any MCU produced by WCH. The most robust tool for this tasks. Most of the chip specific functions are contained inside it's firmware, so when trying out newly released chips you may be required to update its firmware to the latest version. You can do this by using official WCH link utility tool (Windows only), or by using one of opensource tools like [wlink-iap](https://github.com/cjacker/wlink-iap).

If on Linux, make sure to install the provided udev rules rule to `/etc/udev/rules.d/`. This can be done by issuing `make install_udev_rules` as root. The makefile target will also tell the udev daemon to reload the new rules and re-evaluate them on already attached devices, essentially saving you a reboot/replug.

On Windows, if you will most certainly need install the WinUSB driver over the WCH interface 1 by using a Zadig utility. Once you've switched to WinUSB driver you will be unable to use official WCH tools and will have to reinstall proprietary driver (and then again switch to WinUSB if you decide to use minichlink again).

The exe here is pretty compact and contains everything except for the libusb driver.  In Linux you need `libusb-1.0-dev`.

## Usage

```
Usage: minichlink [args]
 --expect-chip NAME  Require exact detected part name before commands (must be first)
 single-letter args may be combined, i.e. -3r
 multi-part args cannot.
 -3 Enable 3.3V
 -5 Enable 5V
 -t Disable 3.3V
 -f Disable 5V
 -k Skip programmer initialization
 -c [serial port, try /dev/ttyACM0 or COM11 etc] or [VID+PID of USB for b003boot, try 0x1209b003] or network address
 -C [specified programmer, eg. b003boot, ardulink, esp32s2chfun, funprog, isp, linke]
 -l [programmer USB serial; omit for default device selection]
 -u Clear all code flash - by power off (also can unbrick)
 -a Reboot into Halt
 -A Go into Halt without reboot
 -b Reboot out of Halt
 -B Reboot into BOOTLOADER and halt
 -e Resume from halt
 -E Erase chip
 -D Configure NRST as GPIO
 -d Configure NRST as NRST
 -i Show chip info
 -s [debug register] [value]
 -m [debug register]
 -T Terminal Only (must be last arg)
 -G Terminal + GDB (must be last arg)
 -P Enable Read Protection
 -p Disable Read Protection
 -N Enable Debug Module
 -n Disable Debug Module
 -S set FLASH/SRAM split [FLASH kbytes] [SRAM kbytes]
 -w [binary image to write] [address, decimal or 0x, try0x08000000]
 -r [output binary image] [memory address, decimal or 0x, try 0x08000000] [size, decimal or 0x, try 16384]
   Note: for memory addresses, you can use 'flash' 'bootloader' 'option' 'eeprom' 'ram' and say "ram+0x10" for instance
   For filename, you can use - for raw (terminal) or + for hex (inline).
 -X [programmer-specific command, for funprog programmer, -X u1 (to enable CDC UART)] consult funprog's readme 
```

## Funprog

Minichlink has support for a variety of programmers, but one of them is not like the others. Funprog is a custom programmer protocol that is used in multiple firmwares for boards based on ESP32, CH32V003, CH570 and even good old ATMEGA (Arduino UNO, Nano, Pro Micro). Any of them can be used for all minichlink functions with all supported target chips.

Programmer auto detection of funprog will only work for USB HID, for Serial and Websocket transports you will have to specify the port/address manually using this format: ``./minichlink -C funprog -c S:/dev/ttyUSB0`` for Serial and ``./minichlink -C funprog -c w:192.168.0.1`` for Websocket. For websocket you can use MDNS auto detection by doing ``./minichlink -C funprogw``.

Also different funprog firmwares have different additional settings that can be changed using ``-X`` command. You can enable/disable CDC UART, enter credentials to connect to your WiFi, control onboard RGB leds and more. Check readme file of a specific firmware version you're using.

### OS quirks

Serial drivers for Windows and MacOS are weird, so expect it to work worse, slower than on linux or simply not work at all.

If you get to ``Switching to 500000 baud`` message and then it hangs, that means that for whatever reason it didn't received a confirmation from the programmer after baud rate change. Close minichlink and try with ``s:`` **lower case s** option, this will work at 115200 and won't attempt switching higher.

USB and Websocket should work the same across all platforms. For USB HID on linux don't forget to set udev rules for a specific PID/VID or you will probably have to use minichlink with ``sudo``.

## TODO:

- [ ] Auto discovery mode where it looks for every programmer available and lets user choose one
- [ ] Human readable option bytes for CH32, the same way it is done for CH5xx
- [ ] Flashing progress visualization of some kine for CH32, either the same as for CH5xx, or make both better (progress bar?)
- [ ] Option for writing cleanly (perform whole-chip erase)
- [ ] Option to verify flash after writing
- [ ] Optimize flash writing for CH32
- [ ] Add manual chip selector, for example to be able to perform unbrick
- [ ] Find a better (stable) way to switch to higher baud rate for serial transport
