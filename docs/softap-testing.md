# 5GHz Soft-AP Testing Protocol

## Setup

AP-Gerät: AX101 (192.168.178.61, Alpine Linux 6.6.142)
Client: Beliebiges Gerät mit WLAN-Karte

---

## Phase 1: TX-Test (Beacon Injection)

**Ziel:** Prüfen ob TX auf dem 5GHz-Monitor-Interface überhaupt funktioniert.

### Auf dem AP-Gerät:

```bash
# 1. Kernel-Module laden (wie bisher)
modprobe iwlwifi
modprobe iwlmvm
insmod /lib/modules/6.6.142-0-lts/extra/lari_kprobe.ko
insmod /lib/modules/6.6.142-0-lts/extra/clear_no_ir.ko

# 2. Scapy installieren (einmalig)
pip3 install scapy

# 3. Beacon-Only-Test starten
python3 softap/ax101_softap.py --iface wlan0 --channel 36 --ssid AX101_5G --beacon-only
```

### Auf einem anderen Gerät (Client/Laptop):

```bash
# Scan auf Channel 36
iw dev wlan0 scan freq 5180 | grep -A5 "AX101_5G"
# oder
sudo iwlist wlan0 scanning | grep AX101_5G
```

### Erwartetes Ergebnis:
- ✅ SSID "AX101_5G" erscheint im Scan → TX funktioniert, Phase 2 starten
- ❌ SSID nicht sichtbar → BCAST_MGMT Station fehlt → Phase 1b

---

## Phase 1b: BCAST_MGMT Station (falls TX blockiert)

```bash
# Auf AP-Gerät: Modul bauen
BUILDROOT=/path/to/linux-6.6.142-build
make -C kernel-modules/bcast_mgmt_sta \
  KDIR=$BUILDROOT/build

# Laden BEVOR wlan0 hochkommt
insmod bcast_mgmt_sta.ko iface=wlan0

# Dann Interface hoch (triggert den kretprobe-Hook)
ip link set wlan0 up

# Check
dmesg | grep bcast_mgmt_sta
# Soll zeigen: "bcast station added OK (sta_id=...)"

# Dann Beacon-Test wiederholen
python3 softap/ax101_softap.py --iface wlan0 --channel 36 --ssid AX101_5G --beacon-only
```

---

## Phase 2: Management-Handler (Assoc)

Sobald TX (Beacons) bestätigt ist:

```bash
# AP-Script mit Management-Handler
python3 softap/ax101_softap.py --iface wlan0 --channel 36 --ssid AX101_5G
```

### Client-Seite Option A: normaler WLAN-Client (einfacher)

Ein normaler Linux-Laptop verbindet sich via `wpa_supplicant` (Open Auth):

```bash
# wpa_supplicant.conf für Open Auth
network={
    ssid="AX101_5G"
    key_mgmt=NONE
    scan_ssid=1
}
wpa_supplicant -i wlan1 -c /tmp/ax101.conf
```

### Client-Seite Option B: manuelles Script (für Geräte ohne normales WLAN)

```bash
# Client-MAC ermitteln
iw dev wlan1 info | grep addr

# Monitor-Mode auf Client-Karte
ip link set wlan1 down
iw wlan1 set type monitor
ip link set wlan1 up
iw dev wlan1 set channel 36

# Manuell associieren
python3 softap/ax101_client.py \
  --iface wlan1 \
  --mac aa:bb:cc:dd:ee:ff \
  --bssid 02:00:00:5f:01:01
```

---

## Phase 3: Data Path (IP-Konnektivität)

Nach erfolgreicher Association gibt es noch kein IP. Das einfachste PoC:

### Option A: Statische IPs (kein DHCP)

```bash
# AP-Seite
ip addr add 10.0.5.1/24 dev wlan0

# Client-Seite  
ip addr add 10.0.5.2/24 dev wlan1

# Test
ping 10.0.5.1
```

**Aber:** Data-Frames über Monitor-Mode TX ist der nächste Challenge.
Monitor-TX funktioniert für Management-Frames (Beacons, ProbeResp, Auth, Assoc).
Für Daten-Frames (Typ 2) braucht iwlwifi einen richtigen STA-Eintrag im Firmware.

### Option B: TUN/Bridge (komplexer, voller Data-Path)

```bash
# TUN-Interface erstellen
ip tuntap add dev tun0 mode tun
ip addr add 10.0.5.1/24 dev tun0
ip link set tun0 up

# Data-Frame-Forwarder (separate Python-Script):
# - Sniffe Data-Frames auf wlan0 (monitor)
# - Extrahiere Payload, injecte in tun0
# - Von tun0 lese → baue 802.11 Data-Frame → injecte auf wlan0
```

→ Für diesen Schritt: siehe `softap/ax101_datapath.py` (TODO)

---

## Troubleshooting

| Problem | Ursache | Fix |
|---------|---------|-----|
| TX blocked, Beacon nicht sichtbar | Kein BCAST_MGMT STA | Phase 1b: bcast_mgmt_sta.ko |
| `sendp()` hängt oder Fehler | Interface nicht in Monitor-Mode | `iw dev wlan0 info` prüfen |
| Beacon sichtbar, aber kein Assoc | AP-Script antwortet nicht | `dmesg` auf AP prüfen, Scapy-Fehler? |
| Auth OK, Assoc schlägt fehl | CAP mismatch | Client braucht Open-Auth (kein WPA2) |
| Assoc OK, kein Ping | Data-Path nicht eingerichtet | Phase 3 |
| `iwl_mvm_add_bcast_sta` not found | iwlmvm nicht geladen | `modprobe iwlmvm` zuerst |

---

## Aktueller Status (2026-06-08)

- [x] 5GHz Monitor-Mode RX: funktioniert
- [x] Soft-AP Script geschrieben
- [ ] TX-Test (Phase 1): TODO — auf Gerät ausführen
- [ ] Phase 1b (bcast_mgmt_sta.ko): bereit falls nötig
- [ ] Phase 2 (Management): TODO
- [ ] Phase 3 (Data-Path): TODO
