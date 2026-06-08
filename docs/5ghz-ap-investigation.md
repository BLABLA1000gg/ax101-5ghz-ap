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

## Conclusion

```
DW9 = 0x10 (OTP) → "5GHz AP capable" bit NOT set
                 → UMAC asserts on LINK_CONFIG active=1 for 5GHz
                 → All mac_types except LISTENER are affected
                 → LISTENER cannot transmit beacons
                 → 5GHz AP is IMPOSSIBLE on this hardware variant
```

**This AX101 variant (`so-a0-hr-b0`) supports only:**
- ✅ 2.4GHz AP
- ✅ 5GHz STA / Monitor (RX)

## Assert Code Reference

| Code | Meaning |
|---|---|
| `0x200014FC` | DW9 check: 5GHz AP not capable (OTP) |
| `0x2010303C` | LISTENER mac_type incompatible with beacon commands |
| `0x20101F03` | Firmware rejects mac_type MODIFY |
| `0x201002FF` | LMAC0 used for 5GHz PHY context — wrong LMAC |
| `0x20142FF`  | LMAC1 used for 5GHz PHY — LMAC1 uninitialized |
