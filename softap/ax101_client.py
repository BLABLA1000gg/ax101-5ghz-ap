#!/usr/bin/env python3
"""
ax101_client.py — Manual 802.11 association script

Schickt manuell Auth + Assoc an den AX101 soft-AP.
Braucht eine monitor-fähige WLAN-Karte auf dem Client-Gerät.

Usage:
  python3 ax101_client.py --iface wlan1mon --bssid 02:00:00:5f:01:01 --mac <CLIENT_MAC>

  CLIENT_MAC: MAC-Adresse des Client-Interfaces (iw dev wlan1 info | grep addr)
"""

import sys
import time
import argparse
import socket
import struct
import threading

try:
    from scapy.all import (
        RadioTap, Dot11, Dot11Auth, Dot11AssoReq, Dot11Elt,
        sendp, sniff
    )
except ImportError:
    print("ERROR: pip3 install scapy")
    sys.exit(1)

AP_BSSID  = "02:00:00:5f:01:01"
AP_SSID   = "AX101_5G"
AP_CHAN   = 36
RATES     = b'\x8c\x12\x98\x24\xb0\x48\x60\x6c'

received = {"auth": False, "assoc": False}

def sniff_responses(iface, client_mac, timeout=3):
    def handler(pkt):
        if not pkt.haslayer(Dot11):
            return
        d = pkt[Dot11]
        if d.addr1 != client_mac:
            return
        if d.type == 0 and d.subtype == 11:   # Auth response
            from scapy.layers.dot11 import Dot11Auth as _DA
            if pkt.haslayer(_DA) and pkt[_DA].seqnum == 2:
                status = pkt[_DA].status
                if status == 0:
                    print(f"[<] Auth OK (seq=2, status=0)")
                    received["auth"] = True
                else:
                    print(f"[!] Auth REJECTED status={status}")
        elif d.type == 0 and d.subtype == 1:  # Assoc response
            from scapy.layers.dot11 import Dot11AssoResp as _DAR
            if pkt.haslayer(_DAR):
                status = pkt[_DAR].status
                aid    = pkt[_DAR].AID & 0x3FFF
                if status == 0:
                    print(f"[<] Assoc OK  AID={aid}")
                    received["assoc"] = True
                else:
                    print(f"[!] Assoc REJECTED status={status}")

    t = threading.Thread(target=sniff,
                         kwargs=dict(iface=iface, prn=handler,
                                     store=False, timeout=timeout),
                         daemon=True)
    t.start()
    return t

def associate(iface, bssid, ssid, client_mac):
    print(f"\n[*] Step 1: Authentication (Open System)")
    auth = (
        RadioTap() /
        Dot11(type=0, subtype=11,
              addr1=bssid, addr2=client_mac, addr3=bssid,
              FCfield=0) /
        Dot11Auth(algo=0, seqnum=1, status=0)
    )
    t = sniff_responses(iface, client_mac, timeout=2)
    sendp(auth, iface=iface, verbose=False)
    print(f"[>] Auth Request sent")
    t.join()

    if not received["auth"]:
        print("[!] No Auth Response — check: is AP script running? correct channel?")
        return False

    time.sleep(0.05)

    print(f"\n[*] Step 2: Association Request")
    assoc = (
        RadioTap() /
        Dot11(type=0, subtype=0,
              addr1=bssid, addr2=client_mac, addr3=bssid) /
        Dot11AssoReq(cap=0x0431, listen_interval=10) /
        Dot11Elt(ID='SSID',  info=ssid.encode()) /
        Dot11Elt(ID='Rates', info=RATES)
    )
    t = sniff_responses(iface, client_mac, timeout=2)
    sendp(assoc, iface=iface, verbose=False)
    print(f"[>] Assoc Request sent")
    t.join()

    return received["assoc"]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--iface',  required=True,  help='Monitor interface (e.g. wlan1mon)')
    ap.add_argument('--bssid',  default=AP_BSSID)
    ap.add_argument('--ssid',   default=AP_SSID)
    ap.add_argument('--mac',    required=True,  help='Client MAC address')
    ap.add_argument('--channel',default=AP_CHAN, type=int)
    args = ap.parse_args()

    print(f"[*] AX101 manual client")
    print(f"    iface  : {args.iface}")
    print(f"    AP     : {args.bssid} ({args.ssid}) ch{args.channel}")
    print(f"    client : {args.mac}")

    ok = associate(args.iface, args.bssid, args.ssid, args.mac)
    if ok:
        print("\n[+] Association complete!")
        print("    Next: configure IP manually (e.g. ip addr add 10.0.5.2/24 dev wlan1)")
        print("    Data forwarding requires TUN setup on AP side (see docs/softap-datapath.md)")
    else:
        print("\n[-] Association failed.")

if __name__ == '__main__':
    main()
