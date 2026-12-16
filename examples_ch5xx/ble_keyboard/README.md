# CH570D, CH572 and CH592F Bluetooth LE keyboard

**Experimental demonstration for discussion only. Please do not merge.**

Each board runs a complete single-button HID peripheral on bare metal. A press sends the keyboard usage for A and release sends an empty report. Each board works independently. It needs no USB data connection, WCH BLE library or NimBLE. We tested simultaneous connections on CH572 and CH592F. The firmware uses ch32fun, iSLER and Mbed TLS P256-M.

This is a prototype for a test Mac. It has no independent security audit or Bluetooth qualification. Keep the debug and UART wiring trusted. Avoid sensitive input.

## CH570D keyboard

Use `--chip CH570` only for the QFN20 CH570D. This selects the CH570D package and enables the CH572 radio setup for this example only. The [WCH part comparison](https://github.com/openwch/ch570/blob/main/Datasheet/CH572DS1_en.PDF) lists 2.4 GHz support on the CH570D and omits BLE. Test the radio separately from the AES engine and the host connection.

On CH570D the probe connects to PA0 for SWDIO (pin 11) and PA1 for SWCLK (pin 12). Board TX is PA3 (pin 1) and RX is PA2 (pin 20). Leave PA9 (pin 9) released. See the [build prerequisites](#build-without-hardware) and [wiring table](#connect-the-test-board). From `examples_ch5xx/ble_keyboard`, select the probe wired to the CH570D. **Flashing replaces its application.** The first boot provisions a fresh identity on blank storage in the last two 4 KiB application sectors.

```sh
make -C ../../minichlink minichlink
python3 -B run.py probes
export WCH_LINK_SERIAL='replace-with-the-keyboard-probe-serial'
python3 -B run.py build --chip CH570 --rf20 --out runs/570-build
python3 -B run.py flash --chip CH570 --rf20 --out runs/570-live
make discover
runs/discover "CH32fun 570D"
./Pair.command --chip CH570
python3 -B run.py verify-bond --chip CH570 --rf20
```

The CH570D prints `open software AES CCM ok` only after the AES known-answer check and CCM decryption test pass. CH572 and CH592F retain the hardware backend and print `open AES CCM ok`. An advertising banner only means the firmware reached its advertising loop. The discovery tool checks for the connectable name on the Mac. Pairing requires the local passkey dialog, an encrypted subscription and macOS keyboard enumeration. The final step resets the board to test the saved bond.

### CH570D results on 16 December 2026

The original CH572 keyboard image failed the hardware AES known-answer test on this CH570D after programming and after a power cycle. A native CH570D build using the same hardware calls failed too. This identifies a nonworking hardware path on this sample. It does not establish whether the peripheral is absent, disabled or requires different initialization.

The CH570D build selects [software AES-128](aes_soft.h) at compile time. The block primitive follows [FIPS 197](https://csrc.nist.gov/pubs/fips/197/final). It transposes the state and key into bit planes, computes the S-box with finite-field arithmetic and expands the key one round at a time. It avoids secret-indexed lookup tables. The same CCM, CMAC, key derivation, random generator, passkey and bond handling run on all three targets. This implementation has not undergone an independent cryptographic or side-channel review.

The standalone on-board test verified a 27-byte encrypted payload in 19,989 µs from flash. Running the AES code in RAM reduced that to 3,606 µs. Passing the field operands by pointer removed calls back into flash for compiler-generated copies, reducing the time to **1,465 µs**. For encrypted CH570D events the keyboard begins frame preparation 1 ms earlier. RX deadlines are unchanged. The test also passed simulated pairing, bad MIC rejection, reconnect and HID checks.

The live firmware used 23,000 bytes of flash and 9,588 bytes of static RAM including RAM code. The 12 KiB device has 2,700 bytes left for the stack. The measured untouched space was 1,084 bytes after pairing and 1,272 after reconnect. Stack marking can overestimate free space. The application readback had SHA-256 `0cad8fa58292073fea5f78959c13ba46be3237faa04b7b4166ccc8e487fa6a18`. Rebuilt CH572 and CH592F RF20 images matched their earlier hardware readbacks byte for byte.

macOS discovered **CH32fun 570D** advertising HID and Battery services. Passkey pairing produced an authenticated, encrypted LE Secure Connections link, a saved bond, notification subscription and macOS HID enumeration. RF20 was `0x17313`. After a two-second supply cut the keyboard restored the bond and reconnected without pairing again. A 15.076 s idle check at a 15 ms interval recorded 1,003 accepted packets, including one duplicate, and two timeouts. There were no CRC failures, late replies, software skips or timer fallbacks. Empty link polls count toward this total. No key events were generated during the idle check. A later snapshot of all events since reconnect showed 4,592 accepted packets, five timeouts and one CRC failure. The 1,003 accepts above are a subset of that connection.

Typing on the paired Mac was confirmed manually using the physical button. The idle link counters above measure packet reception separately from that manual check.

## Optional RF20 calibration and idle timing

Use `--rf20` with the Python helper or `RF20_CALIBRATION=1` with Make to reproduce the CH570D trial. This option pulses the RX filter reset and waits for RF39 bit 8 or the 100-count LL25 deadline. CH570D and CH572 set the filter offset to three before calibration. Each device supplies its own trim. The default build keeps the previous calibration sequence.

LL24 and LL25 wake the keyboard between bonded connection events. The controller still polls during the active radio exchange. LL25 is available when calibration finishes. A backup timer disables further waits on that connection if a wake fails. Use `check-link --require-sleep` to check the interrupt counters and fallback status.

## Earlier CH572 polling reference

* A HackRF Pro decoded 12, 13 and 12 CRC-valid connectable advertisements on channels 37, 38 and 39 before reset. After reset it decoded 14, 13 and 12. All six captures matched one static random address and the CH572 payload.
* macOS paired with **CH32fun 572K** using LE Secure Connections and passkey entry. A CH592F remained independently registered as **CH32fun Open**. The CH572 restored its bond after application upgrades, a debugger reset and a two-second WCH-LinkE power interruption. The helper verified encryption, authentication, HID subscription and Mac enumeration.
* The operator confirmed PA9 input. The focused checker matched three key-down/up pairs with six acknowledged notifications on the 20,760-byte build. Repeating the check on the final 20,884-byte image after a power cycle and the endurance test also passed all three taps with no cancellations. It observes the focused AppKit view and the board's counters. It cannot identify the physical source of an individual Mac event.
* Formatting a complete status report took up to 7,077 µs on that build. The revised firmware spreads formatting across foreground passes and captures receive and notification counters together. Its longest observed pass was 2,163 µs. The final build passed both reconnect checks. Over 150.213 seconds it received 10,014 link packets including 30 duplicates, with one timeout, no software skips, no rejected packets and no late replies. This idle test includes empty polls.
* The standalone CH572 test verified AES and CCM, simulated passkey pairing and reconnect, encrypted traffic, HID and error handling. A 27-byte CCM verification took 389 µs. P-256 key generation took 1,829,993 µs with a 439 µs maximum gap between service calls. This test replaces the application and uses volatile test data.

The earlier CH572 polling readback matched the linked application, SHA-256 `df33f644161d07bb2d0a6dcedb78e8c60bd7eda06aee61e1f299c9ad2a212de1`. Of 12,288 bytes of RAM, 3,876 hold code, 228 hold initialized data and 3,600 hold BSS. That leaves 4,584 bytes before stack use. [Stack marking](stack_check.h) found a 3,024-byte unused gap during initial pairing on the first image and 3,288 bytes after bonded reconnect on the final build. Untouched slots can overstate the gap. These are observations on one board.

The [CH592F demonstration](https://github.com/cnlohr/ch32fun/pull/1013) documents the earlier PB22 pairing, typing and endurance tests. The common polling build for CH592F uses 20,808 bytes of flash and 7,728 bytes of static RAM. The CH592F used beside the CH572 was running a separate bench build.

## Build without hardware

Use Git, Python 3, Make and a RISC-V bare-metal GCC toolchain. The first build fetches [P256-M](https://github.com/Mbed-TLS/TF-PSA-Crypto/tree/76920edddcad00ac41b248e12d937b845df7bedb/drivers/p256-m/p256-m) from TF-PSA-Crypto 1.0.0. [prepare.py](prepare.py) verifies both source hashes and adapts a local copy under `runs/` so that long field operations can service the radio. It preserves the upstream Apache-2.0 OR GPL-2.0-or-later notices.

```sh
cd examples_ch5xx/ble_keyboard
make build TARGET_MCU=CH570 RF20_CALIBRATION=1
make build TARGET_MCU=CH572
make build TARGET_MCU=CH592
```

The following checks were run on macOS with Apple command line tools and pyserial. The Python build helper defaults to `riscv-none-elf`. Set the `PREFIX` environment variable to the installed cross-toolchain prefix if different. Give each build, flash or logged run a **new** output directory.

```sh
python3 -B run.py build --chip CH572 --out runs/build
make test
make key-window
```

The helper compares the binary to the ELF, checks the link map and records memory use. Host tests cover channel selection, button debounce, storage failures, Bluetooth crypto vectors, simulated pairing, encrypted retries, suspend, subscriptions, protocol changes, LED output and the foreground checker. The Mac tests run the CH570D software AES implementation against Apple CommonCrypto for 4,096 distinct input cases, including in-place operation, and use it throughout the BLE vector and link tests.

## Connect the test board

Use a spare board with a 32 MHz crystal, antenna and a WCH-LinkE in RISC-V mode. The CPU runs at 60 MHz. Connect the board's TIO and TCK to the corresponding probe debug pins, ground and a single 3.3 V supply. Use one probe per board. The UART runs at 115200 8N1.

| Connection or option | CH570D | CH572 | CH592F |
|---|---|---|---|
| `--chip` | `CH570` | `CH572` | `CH592` (default) |
| Probe UART TX to board RX | PA2 | PA2 | PB4 |
| Probe UART RX from board TX | PA3 | PA3 | PB7 |
| Normally open button to ground | PA9 | PA9 | PB22 |
| Bluetooth name | CH32fun 570D | CH32fun 572K | CH32fun Open |
| Reserved identity sectors | `0x3a000–0x3bfff` | `0x3a000–0x3bfff` | `0x6e000–0x6ffff` |

Use a free input pin as wired above. The internal pull-up is enabled. Some boards route PA9 to an LED. Check the schematic before wiring the switch. Use a built-in switch only if it pulls the specified pin to ground. Release the button for reset and before the first tap.

**Flashing replaces the application.** The demo reserves the last 8 KiB of program flash. Start with those sectors erased on a new board. It checks ownership before writing and stops on unexpected contents. A mass erase or overlapping application can destroy the identity. The programmer checks the requested chip, flash protection, image markers, padded length and readback. It never automatically unprotects a board.

Build this branch's minichlink using libusb and pkg-config. Close other serial clients. Pick the probe that is physically wired to the target. The following commands are an alternative to the CH570D walkthrough above. Change `CHIP` and the serial together when switching targets.

```sh
make -C ../../minichlink minichlink
python3 -B run.py probes
export CHIP=CH570
export WCH_LINK_SERIAL='replace-with-the-keyboard-probe-serial'
python3 -B run.py flash --chip "$CHIP" --rf20 --out runs/first-flash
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
| `python3 -B run.py check-link --chip "$CHIP" --packets 100000 --require-sleep --out runs/link-wake` | Require a continuous ready link, wait activity and both timer interrupts with no fallback. |
| `python3 -B run.py wake-test --chip "$CHIP" --out runs/wake-probe` | **Replaces the application** with the LL24, LL25 and backup wake diagnostic. Reflash the keyboard afterwards. |
| `python3 -B run.py verify-bond --chip "$CHIP"` | Reset a connected board and verify the saved bond and Mac reconnect. |
| `python3 -B run.py verify-power --chip "$CHIP"` | Cycle the probe supply for two seconds. Use only when the WCH-LinkE is the sole supply. |
| `python3 -B run.py verify-identity --chip "$CHIP"` | Before pairing only, check advertising on 37, 38 and 39 across a reset. Requires HackRF, hackrf_transfer, NumPy and SciPy. |
| `python3 -B run.py selftest --chip "$CHIP" --out runs/selftest` | **Replaces the application** with a synthetic peer test using volatile storage. Flash the normal build again afterwards. |

## Reading the implementation

* [ble_keyboard.c](ble_keyboard.c) handles connectable advertising, scan responses and event timing. [iSLER_ble.h](../../extralibs/iSLER_ble.h) provides the radio operations and [iSLER_ble_link.h](../../extralibs/iSLER_ble_link.h) decodes connection parameters and selects data channels.
* [rx_window.h](rx_window.h) combines clock accuracy with elapsed time since the previous accepted packet. At the Mac's 15 ms interval and SCA class 1, setup begins 352 µs before the predicted anchor. Acquisition, parameter changes and recovery retain at least 900 µs of lead. [keyboard_wake.h](keyboard_wake.h) uses LL24 and LL25 interrupts for bonded idle gaps, with a dedicated TMR1 backup. SysTick measures absolute time. Active radio exchanges still poll. Power consumption has not been measured.
* [controller.h](controller.h) handles sequence numbers, retransmission, fixed L2CAP channels, control procedures and encryption. The response is staged in advance for the 150 µs turnaround. The controller verifies the MIC before committing a sequence change or delivering encrypted data.
* [security.h](security.h), [crypto.h](crypto.h) and [port.h](port.h) implement passkey pairing, key derivation, encryption and hardware access. [bond_store.h](bond_store.h) checks record integrity. The seed and keys remain recoverable with physical flash access. CRC provides no rollback protection.
* [profile.h](profile.h) serves ATT and HID over GATT. [keyboard.h](keyboard.h) debounces the switch and [keyboard_report.h](keyboard_report.h) describes the reports. The battery level is a fixed 100% and LED state has no physical output.

The controller supports one central, one LE 1M exchange per interval, 27-byte data payloads and ATT MTU 23. Pairing requires Secure Connections with a 16-byte key. Wider interoperability, deep sleep, flash latency, power use and a reusable interface remain open work.
