// SPDX-License-Identifier: GPL-2.0
/*
 * bcast_mgmt_sta.c — Add BCAST_MGMT station to AX101 monitor interface
 *
 * Problem:
 *   iwlwifi in monitor mode on 5GHz can RX fine, but TX frame injection fails
 *   silently because the firmware requires a broadcast-management station entry
 *   (normally created by iwl_mvm_add_bcast_sta()) before it will queue TX frames.
 *
 * Solution:
 *   Hook into ieee80211_do_open() via kprobe. When the monitor interface comes
 *   up, call the bcast_sta path by spoofing it as an AP-type add_interface, then
 *   restore. This forces the MVM layer to allocate STA slot 0 for BCAST_MGMT.
 *
 * Alternative (simpler) approach used here:
 *   kretprobe on drv_add_interface — after the driver accepts the monitor iface,
 *   directly call iwl_mvm_add_bcast_sta() via kallsyms_lookup_name.
 *
 * Tested: Alpine Linux 6.6.142, iwlmvm, AX101 (8086:54f0/0244)
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/kprobes.h>
#include <linux/netdevice.h>
#include <linux/kallsyms.h>
#include <net/mac80211.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("BLABLA1000gg");
MODULE_DESCRIPTION("Force BCAST_MGMT station for AX101 monitor TX on 5GHz");

static char *iface = "wlan0";
module_param(iface, charp, 0444);
MODULE_PARM_DESC(iface, "Monitor interface name (default: wlan0)");

/* ── Typedefs for symbols we resolve at runtime ─────────────────────────── */

/* iwl_mvm_add_bcast_sta(struct iwl_mvm *mvm, struct ieee80211_vif *vif) */
typedef int (*iwl_mvm_add_bcast_sta_fn)(void *mvm, struct ieee80211_vif *vif);

static iwl_mvm_add_bcast_sta_fn fn_add_bcast = NULL;

/* ── State ──────────────────────────────────────────────────────────────── */

static bool bcast_added = false;

/* ── kretprobe on drv_add_interface ─────────────────────────────────────── */

static int drv_add_iface_ret_handler(struct kretprobe_instance *ri,
                                      struct pt_regs *regs)
{
    /* regs->di = struct ieee80211_local *local
     * regs->si = struct ieee80211_sub_if_data *sdata
     * But at the ret handler we only have the return value.
     * We need to capture sdata in the entry handler instead.
     */
    return 0;
}

struct drv_add_iface_data {
    struct ieee80211_vif *vif;
    void                 *mvm;
};

static int drv_add_iface_entry_handler(struct kretprobe_instance *ri,
                                        struct pt_regs *regs)
{
    /*
     * drv_add_interface(local, sdata):
     *   rdi = struct ieee80211_local *local
     *   rsi = struct ieee80211_sub_if_data *sdata
     *
     * ieee80211_sub_if_data contains ieee80211_vif as first member (vif).
     * We get the vif to pass to iwl_mvm_add_bcast_sta later.
     */
    struct drv_add_iface_data *data = (struct drv_add_iface_data *)ri->data;
    /* sdata is rsi; vif is the first member */
    struct ieee80211_sub_if_data *sdata = (void *)regs->si;
    /* local->hw.priv is the mvm pointer */
    struct ieee80211_local *local = (void *)regs->di;

    if (!sdata || !local)
        return 0;

    /* Only intercept monitor interfaces */
    if (sdata->vif.type != NL80211_IFTYPE_MONITOR)
        return 0;

    /* Match interface name */
    if (sdata->name[0] && strcmp(sdata->name, iface) != 0)
        return 0;

    data->vif = &sdata->vif;
    data->mvm = local->hw.priv;

    pr_info("bcast_mgmt_sta: entry hook — monitor iface=%s\n", sdata->name);
    return 0;
}

static int drv_add_iface_ret(struct kretprobe_instance *ri,
                               struct pt_regs *regs)
{
    struct drv_add_iface_data *data = (struct drv_add_iface_data *)ri->data;
    int ret = regs_return_value(regs);

    if (ret != 0 || !data->vif || !data->mvm)
        return 0;
    if (bcast_added)
        return 0;
    if (!fn_add_bcast)
        return 0;

    pr_info("bcast_mgmt_sta: calling iwl_mvm_add_bcast_sta for monitor vif\n");
    ret = fn_add_bcast(data->mvm, data->vif);
    if (ret < 0)
        pr_warn("bcast_mgmt_sta: iwl_mvm_add_bcast_sta returned %d\n", ret);
    else {
        pr_info("bcast_mgmt_sta: bcast station added OK (sta_id=%d)\n", ret);
        bcast_added = true;
    }
    return 0;
}

static struct kretprobe krp = {
    .kp.symbol_name  = "drv_add_interface",
    .handler         = drv_add_iface_ret,
    .entry_handler   = drv_add_iface_entry_handler,
    .data_size       = sizeof(struct drv_add_iface_data),
    .maxactive       = 4,
};

/* ── Module init/exit ───────────────────────────────────────────────────── */

static int __init bcast_mgmt_sta_init(void)
{
    int ret;

    /* Resolve iwl_mvm_add_bcast_sta at runtime — it's not exported */
    fn_add_bcast = (iwl_mvm_add_bcast_sta_fn)
        kallsyms_lookup_name("iwl_mvm_add_bcast_sta");
    if (!fn_add_bcast) {
        pr_err("bcast_mgmt_sta: cannot find iwl_mvm_add_bcast_sta — "
               "is iwlmvm loaded?\n");
        return -ENOENT;
    }
    pr_info("bcast_mgmt_sta: iwl_mvm_add_bcast_sta @ %px\n", fn_add_bcast);

    ret = register_kretprobe(&krp);
    if (ret < 0) {
        pr_err("bcast_mgmt_sta: register_kretprobe failed: %d\n", ret);
        return ret;
    }

    pr_info("bcast_mgmt_sta: loaded. Bring up %s to trigger bcast_sta injection.\n",
            iface);
    return 0;
}

static void __exit bcast_mgmt_sta_exit(void)
{
    unregister_kretprobe(&krp);
    pr_info("bcast_mgmt_sta: unloaded\n");
}

module_init(bcast_mgmt_sta_init);
module_exit(bcast_mgmt_sta_exit);
