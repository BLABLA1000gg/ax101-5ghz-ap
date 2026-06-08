#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/kprobes.h>
#include <linux/netdevice.h>
#include <net/cfg80211.h>

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Clear IEEE80211_CHAN_NO_IR on iwlmvm regulatory updates");

static char *iface = "wlan0";
module_param(iface, charp, 0444);

static struct wiphy *target_wiphy;

static void clear_5ghz_no_ir(struct wiphy *wiphy, const char *caller)
{
    struct ieee80211_supported_band *band;
    int i, cleared = 0;

    if (!wiphy) return;
    band = wiphy->bands[NL80211_BAND_5GHZ];
    if (!band) return;

    for (i = 0; i < band->n_channels; i++) {
        if (band->channels[i].flags & IEEE80211_CHAN_NO_IR) {
            band->channels[i].flags &= ~IEEE80211_CHAN_NO_IR;
            cleared++;
        }
    }
    if (cleared)
        pr_info("clear_no_ir: [%s] cleared NO_IR on %d 5GHz channels\n",
                caller, cleared);
}

/*
 * kretprobe on regulatory_set_wiphy_regd_sync(struct wiphy *wiphy, ...)
 * This is called by iwl_mvm_update_mcc after getting FW regulatory response.
 * We capture wiphy from rdi at entry, then clear NO_IR after it returns.
 */
struct rswrs_data { struct wiphy *wiphy; };

static int entry_rswrs(struct kretprobe_instance *ri, struct pt_regs *regs)
{
    ((struct rswrs_data *)ri->data)->wiphy = (struct wiphy *)regs->di;
    return 0;
}

static int ret_rswrs(struct kretprobe_instance *ri, struct pt_regs *regs)
{
    struct wiphy *w = ((struct rswrs_data *)ri->data)->wiphy;
    pr_info("clear_no_ir: regulatory_set_wiphy_regd_sync returned\n");
    clear_5ghz_no_ir(w, "regulatory_set_wiphy_regd_sync");
    return 0;
}

static struct kretprobe kp_rswrs = {
    .handler       = ret_rswrs,
    .entry_handler = entry_rswrs,
    .data_size     = sizeof(struct rswrs_data),
    .maxactive     = 20,
    .kp.symbol_name = "regulatory_set_wiphy_regd_sync",
};

static int __init clear_no_ir_init(void)
{
    struct net_device *dev;
    int ret;

    /* Find target wiphy for initial clear */
    dev = dev_get_by_name(&init_net, iface);
    if (dev) {
        if (dev->ieee80211_ptr)
            target_wiphy = dev->ieee80211_ptr->wiphy;
        dev_put(dev);
    }

    ret = register_kretprobe(&kp_rswrs);
    if (ret) {
        pr_err("clear_no_ir: kretprobe regulatory_set_wiphy_regd_sync failed: %d\n", ret);
        return ret;
    }
    pr_info("clear_no_ir: kretprobe on regulatory_set_wiphy_regd_sync registered at %p\n",
            kp_rswrs.kp.addr);

    /* Initial clear at load time */
    if (target_wiphy) {
        wiphy_lock(target_wiphy);
        clear_5ghz_no_ir(target_wiphy, "init");
        wiphy_unlock(target_wiphy);
    }

    return 0;
}

static void __exit clear_no_ir_exit(void)
{
    unregister_kretprobe(&kp_rswrs);
    pr_info("clear_no_ir: kretprobe removed\n");
}

module_init(clear_no_ir_init);
module_exit(clear_no_ir_exit);
