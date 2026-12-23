"""WCH-LinkE selection, application readback and local macOS pairing."""
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

LINK = Path(__file__).resolve().parents[2] / "minichlink/minichlink"


def command(argv, directory, name, timeout=90):
    with (directory / name).open("ab") as log:
        log.write((" ".join(map(str, argv)) + "\n").encode())
        try:
            result = subprocess.run(argv, cwd=directory, stdin=subprocess.DEVNULL,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
        except subprocess.TimeoutExpired as exc:
            log.write(exc.stdout or b"")
            raise RuntimeError(f"timeout, see {directory / name}") from exc
        log.write(result.stdout)
    if result.returncode:
        raise RuntimeError(f"{argv[0]} failed ({result.returncode}), see {directory / name}")
    return result.stdout.decode(errors="replace")


def ports():
    from serial.tools.list_ports import comports
    return sorted(comports(), key=lambda p: p.device)


def links(inventory):
    found = {}
    for port in inventory:
        if (port.vid, port.pid) != (0x1a86, 0x8010):
            continue
        sn = port.serial_number
        if not sn or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,254}", sn) or sn in found:
            raise ValueError("missing, invalid or duplicate WCH-LinkE serial number")
        found[sn] = port.device
    if len(set(found.values())) != len(found):
        raise ValueError("duplicate WCH-LinkE UART")
    return found


def detected(output):
    names = re.findall(r"^Detected:? (\S+)\r?$", output, re.M)
    if len(names) != 1 or names[0] != "CH592":
        raise ValueError(f"expected a single CH592, got {names}")
    return names[0]


def target(probe):
    found=links(ports())
    if probe not in found:
        raise RuntimeError(f"CH592F WCH-LinkE {probe} is absent")
    return found[probe]


def flash(probe,out,digest,startup):
    port=target(probe)
    programmer=[LINK,"--expect-chip","CH592","-C","linke","-l",probe]
    info=command(programmer,out,"probe.log",15)
    detected(info)
    if "Read protection: disabled" not in info:
        raise ValueError("unexpected or protected target")
    image=(out/"image.bin").read_bytes()
    if not image or sha256(image).hexdigest()!=digest or target(probe)!=port:
        raise ValueError("image or target changed")
    import serial
    with serial.Serial(port,115200,timeout=.3,exclusive=True) as uart:
        uart.reset_input_buffer()
        log=command([*programmer,"-w","image.bin","flash","-r","readback.bin","flash",
                           str(len(image)),"-b"],out,"flash.log",120)
        detected(log)
        if ("Image written." not in log or
                image!=(out/"readback.bin").read_bytes()):
            raise ValueError("readback mismatch")
        print("CH592F application readback verified",flush=True)
        return startup(uart)


def monitor(uart,seconds):
    until=time.monotonic()+seconds
    lines=[]
    while time.monotonic()<until:
        line=uart.read_until(b"\n",size=160).decode("ascii",errors="ignore").strip()
        if re.match(r"^(started |advertising |state link=|connected|disconnected|"
                    r"pair state=|passkey requested|entry |leds=|notify |hid |error )",line):
            if not lines or line!=lines[-1]:
                print(line,flush=True)
                lines.append(line)
    return lines


def ready_line(name):
    if name != "CH32fun Open":
        raise ValueError("unknown keyboard")
    return "state link=1 enc=1 auth=1 bonds=1 notify=1 ready=1 sc=1 store=1"


def mac_keyboard(name="CH32fun Open"):
    # Query device descriptors only. Never monitor key events.
    output=subprocess.run(["/usr/bin/hidutil","list"],stdout=subprocess.PIPE,check=True,text=True).stdout
    for line in output.splitlines():
        if name not in line:
            continue
        fields=line.split()
        if len(fields)>=7 and fields[3:5]==["1","6"] and "Bluetooth" in line:
            return True
    return False


def verify_bond(probe,seconds,name="CH32fun Open"):
    """Reset only an already paired board. Never erase bonds or auto-pair."""
    import serial
    port=target(probe)
    with serial.Serial(port,115200,timeout=.25,exclusive=True) as uart:
        uart.reset_input_buffer()
        if ready_line(name) not in monitor(uart,4) or not mac_keyboard(name):
            raise RuntimeError("need a subscribed authenticated macOS keyboard before resetting")
        with tempfile.TemporaryDirectory() as folder:
            if target(probe)!=port:
                raise RuntimeError("probe inventory changed")
            log=command([LINK,"--expect-chip","CH592","-C","linke","-l",probe,"-b"],
                              Path(folder),"reset.log",15)
            detected(log)
        until=time.monotonic()+seconds
        restored=False
        while time.monotonic()<until:
            line=uart.read_until(b"\n",size=160).decode("ascii",errors="ignore").strip()
            if line=="started bonds=1":
                print("Bond restored at boot",flush=True)
                restored=True
            if line in ("passkey requested","started bonds=0") or line.startswith("error "):
                raise RuntimeError("bond did not survive reset or new pairing required")
            if restored and line==ready_line(name) and mac_keyboard(name):
                print("PASS after reset: encrypted, authenticated, subscribed and enumerated by macOS")
                return
        raise TimeoutError("did not verify a bonded keyboard reconnect before timeout")


def pair(probe,seconds,name="CH32fun Open"):
    """Local macOS user interaction only. Never send digits to a log or command line."""
    import serial
    if sys.platform!="darwin":
        raise RuntimeError("the pairing dialog requires macOS")
    port=target(probe)
    with serial.Serial(port,115200,timeout=.25,write_timeout=1,exclusive=True) as uart:
        uart.reset_input_buffer()
        lines=monitor(uart,3)
        if not any(line.startswith("state link=") and line.endswith("store=1") and
                   " sc=" in line for line in lines):
            raise RuntimeError("no keyboard heartbeat or storage unavailable")
        if ready_line(name) in lines and mac_keyboard(name):
            print("Keyboard already connected, subscribed and enumerated by macOS")
            return
        subprocess.run(["/usr/bin/open","x-apple.systempreferences:com.apple.BluetoothSettings"],check=True)
        print(f"Choose Connect next to {name} in Bluetooth settings.",flush=True)
        until=time.monotonic()+seconds
        last=""
        while time.monotonic()<until:
            line=uart.read_until(b"\n",size=160).decode("ascii",errors="ignore").strip()
            if line=="passkey requested":
                print(f"Waiting for local entry in the {name} dialog.",flush=True)
                # A hidden native field avoids storing the passkey in shell history,
                # terminal scrollback, command arguments, run files or diagnostics.
                dialog='''set reply to display dialog "If you just selected Connect for CH32fun Open, enter the six digits shown by Bluetooth settings. This sends the digits to the CH592F over its local wired UART. Otherwise cancel." default answer "" with hidden answer with title "CH32fun Open" buttons {"Cancel", "Pair"} default button "Pair" cancel button "Cancel" giving up after 22
if gave up of reply then return ""
return text returned of reply'''
                result=subprocess.run(["/usr/bin/osascript","-e",dialog],capture_output=True,timeout=24)
                if result.returncode==0 and re.fullmatch(rb"[0-9]{6}\n",result.stdout):
                    uart.write(result.stdout)
                else:
                    uart.write(b"\n")
                    print("Entry cancelled, expired or invalid. Retry in Bluetooth settings.",flush=True)
                del result
            elif line.startswith(("state link=","connected","disconnected","entry ",
                                  "pair state=","notify ","hid ","error ")):
                if line!=last:
                    print(line,flush=True)
                    last=line
                if line==ready_line(name) and mac_keyboard(name):
                    print("Authenticated, bonded and enumerated by macOS. Try PB22 in a blank document.")
                    return
        raise TimeoutError("keyboard not yet ready. Run Pair.command to retry.")
