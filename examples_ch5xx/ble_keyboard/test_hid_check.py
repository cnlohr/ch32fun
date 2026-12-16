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

READY=fixture.CH592.ready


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
        for action in ("flash","selftest","wake-test","verify-power","verify-bond","verify-identity","pair","status","check-link","check-key"):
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

    def test_ch570_is_separate_from_ch572(self):
        board=fixture.CH570
        image=b"open CH570D\nadvertising CH32fun 570D\n"
        board.check_image(image,False)
        with self.assertRaises(ValueError):
            fixture.CH572.check_image(image,False)
        with self.assertRaises(ValueError):
            board.check_image(image.ljust(0x3a001,b"0"),False)
        for chip,perm in (("CH572","allowed"),("CH570","prohibited"),("CH570","unknown")):
            info=f"Detected {chip}\nRead protection: disabled\nFlash operations: {perm}\n"
            with patch.object(fixture,"ports",return_value=[self.port()]), \
                 patch.object(fixture,"command",return_value=info) as command,self.assertRaises(ValueError):
                fixture.flash("probe1",Path("."),"unused",Mock(),board)
            self.assertEqual(command.call_count,1)
            self.assertEqual(command.call_args.args[0][2],"CH570")

    def test_ch572_protection_and_target(self):
        info="Detected CH572\nRead protection: disabled\n"
        for text in (info,info+"Flash operations: prohibited",info.replace("CH572","CH592")+"Flash operations: allowed",
                     info+"Flash operations: allowed\nFlash operations: prohibited"):
            with patch.object(fixture,"ports",return_value=[self.port()]), \
                 patch.object(fixture,"command",return_value=text) as command, self.assertRaises(ValueError):
                fixture.flash("probe1",Path("."),"unused",Mock(),fixture.CH572)
            self.assertEqual(command.call_count,1)
            self.assertEqual(command.call_args.args[0][1:],["--expect-chip","CH572","-C","linke","-l","probe1"])

    def test_image_ranges(self):
        for board,other in ((fixture.CH572,fixture.CH592),(fixture.CH592,fixture.CH572)):
            data=(board.banner+"\nadvertising "+board.name+"\n").encode()
            board.check_image(data.ljust(board.storage,b"\0"),False)
            board.check_image((board.banner+" test\n").encode(),True)
            for image in (b"",data.ljust(board.storage+1,b"\0"),
                          data+other.banner.encode(),data.replace(board.name.encode(),other.name.encode())):
                with self.assertRaises(ValueError):
                    board.check_image(image,False)
            with self.assertRaises(ValueError):
                board.check_image(data,True)
            with self.assertRaises(ValueError):
                other.check_image(data,False)

    def test_ch572_flash_and_readback(self):
        data=b"open CH572\nadvertising CH32fun 572K\n"
        info="Detected CH572\nRead protection: disabled\nFlash operations: allowed\n"
        with tempfile.TemporaryDirectory() as tmp, patch("serial.Serial") as port, \
             patch.object(fixture,"ports",return_value=[self.port()]), patch("builtins.print"):
            out=Path(tmp)
            (out/"image.bin").write_bytes(data)
            def check(readback):
                (out/"readback.bin").write_bytes(readback)
                with patch.object(fixture,"command",side_effect=[info,info+"Image written."]) as command:
                    startup=Mock()
                    fixture.flash("probe1",out,fixture.sha256(data).hexdigest(),startup,fixture.CH572)
                    startup.assert_called_once_with(port.return_value.__enter__.return_value)
                    self.assertEqual(command.call_args.args[0][1:],["--expect-chip","CH572","-C","linke",
                                     "-l","probe1","-w","image.bin","flash","-r","readback.bin",
                                     "flash",str(len(data)),"-b"])
            check(data)
            with self.assertRaisesRegex(ValueError,"readback mismatch"):
                check(b"wrong")

    def test_uart_identity(self):
        uart=Mock()
        for board,other in ((fixture.CH572,fixture.CH592),(fixture.CH592,fixture.CH572)):
            uart.read_until.side_effect=[(other.ready+"\n").encode()]
            with self.assertRaisesRegex(RuntimeError,"UART identity"):
                fixture.monitor(uart,1,board)
        messages=[fixture.CH572.ready,"sleep wfi=42","window interval=12","open stack margin bytes=128"]
        uart.read_until.side_effect=[(line+"\n").encode() for line in messages]
        with patch("fixture.time.monotonic",side_effect=[0]*(1+len(messages))+[1]),patch("builtins.print"):
            self.assertEqual(fixture.monitor(uart,1,fixture.CH572),messages)
        uart.write.assert_not_called()


class BondedBoot(unittest.TestCase):
    def test_software_backend_startup(self):
        b=fixture.CH570
        for lines,valid in (([b.banner,"open software AES CCM ok"],True),
                            ([b.banner,"open AES CCM ok"],False),
                            ([b.banner,"open software AES CCM ok",b.banner],False)):
            uart=Mock()
            uart.read_until.side_effect=[(s+"\n").encode() for s in lines+["advertising "+b.name]]
            with patch("builtins.print"):
                if valid:
                    boot(uart,board=b)
                else:
                    with self.assertRaisesRegex(RuntimeError,"software AES"):
                        boot(uart,board=b)
            uart.write.assert_not_called()

    def test_previous_boot_cannot_confirm_filter(self):
        for b,trim in ((fixture.CH572,"rf20=17313 rf39=16 cached=19"),
                       (fixture.CH592,"rf20=17010 rf39=10 cached=16")):
            uart=Mock()
            prefix=[b.banner,"started bonds=1"]
            end=["advertising "+b.name]
            lines=prefix+end+prefix+["open filter "+trim]+end
            uart.read_until.side_effect=[(s+"\n").encode() for s in lines]
            with patch("builtins.print"):
                boot(uart,require_bond=True,board=b,rf20=True)
            self.assertEqual(uart.read_until.call_count,len(lines))
            uart.write.assert_not_called()

    def test_filter_report(self):
        for trim in ("rf20=17313 rf39=13 cached=18","rf20=7313 rf39=13 cached=19",
                     "rf20=17013 rf39=13 cached=19","rf20=17313 rf39=16"):
            with self.subTest(trim=trim),self.assertRaises(RuntimeError):
                fixture.check_filter("open filter "+trim,fixture.CH572)
        self.assertTrue(fixture.check_filter("open filter rf20=1700c rf39=10c cached=12",fixture.CH592))

    def test_wake_banner(self):
        for board in fixture.BOARDS.values():
            uart=Mock()
            uart.read_until.side_effect=[(s+"\n").encode() for s in
                [board.banner+" test","open selftest passed",board.banner+" test probe2",
                 "open series timer=2 n=500","open selftest passed"]]
            with patch("builtins.print"):
                boot(uart,True,board=board,probe_test=True)
            self.assertEqual(uart.read_until.call_count,5)
            uart.write.assert_not_called()

    def test_split_board_suffix(self):
        uart=Mock()
        uart.read_until.side_effect=[fixture.CH592.ready.encode(),b" chip=CH572\n",
                                     fixture.CH592.ready.encode(),b""]
        self.assertEqual(fixture.read_line(uart),fixture.CH572.ready)
        self.assertEqual(fixture.read_line(uart),"")

    def test_ch572_bond(self):
        uart=Mock()
        uart.read_until.side_effect=[b"open CH592F\n",b"open seed required\n",b"open CH572\n",
                                     b"started bonds=1\n",b"advertising CH32fun 572K\n"]
        with patch("builtins.print"):
            boot(uart,require_bond=True,board=fixture.CH572)
        uart.write.assert_not_called()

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
    def observe(self,lines,out=None,stamps=None,enumerated=(True,True),board=fixture.CH592,**options):
        with patch("serial.Serial") as port, patch.object(fixture,"target",return_value="test"), \
             patch.object(fixture,"mac_keyboard",side_effect=enumerated), \
             patch("run.time.monotonic",side_effect=stamps or [0]*(2*len(lines)+1)), \
             patch("builtins.print"):
            uart=port.return_value.__enter__.return_value
            uart.read_until.side_effect=[(line+"\n").encode() for line in lines]
            check_link_run("test",30,out,board,**options)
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

    def test_window_samples(self):
        w=("window interval=12 sca=1 lead=352 normal=18 recovery=2 peak=2 arm=6 skip=0 timeout=0 badcrc=0"
           " prep=811 slip=1 setup=6 lost=0")
        end=w.replace("normal=18","normal=10018")
        start=[READY,w,status(0,0,20),READY]
        self.observe([fixture.CH572.ready,w,status(0,0,20),"open stack margin bytes=300",
                      fixture.CH572.ready,end,status(0,0,10020)],board=fixture.CH572)
        with self.assertRaisesRegex(RuntimeError,"link no longer ready"):
            self.observe(start,board=fixture.CH572)
        with tempfile.TemporaryDirectory() as tmp:
            out=Path(tmp)/"window"
            self.observe(start+[end,status(0,0,10020)],out)
            with (out/"windows.csv").open(newline="") as fp:
                rows=list(csv.DictReader(fp))
            self.assertEqual([row["normal"] for row in rows],["18","10018"])
            self.assertTrue(all(v.isdigit() for row in rows for v in row.values()))
        for line in [w,"window interval=12","",end.replace("peak=2","peak=1"),
                     end.replace("badcrc=0","badcrc=1"),end.replace("skip=0","skip=1")]:
            with self.subTest(line=line),self.assertRaisesRegex(RuntimeError,"receive window"):
                self.observe(start+[line,status(0,0,10020)])

    def test_link_options(self):
        from run import main
        for extra,seconds,packets,required in [
                ([],360,10000,False),
                (["--packets","100000","--require-sleep"],3600,100000,True),
                (["--packets","100000","--seconds","1800"],1800,100000,False)]:
            with patch.object(sys,"argv",["run.py","check-link","--probe","test",*extra]), \
                 patch("run.check_link_run") as observe:
                main()
                observe.assert_called_once_with("test",seconds,None,fixture.CH592,packets,required)
        for args in [["status","--packets","12"],["flash","--require-sleep"],
                     ["check-link","--packets","0"],["check-link","--packets","-1"]]:
            with patch.object(sys,"argv",["run.py",*args,"--probe","test"]), \
                 patch("sys.stderr"),self.assertRaises(SystemExit) as err:
                main()
            self.assertEqual(err.exception.code,2)

    @staticmethod
    def sample(rx,board=fixture.CH592,wfi=1,ll24=1,ll25=1,fallback=0,slept_ms=1,late_us=12):
        return [board.ready,
                f"sleep wfi={wfi} ll24={ll24} ll25={ll25} fallback={fallback} slept_ms={slept_ms} late_us={late_us}",
                f"window interval=12 sca=1 lead=352 normal={rx-2} recovery=2 peak=2 arm=6 skip=0"
                " timeout=0 badcrc=0 prep=811 slip=1 setup=6 lost=0",
                status(0,0,rx,0)]

    def test_sleep_csv_and_target(self):
        # The first counters predate the measurement. Some IRQ counters
        # pause during an intermediate sample, then advance by the end.
        for board in fixture.BOARDS.values():
            lines=self.sample(5000,board)+self.sample(15000,board,wfi=4,ll24=3,slept_ms=55)
            lines+=self.sample(104999,board,wfi=100,ll24=70,ll25=30,slept_ms=500)
            lines+=self.sample(105001,board,wfi=100,ll24=70,ll25=30,slept_ms=500)
            with tempfile.TemporaryDirectory() as tmp:
                out=Path(tmp)/"sleep"
                self.observe(lines,out,board=board,packets=100000,require_sleep=True,
                             stamps=[i/10 for i in range(1+2*len(lines))])
                for name in ("sleep","windows","counters"):
                    with (out/(name+".csv")).open(newline="") as fp:
                        rows=list(csv.DictReader(fp))
                    self.assertEqual([int(r["elapsed_ms"]) for r in rows],[800,1600,2400,3200])
                    self.assertTrue(all(v.isdigit() for row in rows for v in row.values()))
                    if name=="sleep":
                        self.assertEqual(list(rows[-1]),"elapsed_ms wfi ll24 ll25 fallback slept_ms late_us".split())
                        self.assertEqual(rows[-1]["ll25"],"30")

    def test_sleep_failures(self):
        start=self.sample(20)
        end=self.sample(10020,wfi=9,ll24=6,ll25=3,slept_ms=50)
        fallback=self.sample(10020,fallback=3)
        self.observe(start+fallback)
        for lines,reason in [(start+fallback,"fallback"),(fallback,"fallback"),
                             (start[:-1]+end,"incomplete UART"),(start+[READY,*end[2:]],"missing sleep"),
                             ([READY,*start[2:]],"missing sleep"),([READY,end[1],end[3]],"missing receive"),
                             (start+[READY,"sleep wfi=2"],"invalid sleep"),(start+[READY,end[1],*end[1:]],"invalid sleep"),
                             (start+[READY,end[2],end[1]],"invalid sleep")]:
            with self.subTest(reason=reason),self.assertRaisesRegex(RuntimeError,reason):
                self.observe(lines,require_sleep=True)
        with self.assertRaisesRegex(RuntimeError,"sleep reporting changed"):
            self.observe(start+[READY,*end[2:]])
        with self.assertRaisesRegex(RuntimeError,"sleep counters restarted"):
            self.observe(self.sample(20,fallback=1)+end)
        for key in ("wfi","ll24","ll25","slept_ms","late_us"):
            with self.subTest(key=key),self.assertRaisesRegex(RuntimeError,"sleep counters restarted"):
                self.observe(start+self.sample(10020,**{key:0}))
        for key in ("wfi","ll24","ll25","slept_ms"):
            counters=dict(wfi=9,ll24=6,ll25=3,slept_ms=50)
            counters[key]=1
            with self.subTest(key=key),self.assertRaisesRegex(RuntimeError,"did not advance"):
                self.observe(start+self.sample(10020,**counters),require_sleep=True)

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
        for line in ("disconnected reason=1","passkey requested","open CH592F","open CH572",fixture.CH572.ready,"started bonds=1",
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
                    hid_check.run(fixture,"test",4,1,fixture.CH592)
                    self.assertEqual(output.call_count,3)
                    output.assert_called_with("PASS 1 Mac down/up pairs and 2 acknowledged HID reports")
                self.assertEqual(proc.returncode,0)
            finally:
                stop.set()
                feed.join()


if __name__=="__main__":
    unittest.main()
