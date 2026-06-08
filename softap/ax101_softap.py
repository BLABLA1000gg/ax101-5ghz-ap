#!/usr/bin/env python3
"""
ax101_softap.py — 5GHz software AP on AX101 monitor interface

Phase 1: Beacon injection (tests if TX works at all)
Phase 2: Management frame handler (Probe/Auth/Assoc)
Phase 3: Data forwarding via TUN (optional)

Usage:
  python3 ax101_softap.py --iface wlan0 --channel 36 --ssid AX101_5G

Requirements:
  pip3 install scapy
"""

import sys
import time
import argparse
import threading
import subprocess

try:
    from scapy.all import (
        RadioTap, Dot11, Dot11Beacon, Dot11Elt,
        Dot11ProbeResp, Dot11Auth, Dot11AssoResp,
        sendp, sniff
    )
except ImportError:
    print("ERROR: scapy not installed. Run: pip3 install scapy")
    sys.exit(1)

# ─── Defaults ───────────────────────────────────────────────────────────────
DEFAULT_IFACE   = "wlan0"
DEFAULT_CHANNEL = 36
DEFAULT_SSID    = "AX101_5G"
DEFAULT_BSSID   = "02:00:00:5f:01:01"   # locally-administered unicast

# Capability: ESS | Short Preamble | Short Slot Time
CAP = 0x0431

# 802.11a/n rates for 5GHz (in units of 500kb/s, MSB set = basic rate)
RATES_5GHZ = b'\x8c\x12\x98\x24\xb0\x48\x60\x6c'   # 6,9,12,18,24,36,48,54 Mbit

# ─── Beacon builder ─────────────────────────────────────────────────────────

def build_beacon(bssid, ssid, channel):
    return (
        RadioTap() /
        Dot11(type=0, subtype=8,
              addr1='ff:ff:ff:ff:ff:ff',
              addr2=bssid, addr3=bssid) /
        Dot11Beacon(timestamp=0, beacon_interval=100, cap=CAP) /
        Dot11Elt(ID='SSID',  info=ssid.encode()) /
        Dot11Elt(ID='Rates', info=RATES_5GHZ) /
        Dot11Elt(ID='DSset', info=bytes([channel]))
    )

# ─── Beacon sender thread ───────────────────────────────────────────────────

def beacon_sender(iface, bssid, ssid, channel, stop_event):
    frame = build_beacon(bssid, ssid, channel)
    seq = 0
    while not stop_event.is_set():
        frame[Dot11].SC = (seq << 4) & 0xFFF0
        frame[Dot11Beacon].timestamp = int(time.time() * 1e6) & 0xFFFFFFFFFFFFFFFF
        sendp(frame, iface=iface, verbose=False)
        seq = (seq + 1) & 0xFFF
        time.sleep(0.1024)     # 100ms ≈ 10 TU beacon interval

# ─── Management frame handler ───────────────────────────────────────────────

class SoftAP:
    def __init__(self, iface, bssid, ssid, channel):
        self.iface   = iface
        self.bssid   = bssid
        self.ssid    = ssid
        self.channel = channel
        self.stations = {}   # mac → AID

    def _send(self, frame):
        sendp(frame, iface=self.iface, verbose=False)

    def handle(self, pkt):
        if not pkt.haslayer(Dot11):
            return
        d = pkt[Dot11]
        if d.type != 0:          # only management frames
            return
        dst = d.addr1
        src = d.addr2

        # ignore frames not for us (except broadcast)
        if dst not in (self.bssid, 'ff:ff:ff:ff:ff:ff'):
            return

        if d.subtype == 4:       # Probe Request
            self._probe_resp(src)
        elif d.subtype == 11:    # Authentication
            self._auth_resp(src, pkt)
        elif d.subtype == 0:     # Association Request
            self._assoc_resp(src, pkt)
        elif d.subtype == 10:    # Disassociation
            if src in self.stations:
                del self.stations[src]
                print(f"[-] Disassoc {src}")
        elif d.subtype == 12:    # Deauthentication
            if src in self.stations:
                del self.stations[src]
                print(f"[-] Deauth {src}")

    def _probe_resp(self, dst):
        resp = (
            RadioTap() /
            Dot11(type=0, subtype=5,
                  addr1=dst, addr2=self.bssid, addr3=self.bssid) /
            Dot11ProbeResp(timestamp=int(time.time()*1e6),
                           beacon_interval=100, cap=CAP) /
            Dot11Elt(ID='SSID',  info=self.ssid.encode()) /
            Dot11Elt(ID='Rates', info=RATES_5GHZ) /
            Dot11Elt(ID='DSset', info=bytes([self.channel]))
        )
        self._send(resp)
        print(f"[>] ProbeResp  → {dst}")

    def _auth_resp(self, dst, pkt):
        # Open System Authentication only (algo=0, seq=1→2, status=0)
        resp = (
            RadioTap() /
            Dot11(type=0, subtype=11,
                  addr1=dst, addr2=self.bssid, addr3=self.bssid) /
            Dot11Auth(algo=0, seqnum=2, status=0)
        )
        self._send(resp)
        print(f"[>] Auth OK    → {dst}")

    def _assoc_resp(self, dst, pkt):
        aid = self.stations.get(dst) or (len(self.stations) + 1)
        self.stations[dst] = aid
        resp = (
            RadioTap() /
            Dot11(type=0, subtype=1,
                  addr1=dst, addr2=self.bssid, addr3=self.bssid) /
            Dot11AssoResp(cap=CAP, status=0, AID=aid | 0xC000) /
            Dot11Elt(ID='Rates', info=RATES_5GHZ)
        )
        self._send(resp)
        print(f"[>] AssocResp  → {dst}  AID={aid}")
        print(f"    Associated stations: {list(self.stations.keys())}")

# ─── Main ────────────────────────────────────────────────────────────────────

def main():
    ap = argparse.ArgumentParser(description="AX101 5GHz soft-AP via monitor mode")
    ap.add_argument('--iface',   default=DEFAULT_IFACE)
    ap.add_argument('--channel', default=DEFAULT_CHANNEL, type=int)
    ap.add_argument('--ssid',    default=DEFAULT_SSID)
    ap.add_argument('--bssid',   default=DEFAULT_BSSID)
    ap.add_argument('--beacon-only', action='store_true',
                    help='Only inject beacons (TX test, no management handler)')
    args = ap.parse_args()

    print(f"[*] AX101 soft-AP")
    print(f"    iface  : {args.iface}")
    print(f"    channel: {args.channel}")
    print(f"    SSID   : {args.ssid}")
    print(f"    BSSID  : {args.bssid}")
    print()

    # Set interface to monitor mode on correct channel
    print(f"[*] Configuring {args.iface} → monitor mode, channel {args.channel}")
    subprocess.run(['ip', 'link', 'set', args.iface, 'down'],  check=True)
    subprocess.run(['iw', args.iface, 'set', 'type', 'monitor'], check=True)
    subprocess.run(['ip', 'link', 'set', args.iface, 'up'],    check=True)
    subprocess.run(['iw', 'dev', args.iface, 'set', 'channel', str(args.channel)], check=True)
    print(f"[*] Interface ready")
    print()

    stop = threading.Event()
    t = threading.Thread(target=beacon_sender,
                         args=(args.iface, args.bssid, args.ssid, args.channel, stop),
                         daemon=True)
    t.start()
    print(f"[*] Beacon injection started (100ms interval)")

    if args.beacon_only:
        print(f"[*] Beacon-only mode. Check with: iw dev <other> scan | grep {args.ssid}")
        print(f"    Press Ctrl+C to stop")
        try:
            while True:
                time.sleep(1)
        except KeyboardInterrupt:
            pass
        stop.set()
        return

    softap = SoftAP(args.iface, args.bssid, args.ssid, args.channel)
    print(f"[*] Management handler active. Waiting for clients...")
    print(f"    Open auth only (no WPA2 for this PoC)")
    print()
    try:
        sniff(iface=args.iface, prn=softap.handle, store=False,
              lfilter=lambda p: p.haslayer(Dot11) and p[Dot11].type == 0)
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        print("\n[*] Stopped.")

if __name__ == '__main__':
    main()
