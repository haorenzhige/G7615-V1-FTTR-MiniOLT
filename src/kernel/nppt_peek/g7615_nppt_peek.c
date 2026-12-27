// SPDX-License-Identifier: GPL-2.0
// Read-only NPPT/XMAC0 link diagnostics for the ZX279132 mini-OLT bring-up.
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>

#define NPPT_PHYS_BASE 0x19000000UL
#define NPPT_MAP_SIZE  0x200000UL

static int __init g7615_nppt_peek_init(void)
{
	void __iomem *base;
	u32 glb_link, xpcs0_sts, xmac0_tx, xmac0_rx, xmac0_duplex;

	base = ioremap(NPPT_PHYS_BASE, NPPT_MAP_SIZE);
	if (!base) {
		pr_err("g7615_nppt_peek: ioremap failed\n");
		return -ENOMEM;
	}

	glb_link = readl(base + 0x84);
	xpcs0_sts = readl(base + 0x90);
	xmac0_tx = readl(base + 0x140000);
	xmac0_rx = readl(base + 0x140010);
	xmac0_duplex = readl(base + 0x140500);

	pr_info("g7615_nppt_peek: GLB_LINK_STATUS(0x84)=0x%08x bit0(XMAC0)=%u bit1(XMAC1)=%u\n",
		glb_link, glb_link & BIT(0) ? 1U : 0U,
		glb_link & BIT(1) ? 1U : 0U);
	pr_info("g7615_nppt_peek: XPCS0_STATUS(0x90)=0x%08x XMAC0 TX_CTRL=0x%08x RX_CTRL=0x%08x DUPLEX=0x%08x\n",
		xpcs0_sts, xmac0_tx, xmac0_rx, xmac0_duplex);
	iounmap(base);
	return 0;
}

module_init(g7615_nppt_peek_init);
MODULE_DESCRIPTION("Read-only ZX279132 NPPT/XMAC0 mini-OLT link diagnostics");
MODULE_LICENSE("GPL");
