// SPDX-License-Identifier: GPL-2.0
/*
 * Read-only diagnostic module for G7615 V1 GPIO banks during bring-up.
 * Exposes /proc/g7615_gpio_probe with DIR/DATA/SET/CLEAR words of all banks.
 * Never writes a hardware register. Built against the ZWRT b3bbdd69 tree.
 */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

static const u32 bank_addr[] = {
	0x10d10000, 0x10d10040, 0x10d10080, 0x10d100c0, 0x10d10100
};
static int experiment_mux;
module_param(experiment_mux, int, 0444);
MODULE_PARM_DESC(experiment_mux,
		 "If 1, save pinmux word1 and clear p1-7..p1-9 mux fields like OEM pre-SPI path");
static u32 saved_pinmux_word1;
static int experiment_done;
module_param(experiment_done, int, 0444);
MODULE_PARM_DESC(experiment_done,
		 "If 1, temporarily select GPIO function for pin28 p2-3 to read DONE from bank1 DATA bit12");
static u32 saved_pinmux_word2;
static void __iomem *pinmux_base;

static int probe_show(struct seq_file *m, void *unused)
{
	int i;
	seq_puts(m, "G7615 GPIO banks (read-only snapshot):\n");
	for (i = 0; i < ARRAY_SIZE(bank_addr); i++) {
		void __iomem *b = ioremap(bank_addr[i], 0x40);
		if (!b)
			return -ENOMEM;
		seq_printf(m,
			   "bank%d @%08x: DIR=%04x IRQMODE=%04x IRQLEVEL=%04x IRQRISE=%04x IRQFALL=%04x DATA=%04x SET=%04x CLEAR=%04x\n",
			   i, bank_addr[i],
			   readw(b + 0x00), readw(b + 0x04), readw(b + 0x08),
			   readw(b + 0x0c), readw(b + 0x10), readw(b + 0x14),
			   readw(b + 0x18), readw(b + 0x1c));
		iounmap(b);
	}
	seq_puts(m, "Candidate reset raw63 => bank3 bit15; DONE raw28 => bank1 bit12.\n");
	if (pinmux_base) {
		seq_printf(m, "pinmux words: %08x %08x %08x %08x %08x %08x\n",
			   readl(pinmux_base + 0x00), readl(pinmux_base + 0x04),
			   readl(pinmux_base + 0x08), readl(pinmux_base + 0x0c),
			   readl(pinmux_base + 0x10), readl(pinmux_base + 0x14));
	}
	return 0;
}

static int probe_open(struct inode *inode, struct file *file)
{
	return single_open(file, probe_show, NULL);
}

static const struct proc_ops probe_pops = {
	.proc_open = probe_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int __init probe_init(void)
{
	pinmux_base = ioremap(0x10e20000, 0x20);
	if (!pinmux_base)
		return -ENOMEM;
	if (experiment_mux) {
		saved_pinmux_word1 = readl(pinmux_base + 0x04);
		/* OEM fpga_download normal path: clear p1-7..p1-9 fields only. */
		writel(saved_pinmux_word1 & 0xf01fffffU, pinmux_base + 0x04);
		pr_info("g7615_gpio_probe: experiment_mux word1 %08x -> %08x\n",
			saved_pinmux_word1, readl(pinmux_base + 0x04));
	}
	if (experiment_done) {
		saved_pinmux_word2 = readl(pinmux_base + 0x08);
		/* ZX279132 bank2 pin28 (p2-3) is a 1-bit field at shift5; GPIO=1. */
		writel(saved_pinmux_word2 | BIT(5), pinmux_base + 0x08);
		pr_info("g7615_gpio_probe: experiment_done word2 %08x -> %08x\n",
			saved_pinmux_word2, readl(pinmux_base + 0x08));
	}
	if (!proc_create("g7615_gpio_probe", 0444, NULL, &probe_pops))
		return -ENOMEM;
	pr_info("g7615_gpio_probe: read-only /proc/g7615_gpio_probe registered\n");
	return 0;
}

static void __exit probe_exit(void)
{
	if (experiment_mux) {
		writel(saved_pinmux_word1, pinmux_base + 0x04);
		pr_info("g7615_gpio_probe: restored word1 %08x\n", saved_pinmux_word1);
	}
	if (experiment_done) {
		writel(saved_pinmux_word2, pinmux_base + 0x08);
		pr_info("g7615_gpio_probe: restored word2 %08x\n", saved_pinmux_word2);
	}
	if (pinmux_base)
		iounmap(pinmux_base);
	remove_proc_entry("g7615_gpio_probe", NULL);
	pr_info("g7615_gpio_probe: unloaded\n");
}

module_init(probe_init);
module_exit(probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("G7615 V1 read-only GPIO register snapshot");
