#include <linux/module.h>
#include <linux/kprobes.h>
#include <linux/ptrace.h>

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Force LARI chan_state_active_bitmap for AX101 5GHz");

/*
 * iwl_mvm_lari_cfg(struct iwl_mvm *mvm)
 * On x86_64: rdi = mvm pointer
 *
 * The struct iwl_lari_config_change_cmd_v6 is stack-allocated inside the
 * function and zeroed. We intercept AFTER the ACPI reads populate it,
 * but BEFORE the "if (cmd.config_bitmap || ...)" check.
 *
 * However, kprobe fires at function ENTRY (before any local vars are set).
 * We use a kretprobe pattern to hook at a known offset, OR we hook the
 * iwl_mvm_send_cmd_pdu call inside lari_cfg.
 *
 * Simpler: hook iwl_acpi_get_dsm_u32 to fake a valid return for
 * DSM_FUNC_ACTIVATE_CHANNEL (func=8), returning 0x1f.
 *
 * DSM_FUNC_ACTIVATE_CHANNEL = 8
 * iwl_acpi_get_dsm_u32(dev, rev=0, func=8, guid, &value)
 * x86_64: rdi=dev, rsi=rev, rdx=func, rcx=guid, r8=&value
 * return value in rax (0=success)
 */

#define DSM_FUNC_ACTIVATE_CHANNEL 8

static int dsm_pre(struct kprobe *p, struct pt_regs *regs)
{
    /* rdx = func argument */
    unsigned long func = regs->dx;
    if (func == DSM_FUNC_ACTIVATE_CHANNEL) {
        /* r8 = pointer to u32 value output */
        u32 __user *valp = (u32 *)(regs->r8);
        if (valp) {
            *valp = 0x1f;  /* activate UNII-1/2A/2C/3 + WW */
            pr_info("lari_kprobe: DSM func=8 intercepted, forced value=0x1f\n");
        }
    }
    return 0;
}

/* kretprobe: after iwl_acpi_get_dsm_u32 returns, fake success */
struct dsm_data {
    unsigned long func;
    u32 *valp;
};

static int dsm_entry(struct kretprobe_instance *ri, struct pt_regs *regs)
{
    struct dsm_data *d = (struct dsm_data *)ri->data;
    d->func = regs->dx;
    d->valp = (u32 *)(regs->r8);
    return 0;
}

static int dsm_ret(struct kretprobe_instance *ri, struct pt_regs *regs)
{
    struct dsm_data *d = (struct dsm_data *)ri->data;
    if (d->func == DSM_FUNC_ACTIVATE_CHANNEL && d->valp) {
        *d->valp = 0x1f;
        regs->ax = 0;  /* force return 0 = success */
        pr_info("lari_kprobe: DSM func=8 ret intercepted, val=0x1f, ret=0\n");
    }
    return 0;
}

static struct kretprobe kp_dsm = {
    .handler     = dsm_ret,
    .entry_handler = dsm_entry,
    .data_size   = sizeof(struct dsm_data),
    .maxactive   = 4,
    .kp.symbol_name = "iwl_acpi_get_dsm_u32",
};

static int __init lari_kprobe_init(void)
{
    int ret = register_kretprobe(&kp_dsm);
    if (ret) {
        pr_err("lari_kprobe: register_kretprobe failed: %d\n", ret);
        return ret;
    }
    pr_info("lari_kprobe: registered on iwl_acpi_get_dsm_u32\n");
    return 0;
}

static void __exit lari_kprobe_exit(void)
{
    unregister_kretprobe(&kp_dsm);
    pr_info("lari_kprobe: removed\n");
}

module_init(lari_kprobe_init);
module_exit(lari_kprobe_exit);
