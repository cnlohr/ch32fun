# CH592F Bluetooth LE keyboard

**Experimental demonstration for discussion only. Please do not merge.**

Press the switch on PB22 and the paired Mac types `a` on a US keyboard layout. The CH592F runs the radio, controller, pairing and HID service on bare metal. It uses ch32fun, iSLER and Mbed TLS P256-M. The build needs no WCH SDK, proprietary BLE library, NimBLE, second radio or USB connection to the CH592F.

This is a one-button prototype for a test Mac. It has no independent security audit or Bluetooth qualification. Keep the debug and UART wiring trusted. Do not use it for sensitive input.

## What worked on hardware

* A CH592F paired directly with macOS using LE Secure Connections and passkey entry. The Mac enumerated **CH32fun Open** as a Bluetooth keyboard.
* A debugger reset and a two-second interruption of the WCH-LinkE 3.3 V supply each restored the bond, encryption, HID subscription and Mac keyboard registration without another passkey.
* The operator confirmed that pressing PB22 typed `a` on the Mac. A later UART sample showed 54 HID reports queued, 54 acknowledged and none cancelled. Those are cumulative counts. Individual key-down and key-up events still need to be correlated across sleep and wake.
* Two idle connection checks received 10,079 and 10,083 link packets, with 25 and 22 missed events respectively. Both remained connected with zero late replies. The receive counts include empty polls and duplicates. These runs do not measure key throughput.
* The demo build matched the application read back from the board byte for byte. It used 19,852 bytes of flash and 10,240 bytes of static RAM excluding stack. The SHA-256 with the bench toolchain was `91ad56e2a7cd81025871035ea4c2a1b3df5c95355f21e00f5deffb184a05d8ab`.

## Build without hardware

Use Git, Python 3, Make and a RISC-V bare-metal GCC toolchain. The first build fetches [P256-M](https://github.com/Mbed-TLS/TF-PSA-Crypto/tree/76920edddcad00ac41b248e12d937b845df7bedb/drivers/p256-m/p256-m) from TF-PSA-Crypto 1.0.0. [prepare.py](prepare.py) verifies both source hashes and adapts a local copy under `runs/` so that long field operations can service the radio. It preserves the upstream Apache-2.0 OR GPL-2.0-or-later notices.

```sh
cd examples_ch5xx/ble_keyboard
make build
```

The following checks were run on macOS with Apple command line tools and pyserial. The Python build helper defaults to `riscv-none-elf`. Set the `PREFIX` environment variable to the installed cross-toolchain prefix if different. Give each build, flash or logged run a **new** output directory.

```sh
python3 -B run.py build --out runs/build
make test
make key-window
```

The helper compares the binary to the ELF, checks the link map and records memory use. Host tests cover channel selection, button debounce, storage failures, Bluetooth crypto vectors, simulated pairing, encrypted retries, suspend, subscriptions, protocol changes, LED output and the foreground checker. CommonCrypto supplies AES only for the Mac tests. The device uses its AES peripheral.

## Connect one CH592F

Use a spare board with a 32 MHz crystal, antenna and a WCH-LinkE in RISC-V mode. The example runs at 60 MHz. Connect debug, ground and a single 3.3 V supply. The WCH-LinkE's serial port runs at 115200 8N1.

| CH592F | Connection |
| --- | --- |
| PB14 / TIO | WCH-LinkE DIO |
| PB15 / TCK | WCH-LinkE CLK |
| PB4 / RXD0 | Probe UART TX |
| PB7 / TXD0 | Probe UART RX |
| PB22 | Normally open momentary switch to GND, internal pull-up enabled |

If the board's BOOT switch connects PB22 to ground, use it. Leave it released while resetting or powering up. A held switch has to be released before the first tap.

**Flashing replaces the application.** Reserve the last 8 KiB of program flash at `0x6e000–0x6ffff` for two identity records. Start with those sectors erased. The helper verifies the application by readback and refuses oversized images. The firmware stops on unrecognised records. A mass erase or an overlapping image can destroy the bond.

Build this branch's minichlink with libusb and pkg-config. The helper uses its `--expect-chip CH592` guard on the programming connection. Close other serial clients and identify the probe connected to the keyboard.

```sh
make -C ../../minichlink minichlink
python3 -B run.py probes
export WCH_LINK_SERIAL='replace-with-the-keyboard-probe-serial'
python3 -B run.py flash --out runs/first-flash
./Pair.command
```

On Apple Silicon with Homebrew libusb and no pkg-config, use this build command for minichlink.

```sh
make -C ../../minichlink minichlink \
  LIBUSB_INCS=-I/opt/homebrew/opt/libusb/include/libusb-1.0 \
  LIBUSB_LIBS='-L/opt/homebrew/opt/libusb/lib -lusb-1.0'
```

1. On blank storage the flash helper supplies 32 random bytes from the host OS over the wired UART. The board saves an identity and advances the stored seed at boot.
2. In Bluetooth Settings choose **Connect** beside **CH32fun Open**. Enter the six digits shown by macOS into the local hidden pairing dialog, including leading zeros. Cancel unexpected prompts. The helper sends the digits over the UART. Keep passkeys out of command lines and logs.
3. Wait for confirmation of an authenticated, bonded, subscribed keyboard. Run `"./Check Key.command"`, release PB22 and click **Start**. Tap once when prompted. Keep the test window in front. The checker expects a down/up pair, two acknowledged reports and a quiet follow-up sample. It uses no global event monitor. The button is the only source of key presses.

For an existing paired board, use `python3 -B run.py status` first. An upgrade with `flash --require-bond --out runs/upgrade` suppresses initial provisioning and checks for a saved bond **after** writing the application. The example keeps one peer. Forgetting it on the Mac alone can leave the board bound to the old record. There is no automatic bond replacement.

## Additional checks

| Command from this directory | Effect |
| --- | --- |
| `python3 -B run.py check-key --taps 3` | Check three individual physical taps in a foreground Mac window. |
| `python3 -B run.py check-link --out runs/link` | Watch at least 10,000 additional link receives and save numeric UART counters. |
| `python3 -B run.py verify-bond` | Reset a connected board and verify the saved bond and Mac reconnect. |
| `python3 -B run.py verify-power` | Cycle the probe supply for two seconds. Use only when the WCH-LinkE is the sole supply. |
| `python3 -B run.py verify-identity` | Before pairing only, check advertising on 37, 38 and 39 across a reset. Requires HackRF, hackrf_transfer, NumPy and SciPy. |
| `python3 -B run.py selftest --out runs/selftest` | **Replaces the application** with a synthetic peer test using volatile storage. Flash the normal build again afterwards. |

## Reading the implementation

* [ble_keyboard.c](ble_keyboard.c) handles connectable advertising, scan responses and event timing. [iSLER_ble.h](../../extralibs/iSLER_ble.h) provides the radio operations and [iSLER_ble_link.h](../../extralibs/iSLER_ble_link.h) decodes connection parameters and selects data channels.
* [controller.h](controller.h) handles sequence numbers, retransmission, fixed L2CAP channels, control procedures and encryption. A staged frame meets the 150 µs turnaround. The controller verifies the MIC before committing a sequence change or delivering encrypted data.
* [security.h](security.h), [crypto.h](crypto.h) and [port.h](port.h) implement passkey pairing, key derivation, encryption and hardware access. [bond_store.h](bond_store.h) checks record integrity. The seed and keys remain recoverable with physical flash access. CRC provides no rollback protection.
* [profile.h](profile.h) serves ATT and HID over GATT. [keyboard.h](keyboard.h) debounces PB22 and [keyboard_report.h](keyboard_report.h) describes the reports. The battery level is a fixed 100% and LED state has no physical output.

The controller supports one central, one LE 1M exchange per interval, 27-byte data payloads and ATT MTU 23. Pairing requires Secure Connections with a 16-byte key. Wider interoperability, sleep and wake, flash latency, power use and a reusable interface remain open work.
