#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/ptrace.h>

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Intercept iwl_mvm_update_mcc: force US + MCC_SOURCE_BIOS");

/*
 * iwl_mvm_update_mcc(struct iwl_mvm *mvm, const char *alpha2, enum iwl_mcc_source src_id)
 * x86_64: rdi=mvm, rsi=alpha2, rdx=src_id
 *
 * "00" always comes from a stack buffer in iwl_mvm_rx_chub_update_mcc -> safe to write.
 * "ZZ" and other literals point to .rodata -> skip to avoid oops.
 *
 * MCC_SOURCE_BIOS=2: firmware treats as BIOS-configured country (highest SW priority).
 */
#define MCC_SOURCE_BIOS 2

static int mcc_pre_handler(struct kprobe *p, struct pt_regs *regs)
{
    char *alpha2 = (char *)regs->si;

    if (!alpha2)
        return 0;

    pr_info("mcc_intercept: MCC=%c%c src=%lu\n",
            alpha2[0], alpha2[1], regs->dx);

    /* Only rewrite "00" (world regulatory from CHuB notification - stack buffer) */
    if (alpha2[0] == '0' && alpha2[1] == '0') {
        alpha2[0] = 'U';
        alpha2[1] = 'S';
        regs->dx = MCC_SOURCE_BIOS;
        pr_info("mcc_intercept: rewrote 00 -> US (src=BIOS)\n");
    }

    return 0;
}

static struct kprobe mcc_kp = {
    .symbol_name = "iwl_mvm_update_mcc",
    .pre_handler = mcc_pre_handler,
};

static int __init mcc_intercept_init(void)
{
    int ret = register_kprobe(&mcc_kp);
    if (ret < 0) {
        pr_err("mcc_intercept: register_kprobe failed: %d\n", ret);
        return ret;
    }
    pr_info("mcc_intercept: registered at %p\n", mcc_kp.addr);
    return 0;
}

static void __exit mcc_intercept_exit(void)
{
    unregister_kprobe(&mcc_kp);
    pr_info("mcc_intercept: removed\n");
}

module_init(mcc_intercept_init);
module_exit(mcc_intercept_exit);
