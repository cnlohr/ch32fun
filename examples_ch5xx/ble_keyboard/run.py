"""Build and read back a CH592F open image. Never store radio keys or entropy on disk."""
import argparse
from contextlib import nullcontext
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import tempfile
import time

import fixture
import hid_check

HERE=Path(__file__).resolve().parent


def check_link(out,image):
    """Check the actual linker inputs, including archives selected by the linker."""
    link_map=(HERE/"ble_keyboard.map").read_text()
    if re.search(r"vendor-sdk|lib(?:ch59\w*ble|isp592)\.a",link_map,re.IGNORECASE):
        raise RuntimeError("vendor SDK input in open firmware")
    for row in link_map.splitlines():
        for archive in re.findall(r"([^/\s]+\.a)(?:\(|\s|$)",row):
            if archive!="libgcc.a":
                raise RuntimeError("unexpected archive "+archive)
    prefix=os.environ.get("PREFIX","riscv-none-elf")
    size=subprocess.check_output([prefix+"-size","-A",HERE/"ble_keyboard.elf"],text=True)
    sections={m[1]:int(m[2]) for m in re.finditer(r"^(\.\w+)\s+(\d+)\s+",size,re.M)}
    footprint={name:sections[name] for name in (".highcode",".data",".bss")}
    footprint["ram_without_stack"]=sum(footprint.values())
    with tempfile.TemporaryDirectory() as tmp:
        expected=Path(tmp)/"firmware.bin"
        subprocess.run([prefix+"-objcopy","-R",".storage","-O","binary",
                        HERE/"ble_keyboard.elf",expected],check=True)
        if expected.read_bytes()!=image:
            raise ValueError("application binary differs from linked ELF")
    footprint["flash"]=len(image)
    (out/"footprint.json").write_text(json.dumps(footprint,indent=2)+"\n")
    (out/"link.map").write_text(link_map)


def boot(uart,testing=False,allow_seed=True,require_bond=False):
    deadline=time.monotonic()+(100 if testing else 20)
    first=restored=False
    while time.monotonic()<deadline:
        line=uart.read_until(b"\n",size=160).decode("ascii",errors="ignore").strip()
        if line.startswith(("error ","open ","advertising ","PASS ","started ")):
            print(line,flush=True)
        if line==("open CH592F test" if testing else "open CH592F"):
            first=True
            restored=False
        if first and line=="started bonds=1":
            restored=True
        if first and require_bond and line in ("started bonds=0","passkey requested"):
            raise RuntimeError("expected a saved keyboard bond")
        if first and line.startswith("error "):
            raise RuntimeError("device startup failed")
        if first and not testing and line=="open seed required":
            if not allow_seed or require_bond:
                raise RuntimeError("missing identity after reset")
            if uart.write(b"\xd8"+secrets.token_bytes(32))!=33:
                raise OSError("short provisioning write")
        if first and line==("open selftest passed" if testing else "advertising CH32fun Open"):
            if require_bond and not restored:
                raise RuntimeError("missing bond confirmation before advertising")
            return
    raise TimeoutError("missing open device boot marker")


def verify_identity(probe):
    """Check that an unpaired device keeps its static AdvA across a real reset."""
    import check_advertising as air
    import serial
    port=fixture.target(probe)
    idle="state link=0 enc=0 auth=0 bonds=0 notify=0 ready=0 sc=0 store=1"
    with serial.Serial(port,115200,timeout=.35,exclusive=True) as uart:
        uart.reset_input_buffer()
        if idle not in fixture.monitor(uart,4):
            raise RuntimeError("need an unpaired open keyboard")
        before=air.check(air.OPEN)
        with tempfile.TemporaryDirectory() as d:
            if fixture.target(probe)!=port:
                raise RuntimeError("probe changed")
            lines=fixture.monitor(uart,3)
            if not lines or lines[-1]!=idle:
                raise RuntimeError("board no longer idle")
            log=fixture.command([fixture.LINK,"--expect-chip","CH592","-C","linke","-l",probe,"-b"],
                              Path(d),"reset.log",15)
            if fixture.detected(log)!="CH592":
                raise RuntimeError("unexpected reset target")
        boot(uart,allow_seed=False)
        if idle not in fixture.monitor(uart,4) or before!=air.check(air.OPEN):
            raise RuntimeError("unpaired advertising identity changed")
        print("PASS same unpaired device address on all three channels across reset")


def verify_power(probe,seconds):
    """Toggle only the identified WCH-LinkE's 3.3 V output. No debugger reset."""
    import serial
    port=fixture.target(probe)
    name="CH32fun Open"
    ready=fixture.ready_line(name)
    with serial.Serial(port,115200,timeout=.35,exclusive=True) as uart:
        uart.reset_input_buffer()
        if ready not in fixture.monitor(uart,4) or not fixture.mac_keyboard(name):
            raise RuntimeError("need a subscribed authenticated macOS keyboard")
        with tempfile.TemporaryDirectory() as d:
            if fixture.target(probe)!=port:
                raise RuntimeError("probe changed")
            def power(option,log):
                # -k must be first to avoid attaching the debugger or applying a reset.
                fixture.command([fixture.LINK,option,"-C","linke","-l",probe],Path(d),log,15)
            try:
                power("-kt","off.log")
                time.sleep(2)
                uart.reset_input_buffer()
            finally:
                power("-k3","on.log")
        end=time.monotonic()+seconds
        booted=restored=False
        while time.monotonic()<end:
            line=uart.read_until(b"\n",size=160).decode("ascii",errors="ignore").strip()
            if line=="open CH592F":
                booted=True
            if line.startswith("error ") or line in ("passkey requested","started bonds=0","open seed required"):
                raise RuntimeError("no authenticated reconnect after power cycle")
            if line=="started bonds=1" and booted:
                restored=True
                print("CH592F booted with one bond",flush=True)
            if line==ready and restored and fixture.mac_keyboard(name):
                print(line)
                print("PASS WCH-LinkE 3.3 V cycle, SC reconnect and macOS HID enumeration")
                return
        raise TimeoutError("could not verify boot, bond and reconnect after power toggle")


def check_link_run(probe,seconds,out=None):
    """Observe one uninterrupted ready connection, counting link PDUs, not keys."""
    import serial
    ready=fixture.ready_line("CH32fun Open")
    if out:
        out.mkdir(parents=True)
    start=last_sample=time.monotonic()
    until=start+seconds
    baseline=prev=None
    confirmed=False
    log=(out/"counters.csv").open("x",newline="") if out else nullcontext()
    with log as stream, serial.Serial(fixture.target(probe),115200,timeout=.4,exclusive=True) as uart:
        if stream:
            writer=csv.writer(stream)
            writer.writerow(["elapsed_ms",*hid_check.Counts._fields])
        uart.reset_input_buffer()
        while time.monotonic()<until:
            line=uart.read_until(b"\n",size=160).decode("ascii",errors="ignore").strip()
            stamp=time.monotonic()
            if stamp-last_sample>5:
                raise TimeoutError("Missing fresh UART status and notification counters")
            if line.startswith(("disconnected","started ","connected","open CH592F","advertising ",
                                "passkey requested","error ")):
                raise RuntimeError("link interrupted")
            if line.startswith("state "):
                if line!=ready:
                    raise RuntimeError("link no longer ready")
                confirmed=True
            if not confirmed or not line.startswith("notify "):
                continue
            confirmed=False
            now=hid_check.counts(line)
            if now is None:
                raise RuntimeError("invalid notification counters")
            if prev and any(x<y for x,y in zip(now,prev)):
                raise RuntimeError("link counters restarted")
            if prev and now.rx==prev.rx:
                raise RuntimeError("link counters stalled")
            if now.ack+now.cancelled>now.queued:
                raise RuntimeError("notification totals disagree")
            last_sample=stamp
            if stream:
                writer.writerow([round((stamp-start)*1000),*now])
                stream.flush()
            if not baseline:
                if not fixture.mac_keyboard("CH32fun Open"):
                    raise RuntimeError("no macOS keyboard")
                baseline=now
                print("Start",line,flush=True)
            elif (now[0:2]!=prev[0:2] or now[2]//2000!=prev[2]//2000):
                print(line,flush=True)
            prev=now
            delta=tuple(x-y for x,y in zip(now,baseline))
            if delta[2]>=10000:
                if not fixture.mac_keyboard("CH32fun Open"):
                    raise RuntimeError("lost macOS keyboard")
                print("PASS continuous SC connection. Deltas for queued, ack, rx, miss, crc, dup, late, cancelled",delta)
                return
    raise TimeoutError("fewer than 10,000 additional receives")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action",choices=["probes","build","flash","status","pair","verify-bond",
                                          "verify-identity","verify-power","check-link","check-key","selftest"])
    parser.add_argument("--taps",type=int,choices=range(1,11),metavar="1..10")
    parser.add_argument("--out",type=Path)
    parser.add_argument("--seconds",type=int)
    parser.add_argument("--probe",default=os.environ.get("WCH_LINK_SERIAL"),
                        help="WCH-LinkE serial number (or set WCH_LINK_SERIAL)")
    parser.add_argument("--require-bond",action="store_true",
                        help="when flashing an existing keyboard, refuse provisioning and check the boot bond count")
    a=parser.parse_args()
    if a.require_bond and a.action!="flash":
        parser.error("--require-bond applies only to flash")
    if a.action=="probes":
        for serial_number, port in fixture.links(fixture.ports()).items():
            print(serial_number, port)
        return
    if a.action!="build" and not a.probe:
        found=fixture.links(fixture.ports())
        if len(found)!=1 or a.action in ("flash","selftest","verify-power","verify-bond","verify-identity"):
            parser.error("select the keyboard with --probe SERIAL or WCH_LINK_SERIAL (list with 'probes')")
        a.probe=next(iter(found))
    if a.action=="check-key":
        taps=a.taps or 1
        try:
            return hid_check.run(fixture,a.probe,a.seconds or 30+10*taps,taps)
        except (RuntimeError,OSError,subprocess.CalledProcessError) as exc:
            parser.exit(1,f"Keyboard check stopped. {exc}\n")
    if a.taps is not None:
        parser.error("--taps applies only to check-key")
    if a.action=="check-link":
        return check_link_run(a.probe,a.seconds or 360,a.out)
    if a.action=="verify-identity":
        return verify_identity(a.probe)
    if a.action=="verify-power":
        return verify_power(a.probe,a.seconds or 60)
    if a.action=="pair":
        return fixture.pair(a.probe,a.seconds or 600,"CH32fun Open")
    if a.action=="verify-bond":
        return fixture.verify_bond(a.probe,a.seconds or 60,"CH32fun Open")
    if a.action=="status":
        import serial
        with serial.Serial(fixture.target(a.probe),115200,timeout=.3,exclusive=True) as uart:
            if not fixture.monitor(uart,a.seconds or 6):
                raise RuntimeError("no keyboard status")
        return
    if not a.out:
        parser.error("use a new --out directory")
    out=a.out.resolve()
    out.mkdir(parents=True)
    testing=a.action=="selftest"
    flags=["DEVICE_TEST=1" if testing else "DEVICE_TEST=0","TARGET_MCU=CH592"]
    flags.append("PREFIX="+os.environ.get("PREFIX","riscv-none-elf"))
    print(fixture.command(["make","build",*flags],HERE,out/"make.log").split("Used Size")[-1][-500:])
    image=(HERE/"ble_keyboard.bin").read_bytes()
    if len(image)>0x6e000 or b"open CH592F" not in image:
        raise ValueError("invalid or oversized image")
    if testing!=(b"open CH592F test" in image):
        raise ValueError("test build mismatch")
    check_link(out,image)
    (out/"image.bin").write_bytes(image)
    digest=hashlib.sha256(image).hexdigest()
    (out/"sha256").write_text(digest+"\n")
    if a.action=="flash" or testing:
        fixture.flash(a.probe,out,digest,lambda uart: boot(uart,testing,require_bond=a.require_bond))


if __name__=="__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
        raise SystemExit(str(exc)) from None
