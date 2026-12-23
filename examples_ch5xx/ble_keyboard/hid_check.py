"""Correlate a foreground Mac test window with the open keyboard's UART.

Only the physical switch can originate a report. The window exports
fixed test outcomes. No character data, global HID taps or UART writes.
"""
import re
import selectors
import subprocess
import sys
import time
from pathlib import Path
from typing import NamedTuple

HERE=Path(__file__).resolve().parent
COUNTERS=re.compile(r"notify queued=(\d+) ack=(\d+) rx=(\d+) miss=(\d+) crc=(\d+) "
                    r"dup=(\d+) late=(\d+)(?: cancelled=(\d+))?")


class Counts(NamedTuple):
    queued: int
    ack: int
    rx: int
    miss: int
    crc: int
    dup: int
    late: int
    cancelled: int


def counts(line):
    match=COUNTERS.fullmatch(line)
    return Counts(*map(int,match.groups("0"))) if match else None


class TapCheck:
    def __init__(self,ready,taps):
        self.ready=ready
        self.taps=taps
        self.completed=0
        self.phase="waiting"
        self.confirmed=False
        self.previous=self.baseline=None
        self.last_sample=None
        self.edge=None

    def window(self,event):
        if event=="START" and self.phase=="waiting":
            self.phase="baseline"
            self.confirmed=False
        elif event=="DOWN" and self.phase=="tap":
            self.phase="down"
            if self.edge is None:
                self.edge=time.monotonic()
        elif event=="UP" and self.phase=="down":
            self.phase="released"
        else:
            raise RuntimeError("Window lost focus, closed or received unexpected input")

    def uart(self,line,now):
        if line.startswith(("started ","open CH","connected","disconnected","advertising ",
                            "passkey requested","error ")):
            raise RuntimeError("Keyboard restarted or link changed")
        if line.startswith("state "):
            if line!=self.ready:
                raise RuntimeError("Open keyboard is no longer ready and subscribed")
            self.confirmed=True
            return
        if not line.startswith("notify ") or not self.confirmed:
            return
        self.confirmed=False
        current=counts(line)
        if current is None or current.ack+current.cancelled>current.queued:
            raise RuntimeError("Inconsistent keyboard counters")
        if self.previous is not None and (current.rx<=self.previous.rx or
                any(a<b for a,b in zip(current,self.previous))):
            raise RuntimeError("Link stopped advancing or counters restarted")
        self.previous=current
        self.last_sample=now
        if self.phase=="waiting":
            return
        if self.phase=="baseline":
            if current.queued!=current.ack+current.cancelled:
                raise RuntimeError("Outstanding input at start. Release the switch and retry")
            self.baseline=current
            self.phase="tap"
            return "TAP"
        queued=current.queued-self.baseline.queued
        ack=current.ack-self.baseline.ack
        if queued>2 or current.cancelled!=self.baseline.cancelled:
            raise RuntimeError("Extra or cancelled HID reports during a single tap")
        if queued and self.edge is None:
            self.edge=now
        # The 1.5 s status sample may land between press, release and ACK.
        if self.phase=="released" and queued==ack==2:
            self.phase="settling"
            self.edge=None
        elif self.phase=="settling":
            self.completed+=1
            if self.completed==self.taps:
                self.phase="passed"
                return "PASS"
            self.phase="tap"
            self.baseline=current
            return "TAP"

    def check_time(self,now,start,deadline):
        if now-(self.last_sample if self.last_sample is not None else start)>5:
            raise TimeoutError("Missing fresh UART status and notification counters")
        if now>=deadline or (self.edge is not None and now-self.edge>5):
            if self.phase=="down":
                raise TimeoutError("Mac received key down but no key up")
            if self.phase=="released":
                raise TimeoutError("Mac saw the tap but the board did not confirm both reports")
            if self.baseline and self.previous.ack>self.baseline.ack:
                raise TimeoutError("Board saw acknowledgements without a matching Mac tap")
            if self.phase=="waiting":
                raise TimeoutError("The test window did not receive Start")
            raise TimeoutError(f"Completed {self.completed} of {self.taps} taps")


def run(fixture,probe,seconds,taps,board):
    import serial
    subprocess.run(["make","key-window"],cwd=HERE,check=True)
    if not fixture.mac_keyboard(board.name):
        raise RuntimeError(f"{board.name} is not an enumerated Mac keyboard")
    port=fixture.target(probe)
    check=TapCheck(board.ready,taps)
    with serial.Serial(port,115200,timeout=0,exclusive=True) as uart, selectors.SelectSelector() as events:
        uart.reset_input_buffer()
        view=subprocess.Popen([HERE/"runs/key-window",board.model,board.name,board.button],stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE,bufsize=0)
        try:
            events.register(uart,selectors.EVENT_READ,"uart")
            events.register(view.stdout,selectors.EVENT_READ,"window")
            buffers={"uart":b"","window":b""}
            start=time.monotonic()
            while True:
                check.check_time(time.monotonic(),start,start+seconds)
                for key,_ in events.select(.2):
                    data=key.fileobj.read(512)
                    if not data:
                        raise RuntimeError("Keyboard UART or check window closed")
                    lines=(buffers[key.data]+data).split(b"\n")
                    buffers[key.data]=lines.pop()
                    if len(buffers[key.data])>256:
                        raise RuntimeError("Unexpected test message length")
                    for raw in lines:
                        line=raw.rstrip(b"\r").decode("ascii",errors="replace")
                        if key.data=="window":
                            if line=="DONE" and check.phase=="passed":
                                print(f"PASS {taps} Mac down/up pairs and {2*taps} acknowledged HID reports")
                                return
                            check.window(line)
                            if line=="START":
                                print("Window ready. Checking the UART baseline.",file=sys.stderr,flush=True)
                            continue
                        action=check.uart(line,time.monotonic())
                        if action=="TAP":
                            print(f"Waiting for {board.button} tap {check.completed+1} of {taps}",file=sys.stderr,flush=True)
                            view.stdin.write(f"TAP {check.completed+1} {taps}\n".encode())
                        elif action=="PASS":
                            if fixture.target(probe)!=port or not fixture.mac_keyboard(board.name):
                                raise RuntimeError("Lost test board or keyboard")
                            view.stdin.write(b"FINISH\n")
        finally:
            view.stdin.close()
            try:
                view.wait(timeout=2)
            except subprocess.TimeoutExpired:
                view.kill()
                view.wait()
            view.stdout.close()
