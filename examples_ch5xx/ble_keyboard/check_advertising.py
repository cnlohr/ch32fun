"""Verify only the test keyboard ADV_IND payload before pairing. No capture files."""
import subprocess
import statistics
import numpy as np
from scipy import signal

RATE = 10_000_000
OFFSET = 2_000_000
ADV_HZ = {37: 2_402_000_000, 38: 2_426_000_000, 39: 2_480_000_000}


def bits(data):
    return np.unpackbits(np.frombuffer(data, dtype=np.uint8), bitorder="little")


def whitening(length, channel):
    state = channel | 64
    mask = []
    for _ in range(length * 8):
        mask.append(state & 1)
        state = (state >> 1) ^ (0x44 if state & 1 else 0)
    return np.packbits(mask, bitorder="little")


def candidates(z, phy, aa, offset=OFFSET):
    # Place both PHYs at DC and integrate the signed phase change per bit.
    sps = RATE // (phy * 1_000_000)
    # Tune 2 MHz below each advertising channel to avoid the DC spike.
    osc = np.exp(-2j*np.pi*offset/RATE*np.arange(10)).astype("complex64")
    base = z.copy()
    for phase, factor in enumerate(osc):
        base[phase::len(osc)] *= factor
    taps = signal.firwin(41, 850000*phy, fs=RATE).astype("f")
    base = signal.lfilter(taps, np.ones(1, dtype="f"), base)
    d = np.angle(base[1:] * base[:-1].conj())
    # Use the same AA correlation peak for the timestamp, even if a
    # neighbouring sample phase is needed to decode a noisy symbol.
    ref = np.repeat(aa.astype("f")*2-1, sps)
    power = np.cumsum(np.r_[0., d*d], dtype=np.float64)
    rms = np.sqrt(len(ref)*np.maximum(power[len(ref):]-power[:-len(ref)], 1e-9))
    corr = np.correlate(d, ref, "valid") / rms
    peaks, _ = signal.find_peaks(corr, height=.59, distance=len(ref))
    return peaks, d, sps


def crc_ok(pdu, init=0x555555):
    # BLE CRCInit 0x555555 reflected to process the wire bits LSB first.
    crc = int(f"{init:024b}"[::-1], 2)
    for b in bits(pdu[:-3]):
        crc = (crc >> 1) ^ (0xda6000 if (crc & 1) ^ int(b) else 0)
    return pdu[-3:] == crc.to_bytes(3, "little")


def keyboard_payload(name):
    data=name.encode("ascii")
    return bytes.fromhex("0201060319c103050312180f18")+bytes([len(data)+1,9])+data


AA=bits(bytes.fromhex("d6be898e"))
OPEN=keyboard_payload("CH32fun Open")


def receive(channel,payload=OPEN):
    run=subprocess.run(["hackrf_transfer","-r","-","-f",str(ADV_HZ[channel]-OFFSET),
                        "-s",str(RATE),"-g","18","-l","16","-a","0","-p","0",
                        "-B","-n",str(RATE//3//512*512)],capture_output=True,check=True,timeout=8)
    iq=np.frombuffer(run.stdout,dtype=np.int8).reshape(-1,2).astype("f").view(np.complex64).ravel()
    count=8+len(payload)+3
    mask=whitening(count,channel)
    peaks,d,sps=candidates(iq,1,AA)
    for peak in peaks:
        for shift in (0,1,-1,2,-2):
            start=int(peak)+shift
            n=(32+8*count)*sps
            w=d[start:start+n]
            if len(w)!=n:
                continue
            phase=w.reshape(-1,sps).sum(1)
            cutoff=(phase[:32][AA==0].mean()+phase[:32][AA==1].mean())/2
            data=(np.packbits(phase[32:]>cutoff,bitorder="little")^mask).tobytes()
            if (data[0]&15)==0 and data[1]==len(payload)+6 and data[8:-3]==payload and crc_ok(data):
                yield int(peak),data[2:8]
                break


def check(payload):
    peers=set()
    for ch in (37,38,39):
        matches=list(receive(ch,payload))
        peers.update(addr for _,addr in matches)
        if len(matches)<2 or len(peers)!=1:
            raise SystemExit(f"channel {ch}: expected one keyboard and repeated advertisements, matched {len(matches)}")
        gaps=[(b[0]-a[0])*1000/RATE for a,b in zip(matches,matches[1:])]
        print(f"ch={ch} crc_ok={len(matches)} median_gap_ms={statistics.median(gaps):.2f}",flush=True)
    return peers.pop()


if __name__=="__main__":
    import argparse
    import fixture
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--chip",choices=fixture.BOARDS,default="CH592")
    check(keyboard_payload(fixture.BOARDS[parser.parse_args().chip].name))
