// SPDX-License-Identifier: GPL-2.0
/*
 * Experimental G7615 V1 XC7A100T slave-serial bit-bang loader.
 *
 * Reconstructed from fpga_download.ko debugsw==1 path:
 *   bank1 SET/CLEAR bit6 (p1-7/raw22) = DIN
 *   bank1 SET/CLEAR bit8 (p1-9/raw24) = CCLK, idle low
 *   bytes MSB first, clock pulsed high then low for each bit
 *   bank3 bit15 (raw63/p4-7) reset high-low-high, 10 ms each
 *
 * Only run on the RAM-booted test image. Never writes flash.
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/vmalloc.h>

static int do_load;
module_param(do_load, int, 0444);
MODULE_PARM_DESC(do_load, "set to 1 to execute the bitstream load at insmod");
/* G7615 V1 (Xilinx XC7A100T) was empirically configured by the OEM "zg"
 * image; fpga_firmware.bin did not assert DONE on this unit. */
static char *fw_path = "/lib/firmware/fpga_firmware_zg.bin";
module_param(fw_path, charp, 0444);

#define BANK1_PHYS 0x10d10040U
#define BANK3_PHYS 0x10d100c0U
#define GPIO_DATA 0x14
#define GPIO_SET  0x18
#define GPIO_CLEAR 0x1c
#define DIN_BIT   BIT(6)
#define CCLK_BIT  BIT(8)
#define RESET_BIT BIT(15)

static void set_bit6(void __iomem *b, u32 bit, bool high)
{
	u32 off = high ? GPIO_SET : GPIO_CLEAR;
	writel(readl(b + off) | bit, b + off);
}

static int __init bb_init(void)
{
	struct file *filp;
	u8 *buf;
	ssize_t n;
	loff_t pos = 0;
	void __iomem *b1, *b3;
	u32 before1, before3, after1, after3;
	unsigned int i, j;
	int done;

	if (!do_load)
		return -EINVAL;
	b1 = ioremap(BANK1_PHYS, 0x40);
	b3 = ioremap(BANK3_PHYS, 0x40);
	if (!b1 || !b3) {
		if (b1) iounmap(b1);
		if (b3) iounmap(b3);
		return -ENOMEM;
	}
	buf = vmalloc(0x800000);
	if (!buf) {
		iounmap(b1); iounmap(b3);
		return -ENOMEM;
	}
	filp = filp_open(fw_path, O_RDONLY, 0);
	if (IS_ERR(filp)) {
		pr_err("g7615_bitbang: open %s failed %ld\n", fw_path, PTR_ERR(filp));
		vfree(buf); iounmap(b1); iounmap(b3);
		return PTR_ERR(filp);
	}
	n = kernel_read(filp, buf, 0x800000, &pos);
	filp_close(filp, NULL);
	if (n <= 0 || n > 0x800000) {
		pr_err("g7615_bitbang: read failed n=%zd\n", n);
		vfree(buf); iounmap(b1); iounmap(b3);
		return -EIO;
	}
	before1 = readl(b1 + GPIO_DATA) & 0xffff;
	before3 = readl(b3 + GPIO_DATA) & 0xffff;
	pr_info("g7615_bitbang: start len=%zd bank1 DATA=%04x DIR=%08x bank3 DATA=%04x DIR=%08x\n",
		n, before1, readl(b1), before3, readl(b3));

	/* Reset FPGA: high -> low -> high, each 10 ms, matching OEM module. */
	set_bit6(b3, RESET_BIT, true);
	msleep(10);
	set_bit6(b3, RESET_BIT, false);
	msleep(10);
	set_bit6(b3, RESET_BIT, true);
	/* OEM reads the 3.8 MB firmware after releasing PROGRAM_B; allow the
	 * FPGA initialization phase some extra margin before the first CCLK. */
	msleep(100);

	/* Idle clock low, data high (OEM: zte_gpio_set_value(24,0) clears bit8). */
	set_bit6(b1, CCLK_BIT, false);
	set_bit6(b1, DIN_BIT, true);
	dsb(sy);

	for (i = 0; i < n; i++) {
		u8 v = buf[i];
		for (j = 0; j < 8; j++) {
			bool one = (v >> (7 - j)) & 1;
			set_bit6(b1, DIN_BIT, one);
			/* CCLK rising edge: FPGA samples DIN. */
			set_bit6(b1, CCLK_BIT, true);
			dsb(sy);
			/* CCLK falling edge. */
			set_bit6(b1, CCLK_BIT, false);
			dsb(sy);
		}
		if ((i + 1) % 1048576 == 0)
			cond_resched();
	}
	msleep(10);
	after1 = readl(b1 + GPIO_DATA) & 0xffff;
	after3 = readl(b3 + GPIO_DATA) & 0xffff;
	done = !!(after1 & BIT(12));
	pr_info("g7615_bitbang: done len=%u bank1 DATA=%04x (before %04x) DONEbit12=%d bank3 DATA=%04x (before %04x)\n",
		i, after1, before1, done, after3, before3);
	vfree(buf);
	iounmap(b1); iounmap(b3);
	return done ? 0 : -EIO;
}

static void __exit bb_exit(void)
{
	pr_info("g7615_bitbang: unloaded\n");
}
module_init(bb_init);
module_exit(bb_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Experimental G7615 V1 FPGA slave-serial bit-bang loader");
