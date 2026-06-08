# 5GHz AP Investigation — Full Analysis

## Goal

Run the Intel AX101 (PCI `8086:54f0/0244`) as a 5GHz Access Point on Alpine Linux 6.6.142.

## Root Cause

**OTP register**: `CNVI_SCU_SEQ_DATA_DW9 = 0x10` (read-only, burned in at manufacturing)

The UMAC firmware checks this register on every `LINK_CONFIG_CMD active=1` for a 5GHz link.
The "5GHz AP capable" bit is **not set** on this hardware variant (`so-a0-hr-b0`).

```
UMAC PC 0x8048f214: ADVANCED_SYSASSERT 0x200014FC
Condition: band=5GHz AND active=1 AND mac_type != FW_MAC_TYPE_LISTENER
```

## Test Timeline

### Round 1

**Basic parameter sweeps:**
- Firmware v72, v83, v89 — identical assert `0x200014FC` on all versions
- Channels 36, 149 — no difference
- Bandwidths HT40, VHT80, HE — no difference
- `listen_lmac=true` — no effect on the assert
- Beacon template sent before/after activation — no effect
- `LINK_CONFIG_CMD mask=0x1` (ACTIVE flag only) — assert fires anyway

**Firmware binary patch:** Blocked by Secure Boot (`SecBoot CPU2 Status: 0xf3030903`)

**Write DW9 register:** OTP — reverts to `0x10` immediately, triggers hardware interrupt

**lmac_id=0 for 5GHz PHY:** Different assert `0x201002FF` — LMAC0 cannot manage the 5GHz PHY

### Round 2

**CSA exploit (Channel Switch Announcement):**
- Idea: keep link `active=1` through a CSA transition, then switch PHY to 5GHz without triggering the assert
- `unassign_vif_chanctx`: skip active=0 → link stays active=1
- `change_chanctx`: switch PHY to channel 36
- `assign_vif_chanctx`: MODIFY_ALL & ~ACTIVE → ret=0, no assert
- **Result**: TX=0 — LMAC0 does not transmit 5GHz beacons
- lmac_id=1 for 5GHz PHY → different SYSASSERT `0x20142FF` (LMAC1 uninitialized, PC=0xd0)

**mac_type variations:**

| mac_type | Result |
|---|---|
| `FW_MAC_TYPE_GO` (standard AP) | `0x200014FC` |
| `FW_MAC_TYPE_IBSS` | `0x200014FC` |
| `FW_MAC_TYPE_LISTENER` unconditional | 2.4GHz: `0x2010303C`, 5GHz: no TX |
| `LISTENER` MODIFY before bi-set | Beacon commands fail |
| `LISTENER` MODIFY after bi-set | `0x20101F03` |

**LISTENER mac_type analysis:**
- `FW_MAC_TYPE_LISTENER` bypasses the DW9 check → 5GHz monitor mode works (RX ✓)
- But: no `BCAST_MGMT` station → TX=0 → beacons impossible
- Firmware rejects `MODIFY mac_type` from `GO` → `LISTENER` once the link exists

### Round 3

**5GHz monitor RX confirmed:**
- `iw dev wlan0 set type monitor` → 50k+ packets received on channel 36
- `LMAC1 CURRENT PC: 0xd0` → LMAC1 is at reset vector (uninitialized)
- All PHY commands use `lmac_id=0` (no active CDB_SUPPORT)

**active=1 before bi-set:**
- Idea: send `LINK_CONFIG_CMD active=1` before bi/dtim are written (bi=0)
- Result: DW9 check ignores bi value, assert fires regardless

**Theoretical approach (not implemented):**
- 5GHz monitor interface + add `BCAST_MGMT` station (normally AP-only)
- Manually inject beacons every 100ms via Python/raw socket
- Problem: no standard STA association possible, no functional AP

### Round 4 — Backport Driver + Firmware 89 (backport-iwlwifi master, 2026-06-08)

After the upstream bug report ([bugzilla.kernel.org #221622](https://bugzilla.kernel.org/show_bug.cgi?id=221622)),
Intel developer Emmanuel Grumbach suggested testing the
[backport-iwlwifi tree](https://git.kernel.org/pub/scm/linux/kernel/git/iwlwifi/backport-iwlwifi.git/).

**Setup:** backport-iwlwifi `37aeb67` on kernel 6.6.142, firmware `89.e9cec78e.0`

#### Key difference from firmware 83

With firmware 89, the device **is** LAR-capable (`iwl_mvm_is_lar_supported()` → true),
so the wiphy is registered as `REGULATORY_WIPHY_SELF_MANAGED`. The driver takes the
firmware's self-reported regulatory domain as authoritative.

```
$ iw reg get
phy#N (self-managed)
country 00: DFS-UNSET
    (5170 - 5190 @ 80) ... PASSIVE-SCAN
    (5190 - 5210 @ 80) ... PASSIVE-SCAN
    [all 5GHz bands: PASSIVE-SCAN]
```

The firmware reports `PASSIVE-SCAN` (= `NO-IR`) for **all** 5GHz channels.

#### LARI DSM interception test

`DSM_FUNC_ACTIVATE_CHANNEL` (func=8) is intercepted via kretprobe on
`iwl_bios_get_dsm`, forcing the return value to `0x1f` (all bands active)
and return code 0 (success):

```
lari_kprobe: iwl_bios_get_dsm func=8 intercepted, val=0x1f
```

**Result:** The firmware ignores the forced LARI value and still reports
`PASSIVE-SCAN` for all 5GHz channels in its self-managed regulatory domain.
The channel flags in the wiphy remain `IEEE80211_CHAN_NO_IR` regardless.

#### NVM parse investigation

The `NO-IR` flag for 5GHz originates in `iwl-nvm-parse.c`:

```c
if (!(nvm_flags & NVM_CHANNEL_ACTIVE))
    flags |= IEEE80211_CHAN_NO_IR;
```

Even after patching this check to skip 5GHz channels, the regulatory domain
sent back by the firmware still imposes `PASSIVE-SCAN`. With `REGULATORY_WIPHY_SELF_MANAGED`
active, the firmware's domain overrides the driver-level channel flags.

#### Conclusion for firmware 89

The OTP register `CNVI_SCU_SEQ_DATA_DW9 = 0x10` is enforced at the **firmware level**,
not just in the driver. Firmware 89 does not add a code path to allow 5GHz AP
for this SKU even when LARI returns `chan_state_active_bitmap = 0x1f`.

The restriction is by design for this AX101 variant (`so-a0-hr-b0`, subsystem `8086:0244`).

## Conclusion

```
DW9 = 0x10 (OTP) → "5GHz AP capable" bit NOT set
                 → UMAC asserts on LINK_CONFIG active=1 for 5GHz (fw 83)
                 → Firmware 89: self-managed, reports PASSIVE-SCAN for all 5GHz
                 → LARI DSM func=8 (ACTIVATE_CHANNEL=0x1f) does not override OTP
                 → All mac_types except LISTENER are affected
                 → LISTENER cannot transmit beacons
                 → 5GHz AP is IMPOSSIBLE on this hardware variant
```

**This AX101 variant (`so-a0-hr-b0`) supports only:**
- ✅ 2.4GHz AP
- ✅ 5GHz STA / Monitor (RX)

**Upstream report:** [bugzilla.kernel.org #221622](https://bugzilla.kernel.org/show_bug.cgi?id=221622)

## Assert Code Reference

| Code | Meaning |
|---|---|
| `0x200014FC` | DW9 check: 5GHz AP not capable (OTP) |
| `0x2010303C` | LISTENER mac_type incompatible with beacon commands |
| `0x20101F03` | Firmware rejects mac_type MODIFY |
| `0x201002FF` | LMAC0 used for 5GHz PHY context — wrong LMAC |
| `0x20142FF`  | LMAC1 used for 5GHz PHY — LMAC1 uninitialized |
