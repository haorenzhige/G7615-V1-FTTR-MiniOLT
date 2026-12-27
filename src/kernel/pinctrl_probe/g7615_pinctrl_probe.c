// SPDX-License-Identifier: GPL-2.0
/* Strictly read-only G7615 V1 pinctrl register page dump for RAM-only bring-up diagnostics.
 * ioremap 0x10e20000 (vendor DTB pinctrl reg range 0x1000), only readl in proc show.
 * No writel and no hardware writes anywhere in this module. */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#define PINCTRL_BASE 0x10e20000UL
#define PINCTRL_SIZE 0x1000UL
static void __iomem *base;
static int show(struct seq_file *m, void *v)
{
	unsigned int off;
	seq_printf(m, "G7615 V1 pinctrl page @%08lx (read-only ioremap; %lu bytes)\n", PINCTRL_BASE, PINCTRL_SIZE);
	for (off = 0; off < PINCTRL_SIZE; off += 0x10) {
		seq_printf(m, "%03x: %08x %08x %08x %08x\n", off,
			readl(base + off), readl(base + off + 4),
			readl(base + off + 8), readl(base + off + 0xc));
	}
	return 0;
}
static int open_file(struct inode *i, struct file *f) { return single_open(f, show, NULL); }
static const struct proc_ops pops = {
	.proc_open = open_file, .proc_read = seq_read, .proc_lseek = seq_lseek, .proc_release = single_release,
};
static int __init pinit(void)
{
	base = ioremap(PINCTRL_BASE, PINCTRL_SIZE);
	if (!base) return -ENOMEM;
	if (!proc_create("g7615_pinctrl_probe", 0444, NULL, &pops)) { iounmap(base); return -ENOMEM; }
	pr_info("g7615_pinctrl_probe: read-only /proc/g7615_pinctrl_probe registered\n");
	return 0;
}
static void __exit pexit(void)
{
	remove_proc_entry("g7615_pinctrl_probe", NULL);
	if (base) iounmap(base);
	pr_info("g7615_pinctrl_probe: unloaded\n");
}
module_init(pinit); module_exit(pexit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("G7615 V1 strictly read-only pinctrl register page snapshot");
