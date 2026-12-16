"""WCH-LinkE selection, application readback and local macOS pairing."""
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
from typing import NamedTuple

LINK = Path(__file__).resolve().parents[2] / "minichlink/minichlink"


class Board(NamedTuple):
    chip: str
    model: str
    name: str
    button: str
    storage: int
    sector: int
    suffix: str

    @property
    def banner(self):
        return "open "+self.model

    @property
    def ready(self):
        return "state link=1 enc=1 auth=1 bonds=1 notify=1 ready=1 sc=1 store=1"+self.suffix

    def check_image(self,image,testing):
        # minichlink preserves partial sectors by programming the padded range.
        end=(len(image)+self.sector-1)//self.sector*self.sector
        if not image or end>self.storage:
            raise ValueError("empty image or erase range overlaps identity sectors")
        if self.banner.encode() not in image or any(other.banner.encode() in image
                for other in BOARDS.values() if other!=self):
            raise ValueError("wrong chip in application image")
        if testing!=((self.banner+" test").encode() in image):
            raise ValueError("test build mismatch")
        if not testing and ("advertising "+self.name).encode() not in image:
            raise ValueError("wrong keyboard identity in application image")


CH592=Board("CH592","CH592F","CH32fun Open","PB22",0x6e000,256,"")
CH572=Board("CH572","CH572","CH32fun 572K","PA9",0x3a000,4096," chip=CH572")
CH570=Board("CH570","CH570D","CH32fun 570D","PA9",0x3a000,4096," chip=CH570")
BOARDS={board.chip:board for board in (CH592,CH572,CH570)}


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


def detected(output,board=CH592):
    names = re.findall(r"^Detected:? (\S+)\r?$", output, re.M)
    if names != [board.chip]:
        raise ValueError(f"expected a single {board.chip}, got {names}")
    return names[0]


def target(probe):
    found=links(ports())
    if probe not in found:
        raise RuntimeError(f"WCH-LinkE {probe} is absent")
    return found[probe]


def flash(probe,out,digest,startup,board=CH592,testing=False):
    port=target(probe)
    programmer=[LINK,"--expect-chip",board.chip,"-C","linke","-l",probe]
    info=command(programmer,out,"probe.log",15)
    detected(info,board)
    if re.findall(r"^Read protection: (\S+)\r?$",info,re.M)!=["disabled"]:
        raise ValueError("unexpected or protected target")
    if board in (CH570,CH572) and re.findall(r"^Flash operations: (\S+)\r?$",info,re.M)!=["allowed"]:
        raise ValueError(f"cannot verify {board.model} flash permission. Check target and minichlink build")
    image=(out/"image.bin").read_bytes()
    board.check_image(image,testing)
    if sha256(image).hexdigest()!=digest or target(probe)!=port:
        raise ValueError("image or target changed")
    import serial
    with serial.Serial(port,115200,timeout=.3,exclusive=True) as uart:
        uart.reset_input_buffer()
        log=command([*programmer,"-w","image.bin","flash","-r","readback.bin","flash",
                           str(len(image)),"-b"],out,"flash.log",120)
        detected(log,board)
        if ("Image written." not in log or
                image!=(out/"readback.bin").read_bytes()):
            raise ValueError("readback mismatch")
        print(f"{board.model} application readback verified",flush=True)
        return startup(uart)


def read_line(uart):
    # A timeout can split a status line, even between the CH592 fields and
    # the CH572 suffix. Only compare board identities on complete lines.
    data=uart.read_until(b"\n",size=224)
    if data and len(data)<224 and not data.endswith(b"\n"):
        data+=uart.read_until(b"\n",size=224-len(data))
    return data.decode("ascii",errors="replace").strip() if data.endswith(b"\n") else ""


def monitor(uart,seconds,board=CH592):
    until=time.monotonic()+seconds
    lines=[]
    while time.monotonic()<until:
        line=read_line(uart)
        if line.startswith("state ") and not re.search(r" store=[01]"+board.suffix+"$",line):
            raise RuntimeError("unexpected UART identity. Check --chip and --probe")
        if re.match(r"^(started |advertising |state link=|connected|disconnected|"
                    r"pair state=|passkey requested|entry |leds=|notify |hid |sleep |window |open stack margin bytes=|error )",line):
            if not lines or line!=lines[-1]:
                print(line,flush=True)
                lines.append(line)
    return lines


def mac_keyboard(name):
    # Query device descriptors only. Never monitor key events.
    output=subprocess.run(["/usr/bin/hidutil","list"],stdout=subprocess.PIPE,check=True,text=True).stdout
    for line in output.splitlines():
        if name not in line:
            continue
        fields=line.split()
        if len(fields)>=7 and fields[3:5]==["1","6"] and "Bluetooth" in line:
            return True
    return False


def check_filter(line,board):
    """Check the applied and cached trim. RF39 can change after the gate closes."""
    match=re.fullmatch(r"open filter rf20=([0-9a-fA-F]+) rf39=([0-9a-fA-F]+) cached=(\d+)",line)
    if not match:
        raise RuntimeError("invalid RF20 startup report")
    rf20=int(match[1],16)
    if (rf20>0xffffffff or not (rf20 & (1<<16)) or (rf20 & 31)!=int(match[3])
            or (board in (CH570,CH572) and ((rf20>>8)&7)!=3)):
        raise RuntimeError("inconsistent RF20 selection")
    return True


def verify_bond(probe,seconds,board=CH592,rf20=False):
    """Reset only an already paired board. Never erase bonds or auto-pair."""
    import serial
    port=target(probe)
    with serial.Serial(port,115200,timeout=.25,exclusive=True) as uart:
        uart.reset_input_buffer()
        if board.ready not in monitor(uart,4,board) or not mac_keyboard(board.name):
            raise RuntimeError("need a subscribed authenticated macOS keyboard before resetting")
        with tempfile.TemporaryDirectory() as folder:
            if target(probe)!=port:
                raise RuntimeError("probe inventory changed")
            log=command([LINK,"--expect-chip",board.chip,"-C","linke","-l",probe,"-b"],
                              Path(folder),"reset.log",15)
            detected(log,board)
        until=time.monotonic()+seconds
        booted=restored=filtered=False
        while time.monotonic()<until:
            line=read_line(uart)
            if line.startswith("open CH"):
                booted=line==board.banner
                restored=filtered=False
            if booted and line.startswith("open filter "):
                filtered=check_filter(line,board)
                print(line,flush=True)
            if booted and line=="started bonds=1":
                print("Bond restored at boot",flush=True)
                restored=True
            if line in ("passkey requested","started bonds=0") or line.startswith("error "):
                raise RuntimeError("bond did not survive reset or new pairing required")
            if restored and line==board.ready and mac_keyboard(board.name):
                if rf20 and not filtered:
                    raise RuntimeError("missing RF20 after reset")
                print("PASS after reset: encrypted, authenticated, subscribed and enumerated by macOS")
                return
        raise TimeoutError("did not verify a bonded keyboard reconnect before timeout")


def pair(probe,seconds,board=CH592):
    """Local macOS user interaction only. Never send digits to a log or command line."""
    import serial
    if sys.platform!="darwin":
        raise RuntimeError("the pairing dialog requires macOS")
    name=board.name
    port=target(probe)
    with serial.Serial(port,115200,timeout=.25,write_timeout=1,exclusive=True) as uart:
        uart.reset_input_buffer()
        lines=monitor(uart,3,board)
        if not any(line.startswith("state link=") and line.endswith("store=1"+board.suffix) and
                   " sc=" in line for line in lines):
            raise RuntimeError("no keyboard heartbeat or storage unavailable")
        if board.ready in lines and mac_keyboard(name):
            print("Keyboard already connected, subscribed and enumerated by macOS")
            return
        subprocess.run(["/usr/bin/open","x-apple.systempreferences:com.apple.BluetoothSettings"],check=True)
        print(f"Choose Connect next to {name} in Bluetooth settings.",flush=True)
        until=time.monotonic()+seconds
        last=""
        while time.monotonic()<until:
            line=read_line(uart)
            if line=="passkey requested":
                print(f"Waiting for local entry in the {name} dialog.",flush=True)
                # A hidden native field avoids storing the passkey in shell history,
                # terminal scrollback, command arguments, run files or diagnostics.
                dialog=f'''set reply to display dialog "If you just selected Connect for {name}, enter the six digits shown by Bluetooth settings. This sends the digits to the {board.model} over its local wired UART. Otherwise cancel." default answer "" with hidden answer with title "{name}" buttons {{"Cancel", "Pair"}} default button "Pair" cancel button "Cancel" giving up after 22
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
                if line==board.ready and mac_keyboard(name):
                    print(f"Authenticated, bonded and enumerated by macOS. Try {board.button} in a blank document.")
                    return
        raise TimeoutError("keyboard not yet ready. Run Pair.command to retry.")
