# Intel AX101 — 2.4GHz AP Mode with patched iwlwifi

This repository documents how to run the Intel AX101 (PCI `8086:54f0`, subsystem `8086:0244`)
as a **Wi-Fi Access Point** on Alpine Linux 6.6.142, along with a full investigation
of why 5GHz AP mode is hardware-blocked on this device variant.

> **Upstream bug report:** [bugzilla.kernel.org #221622](https://bugzilla.kernel.org/show_bug.cgi?id=221622)
> Tested with backport-iwlwifi (fw 89, commit 37aeb67) — OTP restriction confirmed at firmware level, LARI ACTIVATE_CHANNEL ignored by firmware for this SKU.

## Hardware

| Property | Value |
|---|---|
| Chip | Intel AX101 (CNVi) |
| PCI ID | 8086:54f0 / 8086:0244 |
| Firmware | `so-a0-hr-b0-83.ucode` |
| Kernel | Alpine Linux 6.6.142-0-lts |
| OTP Register | `CNVI_SCU_SEQ_DATA_DW9 = 0x10` |

## Results

| Mode | Status |
|---|---|
| **2.4GHz AP** | ✅ Working (with patches) |
| 5GHz STA | ✅ Working |
| 5GHz Monitor/RX | ✅ Working |
| **5GHz AP** | ❌ Hardware OTP limit (permanent) |

---

## Why no 5GHz AP?

The OTP register `CNVI_SCU_SEQ_DATA_DW9 = 0x10` is burned in at manufacturing time.
The UMAC firmware triggers `ADVANCED_SYSASSERT 0x200014FC` as soon as
`LINK_CONFIG_CMD` with `active=1` is sent for a 5GHz link in AP mode.

```
IF band == 5GHz AND active == 1 AND mac_type != FW_MAC_TYPE_LISTENER
    THEN assert 0x200014FC  ← unavoidable
```

**Tested bypass approaches (all failed):**

| Approach | Error |
|---|---|
| Standard AP (`FW_MAC_TYPE_GO`) | `0x200014FC` |
| IBSS type for AP (`FW_MAC_TYPE_IBSS`) | `0x200014FC` |
| Unconditional LISTENER | 2.4GHz `0x2010303C`, 5GHz no TX |
| LISTENER MODIFY before bi-set | Beacon commands fail |
| LISTENER MODIFY after bi-set | `0x20101F03` |
| active=1 before bi (bi=0) | `0x200014FC` |
| Firmware binary patch | Blocked by Secure Boot (`SecBoot CPU2: 0xf3030903`) |
| Write DW9 register | OTP — reverts to `0x10` immediately |
| lmac_id=0 for 5GHz PHY | Different assert `0x201002FF` |

See [`docs/5ghz-ap-investigation.md`](docs/5ghz-ap-investigation.md) for the full analysis.

---

## 2.4GHz AP Setup

### Required Kernel Modules

1. **`iwlwifi.ko`** — patched iwlwifi driver
2. **`iwlmvm.ko`** — patched MVM driver with AP support fixes
3. **`clear_no_ir.ko`** — removes the `NO_IR` flag via kretprobe on `regulatory_set_wiphy_regd_sync`
4. **`lari_kprobe.ko`** — activates LARI calibration (sets `chan_state_active_bitmap`)

### Patches applied to iwlmvm

| Patch | File | Description |
|---|---|---|
| Patch 1v2 | `mac-ctxt.c` | `iwl_mvm_set_fw_basic_rates` — derive band from `phy_ctxt` instead of potentially-NULL `chanctx_conf` |
| Patch CCK-zero | `mac-ctxt.c` | `cck_ack_rates=0` for non-2GHz bands |
| Patch dtim | `mld-mac80211.c` | `dtim_period ?: 2` default when 0 at chanctx assign time |
| Patch short_slot | `link.c` | Force `short_slot=1` for 5GHz/6GHz |
| Patch AP-delay | `mld-mac80211.c` | Skip chanctx activation for AP (delay until after beacon template in `start_ap_ibss`) |
| Patch listen_lmac | `mld-mac.c` | `listen_lmac=true` for 5GHz + CDB firmware |
| Patch cmd_ver | `mld-mac.c` | Guard `listen_lmac` field with `cmd_ver < 2` |
| Fix2 | `mld-mac80211.c` | Activate link in `start_ap_ibss` using `MODIFY_ALL` |

### Building

```bash
BUILDROOT=/path/to/linux-6.6.142-build

C_INCLUDE_PATH=$BUILDROOT/host-sysroot/usr/include \
LIBRARY_PATH=$BUILDROOT/host-sysroot/usr/lib \
KBUILD_MODPOST_WARN=1 \
make -C $BUILDROOT/src/linux-6.6.142 \
  O=$BUILDROOT/build \
  ARCH=x86_64 AWK=awk KBUILD_BUILD_VERSION=1-Alpine \
  KBUILD_EXTRA_SYMBOLS=$BUILDROOT/build/Module.symvers \
  drivers/net/wireless/intel/iwlwifi/mvm/iwlmvm.ko
```

### Installing

```bash
# iwlmvm
gzip -c $BUILDROOT/build/.../iwlmvm.ko \
  > /lib/modules/6.6.142-0-lts/kernel/.../iwlmvm.ko.gz

# Helper modules
cp clear_no_ir.ko lari_kprobe.ko /lib/modules/6.6.142-0-lts/extra/

# Load modules (order matters)
modprobe iwlwifi
modprobe iwlmvm
insmod /lib/modules/6.6.142-0-lts/extra/lari_kprobe.ko
insmod /lib/modules/6.6.142-0-lts/extra/clear_no_ir.ko
```

### Starting hostapd

```bash
hostapd -B /etc/hostapd/hostapd_2ghz.conf
```

Edit `hostapd/hostapd_2ghz.conf` to set your SSID and passphrase before use.

### Autostart (Alpine rc.local)

Copy `hostapd/ax101-ap.start` to `/etc/local.d/ax101-ap.start` and `chmod +x`.

---

## Repository Structure

```
├── patches/
│   ├── 0001-backport-correct-link-rates.patch
│   ├── 0002-backport-LINK_CONFIG_CMD-v2.patch
│   ├── 0003-log-LINK_CONFIG-diagnostics.patch
│   ├── combined-iwlwifi-backport.patch
│   └── src/                         ← modified kernel source files
│       ├── mac-ctxt.c
│       ├── mld-mac.c
│       ├── mld-mac80211.c
│       └── link.c
├── kernel-modules/
│   ├── clear_no_ir/                 ← NO_IR kretprobe module
│   ├── lari_kprobe/                 ← LARI activation module
│   └── mcc_intercept/               ← MCC intercept (optional)
├── hostapd/
│   ├── hostapd_2ghz.conf            ← example config (edit SSID/passphrase)
│   └── ax101-ap.start               ← rc.local autostart script
└── docs/
    └── 5ghz-ap-investigation.md     ← full 5GHz bypass analysis
```

---

## Technical Notes

### Why `clear_no_ir`?

Intel firmware reports 5GHz channels with `NO_IR` (No Initiate Radiation) set —
a standard regulatory restriction. This module hooks into `regulatory_set_wiphy_regd_sync`
via kretprobe and clears the flag after every regulatory update.

### Why `lari_kprobe`?

LARI (Location Aware Regulatory Information) must be active to set `chan_state_active_bitmap`.
Without it the firmware blocks PHY commands for 5GHz channels.

### 5GHz Monitor Mode (RX only)

5GHz monitor mode works correctly — `FW_MAC_TYPE_LISTENER` bypasses the DW9 check.
Useful for passive scanning/sniffing:

```bash
iw dev wlan0 set type monitor
ip link set wlan0 up
iw dev wlan0 set channel 36
```
