"""Build and read back CH592F or CH572 keyboard firmware. Never store keys or entropy on disk."""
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


def check_link(out,image,board):
    """Check the actual linker inputs, including archives selected by the linker."""
    link_map=(HERE/"ble_keyboard.map").read_text()
    if re.search(r"vendor-sdk|lib(?:ch5\w*ble\w*|isp5\w*)\.a",link_map,re.IGNORECASE):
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
    footprint["chip"]=board.chip
    (out/"footprint.json").write_text(json.dumps(footprint,indent=2)+"\n")
    (out/"link.map").write_text(link_map)


def boot(uart,testing=False,allow_seed=True,require_bond=False,board=fixture.CH592):
    deadline=time.monotonic()+(100 if testing else 20)
    first=restored=False
    while time.monotonic()<deadline:
        line=fixture.read_line(uart)
        if line.startswith("open CH"):
            first=line==board.banner+(" test" if testing else "")
            restored=False
        if not first:
            continue
        if line.startswith(("error ","open ","advertising ","PASS ","started ")):
            print(line,flush=True)
        if line=="started bonds=1":
            restored=True
        if require_bond and line in ("started bonds=0","passkey requested"):
            raise RuntimeError("expected a saved keyboard bond")
        if line.startswith("error "):
            raise RuntimeError("device startup failed")
        if not testing and line=="open seed required":
            if not allow_seed or require_bond:
                raise RuntimeError("missing identity after reset")
            if uart.write(b"\xd8"+secrets.token_bytes(32))!=33:
                raise OSError("short provisioning write")
        if line==("open selftest passed" if testing else "advertising "+board.name):
            if require_bond and not restored:
                raise RuntimeError("missing bond confirmation before advertising")
            return
    raise TimeoutError("missing open device boot marker")


def verify_identity(probe,board):
    """Check that an unpaired device keeps its static AdvA across a real reset."""
    import check_advertising as air
    import serial
    port=fixture.target(probe)
    idle="state link=0 enc=0 auth=0 bonds=0 notify=0 ready=0 sc=0 store=1"+board.suffix
    payload=air.keyboard_payload(board.name)
    with serial.Serial(port,115200,timeout=.35,exclusive=True) as uart:
        uart.reset_input_buffer()
        if idle not in fixture.monitor(uart,4,board):
            raise RuntimeError("need an unpaired open keyboard")
        before=air.check(payload)
        with tempfile.TemporaryDirectory() as d:
            if fixture.target(probe)!=port:
                raise RuntimeError("probe changed")
            lines=fixture.monitor(uart,3,board)
            if not lines or lines[-1]!=idle:
                raise RuntimeError("board no longer idle")
            log=fixture.command([fixture.LINK,"--expect-chip",board.chip,"-C","linke","-l",probe,"-b"],
                              Path(d),"reset.log",15)
            fixture.detected(log,board)
        boot(uart,allow_seed=False,board=board)
        if idle not in fixture.monitor(uart,4,board) or before!=air.check(payload):
            raise RuntimeError("unpaired advertising identity changed")
        print("PASS same unpaired device address on all three channels across reset")


def verify_power(probe,seconds,board):
    """Toggle only the identified WCH-LinkE's 3.3 V output. No debugger reset."""
    import serial
    port=fixture.target(probe)
    name=board.name
    ready=board.ready
    with serial.Serial(port,115200,timeout=.35,exclusive=True) as uart:
        uart.reset_input_buffer()
        if ready not in fixture.monitor(uart,4,board) or not fixture.mac_keyboard(name):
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
            line=fixture.read_line(uart)
            if line.startswith("open CH"):
                booted=line==board.banner
                restored=False
            if line.startswith("error ") or line in ("passkey requested","started bonds=0","open seed required"):
                raise RuntimeError("no authenticated reconnect after power cycle")
            if line=="started bonds=1" and booted:
                restored=True
                print(f"{board.model} booted with one bond",flush=True)
            if line==ready and restored and fixture.mac_keyboard(name):
                print(line)
                print("PASS WCH-LinkE 3.3 V cycle, SC reconnect and macOS HID enumeration")
                return
        raise TimeoutError("could not verify boot, bond and reconnect after power toggle")


def check_link_run(probe,seconds,out=None,board=fixture.CH592):
    """Observe one uninterrupted ready connection, counting link PDUs, not keys."""
    import serial
    ready=board.ready
    if out:
        out.mkdir(parents=True)
    start=last_sample=time.monotonic()
    until=start+seconds
    baseline=prev=None
    window_fields="interval sca lead normal recovery peak arm skip timeout badcrc prep slip setup lost".split()
    window_re=re.compile("window "+" ".join(k+"=([0-9]+)" for k in window_fields))
    window=previous_window=None
    confirmed=False
    log=(out/"counters.csv").open("x",newline="") if out else nullcontext()
    with log as stream, serial.Serial(fixture.target(probe),115200,timeout=.4,exclusive=True) as uart:
        if stream:
            writer=csv.writer(stream)
            writer.writerow(["elapsed_ms",*hid_check.Counts._fields])
        uart.reset_input_buffer()
        while time.monotonic()<until:
            line=fixture.read_line(uart)
            stamp=time.monotonic()
            if stamp-last_sample>5:
                raise TimeoutError("Missing fresh UART status and notification counters")
            if line.startswith(("disconnected","started ","connected","open CH","advertising ",
                                "passkey requested","error ")):
                raise RuntimeError("link interrupted")
            if line.startswith("state "):
                if line!=ready:
                    raise RuntimeError("link no longer ready")
                window=None
                confirmed=True
            if confirmed and line.startswith("window "):
                match=window_re.fullmatch(line)
                if not match or window is not None:
                    raise RuntimeError("invalid receive window counters")
                window=dict(zip(window_fields,map(int,match.groups())))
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
            # Older keyboards do not emit the window line. Once seen, require
            # one consistent set of window counters per notification sample.
            if prev and (window is None)!=(previous_window is None):
                raise RuntimeError("receive window reporting changed")
            if window:
                if (window["normal"]+window["recovery"]!=now.rx+now.miss or
                    window["skip"]+window["timeout"]+now.crc>now.miss or window["badcrc"]>now.crc):
                    raise RuntimeError("receive window totals disagree")
                if previous_window and any(window[k]<previous_window[k] for k in window_fields[3:]):
                    raise RuntimeError("receive window counters restarted")
                if out:
                    with (out/"windows.csv").open("a",newline="") as detail:
                        rows=csv.writer(detail)
                        if not detail.tell():
                            rows.writerow(["elapsed_ms",*window_fields])
                        rows.writerow([round((stamp-start)*1000),*window.values()])
            previous_window=window
            last_sample=stamp
            if stream:
                writer.writerow([round((stamp-start)*1000),*now])
                stream.flush()
            if not baseline:
                if not fixture.mac_keyboard(board.name):
                    raise RuntimeError("no macOS keyboard")
                baseline=now
                print("Start",line,flush=True)
            elif (now[0:2]!=prev[0:2] or now[2]//2000!=prev[2]//2000):
                print(line,flush=True)
            prev=now
            delta=tuple(x-y for x,y in zip(now,baseline))
            if delta[2]>=10000:
                if not fixture.mac_keyboard(board.name):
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
    parser.add_argument("--chip",choices=fixture.BOARDS,default="CH592",
                        help="select the build, programmer and keyboard identity (default CH592)")
    parser.add_argument("--seconds",type=int)
    parser.add_argument("--probe",default=os.environ.get("WCH_LINK_SERIAL"),
                        help="WCH-LinkE serial number (or set WCH_LINK_SERIAL)")
    parser.add_argument("--require-bond",action="store_true",
                        help="when flashing an existing keyboard, refuse provisioning and check the boot bond count")
    a=parser.parse_args()
    board=fixture.BOARDS[a.chip]
    if a.require_bond and a.action!="flash":
        parser.error("--require-bond applies only to flash")
    if a.action=="probes":
        for serial_number, port in fixture.links(fixture.ports()).items():
            print(serial_number, port)
        return
    if a.action!="build" and not a.probe:
        parser.error("select the keyboard with --probe SERIAL or WCH_LINK_SERIAL (list with 'probes')")
    if a.action=="check-key":
        taps=a.taps or 1
        try:
            return hid_check.run(fixture,a.probe,a.seconds or 30+10*taps,taps,board)
        except (RuntimeError,OSError,subprocess.CalledProcessError) as exc:
            parser.exit(1,f"Keyboard check stopped. {exc}\n")
    if a.taps is not None:
        parser.error("--taps applies only to check-key")
    if a.action=="check-link":
        return check_link_run(a.probe,a.seconds or 360,a.out,board)
    if a.action=="verify-identity":
        return verify_identity(a.probe,board)
    if a.action=="verify-power":
        return verify_power(a.probe,a.seconds or 60,board)
    if a.action=="pair":
        return fixture.pair(a.probe,a.seconds or 600,board)
    if a.action=="verify-bond":
        return fixture.verify_bond(a.probe,a.seconds or 60,board)
    if a.action=="status":
        import serial
        with serial.Serial(fixture.target(a.probe),115200,timeout=.3,exclusive=True) as uart:
            if not fixture.monitor(uart,a.seconds or 6,board):
                raise RuntimeError("no keyboard status")
        return
    if not a.out:
        parser.error("use a new --out directory")
    out=a.out.resolve()
    out.mkdir(parents=True)
    testing=a.action=="selftest"
    flags=["DEVICE_TEST=1" if testing else "DEVICE_TEST=0","TARGET_MCU="+board.chip]
    flags.append("PREFIX="+os.environ.get("PREFIX","riscv-none-elf"))
    print(fixture.command(["make","build",*flags],HERE,out/"make.log").split("Used Size")[-1][-500:])
    image=(HERE/"ble_keyboard.bin").read_bytes()
    board.check_image(image,testing)
    check_link(out,image,board)
    (out/"image.bin").write_bytes(image)
    digest=hashlib.sha256(image).hexdigest()
    (out/"sha256").write_text(digest+"\n")
    if a.action=="flash" or testing:
        fixture.flash(a.probe,out,digest,
                      lambda uart: boot(uart,testing,require_bond=a.require_bond,board=board),
                      board,testing)


if __name__=="__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
        raise SystemExit(str(exc)) from None
