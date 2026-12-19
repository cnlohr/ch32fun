"""Simulate the window protocol and periodic UART reports without HID or USB."""
import csv
import os
from pathlib import Path
import pty
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import Mock,patch

import hid_check
from run import boot,check_link_run,fixture

READY=fixture.ready_line(hid_check.NAME)


def status(queued,ack,rx,cancelled=None):
    line=f"notify queued={queued} ack={ack} rx={rx} miss=0 crc=0 dup=2 late=0"
    return line if cancelled is None else line+f" cancelled={cancelled}"


class ProbeSelection(unittest.TestCase):
    @staticmethod
    def port(serial="probe1",device="/dev/test1"):
        return Mock(vid=0x1a86,pid=0x8010,serial_number=serial,device=device)

    def test_ambiguous_probes(self):
        first=self.port()
        self.assertEqual(fixture.links([first]),{"probe1":"/dev/test1"})
        for extra in (self.port(device="/dev/test2"),self.port(serial="probe2"),
                      self.port(serial=""),self.port(serial="bad serial")):
            with self.assertRaises(ValueError):
                fixture.links([first,extra])

    def test_selection_before_hardware_changes(self):
        from run import main
        for action in ("flash","selftest","verify-power","verify-bond","verify-identity"):
            with self.subTest(action=action),patch.dict(os.environ,WCH_LINK_SERIAL=""), \
                 patch.object(sys,"argv",["run.py",action]),patch("sys.stderr"), \
                 patch.object(fixture,"ports",return_value=[self.port()]), \
                 patch.object(fixture,"command") as command,self.assertRaises(SystemExit) as error:
                main()
            self.assertEqual(error.exception.code,2)
            command.assert_not_called()

    def test_stop_before_programming(self):
        for info in ("Detected: CH572\nRead protection: disabled",
                     "Detected: CH592\nRead protection: enabled",
                     "Detected: CH592\nDetected: CH592\nRead protection: disabled"):
            with patch.object(fixture,"ports",return_value=[self.port()]), \
                 patch.object(fixture,"command",return_value=info) as command, \
                 self.assertRaises(ValueError):
                fixture.flash("probe1",Path("."),"unused",Mock())
            self.assertEqual(command.call_count,1)
            self.assertEqual(command.call_args.args[0][1:],["--expect-chip","CH592","-C","linke","-l","probe1"])


class BondedBoot(unittest.TestCase):
    def test_preserve(self):
        uart=Mock()
        uart.read_until.side_effect=[b"open CH592F\n",b"started bonds=1\n",b"advertising CH32fun Open\n"]
        with patch("builtins.print"):
            boot(uart,require_bond=True)
        uart.write.assert_not_called()

    def test_reject_missing_identity_or_bond(self):
        for line in [b"open seed required",b"started bonds=0",b"passkey requested",b"advertising CH32fun Open"]:
            uart=Mock()
            uart.read_until.side_effect=[b"started bonds=1\n",b"open CH592F\n",line+b"\n"]
            with patch("builtins.print"),self.assertRaises(RuntimeError):
                boot(uart,require_bond=True)
            uart.write.assert_not_called()


class Continuity(unittest.TestCase):
    def observe(self,lines,out=None,stamps=None,enumerated=(True,True)):
        with patch("serial.Serial") as port, patch.object(fixture,"target",return_value="test"), \
             patch.object(fixture,"mac_keyboard",side_effect=enumerated), \
             patch("run.time.monotonic",side_effect=stamps or [0]*(2*len(lines)+1)), \
             patch("builtins.print"):
            uart=port.return_value.__enter__.return_value
            uart.read_until.side_effect=[(line+"\n").encode() for line in lines]
            check_link_run("test",30,out)
            uart.write.assert_not_called()

    def test_numeric_samples_and_delta(self):
        with tempfile.TemporaryDirectory() as tmp:
            out=Path(tmp)/"link"
            # A partial initial status and an unrelated line must not enter the log.
            self.observe([status(0,0,20),READY,"pair state=8",status(0,0,10000),
                          READY,status(2,2,19999,0),READY,status(2,2,20000,0)],out)
            with (out/"counters.csv").open(newline="") as fp:
                rows=list(csv.DictReader(fp))
            self.assertEqual(list(rows[0]),["elapsed_ms",*hid_check.Counts._fields])
            self.assertEqual([row["rx"] for row in rows],["10000","19999","20000"])
            self.assertTrue(all(v.isdigit() for row in rows for v in row.values()))

    def test_discontinuity(self):
        start=[READY,status(1,1,400)]
        for last,reason in [("open CH592F","interrupted"),(READY.replace("store=1","store=0"),"ready"),
                            ("notify queued=2","invalid"),(status(1,1,400),"stalled"),
                            (status(1,1,399),"restarted"),(status(2,2,10400,1),"disagree")]:
            with self.subTest(last=last),self.assertRaisesRegex(RuntimeError,reason):
                self.observe(start+[READY,last])
        with self.assertRaisesRegex(RuntimeError,"lost macOS keyboard"):
            self.observe(start+[READY,status(1,1,10400)],enumerated=(True,False))

    def test_silent_gap(self):
        with self.assertRaisesRegex(TimeoutError,"Missing fresh UART"):
            self.observe([READY,status(0,0,20),READY,status(0,0,10020)],stamps=[0,0,1,1,1,1,2,6,6.1])


class Check(unittest.TestCase):
    def setUp(self):
        self.check=hid_check.TapCheck(READY,1)
        self.check.window("START")
        self.rx=10

    def sample(self,q,a,cancelled=None):
        self.rx+=40
        t=time.monotonic()
        self.check.uart(READY,t)
        return self.check.uart(status(q,a,self.rx,cancelled),t)

    def test_current_firmware(self):
        self.assertEqual(self.sample(6,6),"TAP")
        self.check.window("DOWN")
        self.assertIsNone(self.sample(7,6))
        self.check.window("UP")
        self.assertIsNone(self.sample(8,7))
        self.assertIsNone(self.sample(8,8))
        self.assertEqual(self.sample(8,8),"PASS")

    def test_multiple_taps_after_cancellation(self):
        self.check.taps=3
        self.assertEqual(self.sample(3,2,1),"TAP")
        for i in range(3):
            self.check.window("DOWN")
            self.check.window("UP")
            self.assertIsNone(self.sample(5+2*i,4+2*i,1))
            self.assertEqual(self.sample(5+2*i,4+2*i,1),"TAP" if i<2 else "PASS")

    def test_disconnect_or_wrong_firmware(self):
        self.sample(0,0)
        for line in ("disconnected reason=1","passkey requested","open CH592F","started bonds=1",
                     READY.replace("ready=1","ready=0"),READY.replace(" sc=1","")):
            with self.assertRaises(RuntimeError):
                self.check.uart(line,0)

    def test_outstanding_report(self):
        with self.assertRaises(RuntimeError):
            self.sample(1,0)

    def test_counter_reset(self):
        self.sample(4,4)
        with self.assertRaises(RuntimeError):
            self.sample(0,0)

    def test_duplicate_or_unexpected_input(self):
        self.sample(0,0)
        self.check.window("DOWN")
        for event in ("DOWN","CANCEL","START","unknown"):
            with self.assertRaises(RuntimeError):
                self.check.window(event)
        self.check.window("UP")
        self.sample(2,2)
        with self.assertRaises(RuntimeError):
            self.sample(3,2)

    def test_cancelled_release(self):
        self.sample(0,0,0)
        self.check.window("DOWN")
        self.check.window("UP")
        with self.assertRaises(RuntimeError):
            self.sample(2,1,1)

    def test_missing_up(self):
        self.sample(0,0)
        self.check.window("DOWN")
        self.sample(2,2)
        t=time.monotonic()
        with self.assertRaisesRegex(TimeoutError,"no key up"):
            self.check.check_time(t,t,t)

    def test_uart_only(self):
        self.sample(0,0)
        self.assertIsNone(self.sample(2,2))
        t=time.monotonic()
        with self.assertRaisesRegex(TimeoutError,"without a matching Mac tap"):
            self.check.check_time(t,t,t)

    def test_window_only(self):
        self.sample(0,0)
        self.check.window("DOWN")
        self.check.window("UP")
        self.assertIsNone(self.sample(0,0))
        t=time.monotonic()
        with self.assertRaisesRegex(TimeoutError,"did not confirm"):
            self.check.check_time(t,t,t)

    def test_unpaired_counters(self):
        self.assertIsNone(self.check.uart(status(0,0,80),1))
        with self.assertRaisesRegex(TimeoutError,"Missing fresh UART"):
            self.check.check_time(7,1,100)

    def test_event_loop(self):
        # A pipe stands in for the foreground view. The real pyserial path
        # receives fragmented lines on a pseudo-terminal. No USB enumeration.
        master,slave=pty.openpty()
        self.addCleanup(os.close,master)
        self.addCleanup(os.close,slave)
        proc=subprocess.Popen([sys.executable,"-u","-c", """
print('START')
assert input()=='TAP 1 1'
print('DOWN')
print('UP')
assert input()=='FINISH'
print('DONE')
"""],stdin=subprocess.PIPE,stdout=subprocess.PIPE,bufsize=0)
        self.addCleanup(proc.kill)
        stop=threading.Event()
        def report():
            for i in range(30):
                if stop.wait(.06):
                    break
                q=0 if i<5 else 2
                os.write(master,(READY+"\r\nnotify ").encode())
                os.write(master,(status(q,q,i*50+1)[7:]+"\r\n").encode())
        feed=threading.Thread(target=report)
        with patch.object(fixture,"target",return_value=os.ttyname(slave)), \
             patch.object(fixture,"mac_keyboard",return_value=True), \
             patch.object(subprocess,"run"), patch.object(subprocess,"Popen",return_value=proc):
            feed.start()
            try:
                with patch("builtins.print") as output:
                    hid_check.run(fixture,"test",4,1)
                    self.assertEqual(output.call_count,3)
                    output.assert_called_with("PASS 1 Mac down/up pairs and 2 acknowledged HID reports")
                self.assertEqual(proc.returncode,0)
            finally:
                stop.set()
                feed.join()


if __name__=="__main__":
    unittest.main()
