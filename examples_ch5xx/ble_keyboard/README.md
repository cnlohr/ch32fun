# CH572 and CH592F Bluetooth LE keyboard

**Experimental demonstration for discussion only. Please do not merge.**

Each board runs a complete single-button HID peripheral on bare metal. A press sends the keyboard usage for A and release sends an empty report. The Mac can connect to both boards at once. Neither board needs the other, a USB data connection, the WCH BLE library or NimBLE. The firmware uses ch32fun, iSLER and Mbed TLS P256-M.

This is a prototype for a test Mac. It has no independent security audit or Bluetooth qualification. Keep the debug and UART wiring trusted. Avoid sensitive input.

## CH572 bench results

* A HackRF Pro decoded 12, 13 and 12 CRC-valid connectable advertisements on channels 37, 38 and 39 before reset. After reset it decoded 14, 13 and 12. All six captures matched one static random address and the CH572 payload.
* macOS paired with **CH32fun 572K** using LE Secure Connections and passkey entry. A CH592F remained independently registered as **CH32fun Open**. The CH572 restored its bond after application upgrades, a debugger reset and a two-second WCH-LinkE power interruption. The helper verified encryption, authentication, HID subscription and Mac enumeration.
* The operator confirmed PA9 input. The focused checker matched three key-down/up pairs with six acknowledged notifications on the 20,760-byte build. Repeating the check on the final 20,884-byte image after a power cycle and the endurance test also passed all three taps with no cancellations. It observes the focused AppKit view and the board's counters. It cannot identify the physical source of an individual Mac event.
* Formatting a complete status report took up to 7,077 µs on that build. The revised firmware spreads formatting across foreground passes and captures receive and notification counters together. Its longest observed pass was 2,163 µs. The final build passed both reconnect checks. Over 150.213 seconds it received 10,014 link packets including 30 duplicates, with one timeout, no software skips, no rejected packets and no late replies. This idle test includes empty polls.
* The standalone CH572 test verified AES and CCM, simulated passkey pairing and reconnect, encrypted traffic, HID and error handling. A 27-byte CCM verification took 389 µs. P-256 key generation took 1,829,993 µs with a 439 µs maximum gap between service calls. This test replaces the application and uses volatile test data.

The CH572 readback matched the linked application, SHA-256 `df33f644161d07bb2d0a6dcedb78e8c60bd7eda06aee61e1f299c9ad2a212de1`. Of 12,288 bytes of RAM, 3,876 hold code, 228 hold initialized data and 3,600 hold BSS. That leaves 4,584 bytes before stack use. [Stack marking](stack_check.h) found a 3,024-byte unused gap during initial pairing on the first image and 3,288 bytes after bonded reconnect on the final build. Untouched slots can overstate the gap. These are observations on one board.

The [CH592F demonstration](https://github.com/cnlohr/ch32fun/pull/1013) documents the earlier PB22 pairing, typing and endurance tests. This branch also builds for CH592F. Its final CH592F build uses 20,808 bytes of flash and 7,728 bytes of static RAM. The CH592F used beside the CH572 was running a separate bench build.

## Build without hardware

Use Git, Python 3, Make and a RISC-V bare-metal GCC toolchain. The first build fetches [P256-M](https://github.com/Mbed-TLS/TF-PSA-Crypto/tree/76920edddcad00ac41b248e12d937b845df7bedb/drivers/p256-m/p256-m) from TF-PSA-Crypto 1.0.0. [prepare.py](prepare.py) verifies both source hashes and adapts a local copy under `runs/` so that long field operations can service the radio. It preserves the upstream Apache-2.0 OR GPL-2.0-or-later notices.

```sh
cd examples_ch5xx/ble_keyboard
make build TARGET_MCU=CH572
make build TARGET_MCU=CH592
```

The following checks were run on macOS with Apple command line tools and pyserial. The Python build helper defaults to `riscv-none-elf`. Set the `PREFIX` environment variable to the installed cross-toolchain prefix if different. Give each build, flash or logged run a **new** output directory.

```sh
python3 -B run.py build --chip CH572 --out runs/build
make test
make key-window
```

The helper compares the binary to the ELF, checks the link map and records memory use. Host tests cover channel selection, button debounce, storage failures, Bluetooth crypto vectors, simulated pairing, encrypted retries, suspend, subscriptions, protocol changes, LED output and the foreground checker. CommonCrypto supplies AES only for the Mac tests. The device uses its AES peripheral.

## Connect the test board

Use a spare board with a 32 MHz crystal, antenna and a WCH-LinkE in RISC-V mode. The CPU runs at 60 MHz. Connect the board's TIO and TCK to the corresponding probe debug pins, ground and a single 3.3 V supply. Use one probe per board. The UART runs at 115200 8N1.

| Connection or option | CH572 | CH592F |
|---|---|---|
| `--chip` | `CH572` | `CH592` (default) |
| Probe UART TX to board RX | PA2 | PB4 |
| Probe UART RX from board TX | PA3 | PB7 |
| Normally open button to ground | PA9 | PB22 |
| Bluetooth name | CH32fun 572K | CH32fun Open |
| Reserved identity sectors | `0x3a000–0x3bfff` | `0x6e000–0x6ffff` |

Use a free input pin as wired above. The internal pull-up is enabled. Some boards route PA9 to an LED. Check the schematic before wiring the switch. Use a built-in switch only if it pulls the specified pin to ground. Release the button for reset and before the first tap.

**Flashing replaces the application.** The demo reserves the last 8 KiB of program flash. Start with those sectors erased on a new board. It checks ownership before writing and stops on unexpected contents. A mass erase or overlapping application can destroy the identity. The programmer checks the requested chip, flash protection, image markers, padded length and readback. It never automatically unprotects a board.

Build this branch's minichlink using libusb and pkg-config. Close other serial clients. Pick the probe that is physically wired to the target. The commands below use a CH572. Change `CHIP` and the serial together when switching targets.

```sh
make -C ../../minichlink minichlink
python3 -B run.py probes
export CHIP=CH572
export WCH_LINK_SERIAL='replace-with-the-keyboard-probe-serial'
python3 -B run.py flash --chip "$CHIP" --out runs/first-flash
./Pair.command --chip "$CHIP"
```

On Apple Silicon with Homebrew libusb and no pkg-config, use this build command for minichlink.

```sh
make -C ../../minichlink minichlink \
  LIBUSB_INCS=-I/opt/homebrew/opt/libusb/include/libusb-1.0 \
  LIBUSB_LIBS='-L/opt/homebrew/opt/libusb/lib -lusb-1.0'
```

1. On blank storage the flash helper supplies 32 random bytes from the host OS over the wired UART. The board saves an identity and advances the stored seed at boot.
2. In Bluetooth Settings choose **Connect** beside the name in the table. Enter the six digits shown by macOS into the local hidden pairing dialog, including leading zeros. Cancel unexpected prompts. The helper sends the digits over the UART. Keep passkeys out of command lines and logs.
3. Wait for confirmation of an authenticated, bonded, subscribed keyboard. Run `"./Check Key.command" --chip "$CHIP"`, release the switch and click **Start**. Tap once when prompted. Keep the test window in front. The checker expects a down/up pair, two acknowledged reports and a quiet follow-up sample. It uses no global event monitor. The button is the only source of key presses.

For an existing paired board, use `python3 -B run.py status --chip "$CHIP"` first. An upgrade with `flash --chip "$CHIP" --require-bond --out runs/upgrade` suppresses initial provisioning and checks for a saved bond **after** writing the application. The example keeps one peer. Forgetting it on the Mac alone can leave the board bound to the old record. There is no automatic bond replacement.

## Additional checks

| Command from this directory | Effect |
| --- | --- |
| `python3 -B run.py check-key --chip "$CHIP" --taps 3` | Check three individual physical taps in a foreground Mac window. |
| `python3 -B run.py check-link --chip "$CHIP" --out runs/link` | Watch at least 10,000 additional link receives and save numeric UART counters. |
| `python3 -B run.py verify-bond --chip "$CHIP"` | Reset a connected board and verify the saved bond and Mac reconnect. |
| `python3 -B run.py verify-power --chip "$CHIP"` | Cycle the probe supply for two seconds. Use only when the WCH-LinkE is the sole supply. |
| `python3 -B run.py verify-identity --chip "$CHIP"` | Before pairing only, check advertising on 37, 38 and 39 across a reset. Requires HackRF, hackrf_transfer, NumPy and SciPy. |
| `python3 -B run.py selftest --chip "$CHIP" --out runs/selftest` | **Replaces the application** with a synthetic peer test using volatile storage. Flash the normal build again afterwards. |

## Reading the implementation

* [ble_keyboard.c](ble_keyboard.c) handles connectable advertising, scan responses and event timing. [iSLER_ble.h](../../extralibs/iSLER_ble.h) provides the radio operations and [iSLER_ble_link.h](../../extralibs/iSLER_ble_link.h) decodes connection parameters and selects data channels.
* [rx_window.h](rx_window.h) combines clock accuracy with elapsed time since the previous accepted packet. At the Mac's 15 ms interval and SCA class 1, setup begins 352 µs before the predicted anchor. Acquisition, parameter changes and recovery retain at least 900 µs of lead. This version still polls SysTick. Power consumption has not been measured.
* [controller.h](controller.h) handles sequence numbers, retransmission, fixed L2CAP channels, control procedures and encryption. The response is staged in advance for the 150 µs turnaround. The controller verifies the MIC before committing a sequence change or delivering encrypted data.
* [security.h](security.h), [crypto.h](crypto.h) and [port.h](port.h) implement passkey pairing, key derivation, encryption and hardware access. [bond_store.h](bond_store.h) checks record integrity. The seed and keys remain recoverable with physical flash access. CRC provides no rollback protection.
* [profile.h](profile.h) serves ATT and HID over GATT. [keyboard.h](keyboard.h) debounces the switch and [keyboard_report.h](keyboard_report.h) describes the reports. The battery level is a fixed 100% and LED state has no physical output.

The controller supports one central, one LE 1M exchange per interval, 27-byte data payloads and ATT MTU 23. Pairing requires Secure Connections with a 16-byte key. Wider interoperability, sleep and wake, flash latency, power use and a reusable interface remain open work.
