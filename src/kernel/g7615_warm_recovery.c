// SPDX-License-Identifier: GPL-2.0
/*
 * One-shot Syzygy SOBS v1.0 warm-recovery cookie writer for G7615 V1.
 * Reads /chosen/syzygy,warm-cookie (addr,size), writes SYZH/~SYZH to the
 * advertised reserved DDR scratch words, then returns.  A subsequent normal
 * warm reboot enters U-Boot Web Recovery once; U-Boot zeroes the cookie.
 * Touches only the advertised 32-byte volatile scratch region, never flash.
 */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>

#define SYZYGY_MAGIC 0x53595a48U

static int __init warm_init(void)
{
	struct device_node *np;
	const __be32 *prop;
	u32 addr, size;
	void __iomem *p;

	np = of_find_node_by_path("/chosen");
	if (!np)
		return -ENOENT;
	prop = of_get_property(np, "syzygy,warm-cookie", &size);
	if (!prop || size < 8) {
		of_node_put(np);
		return -EINVAL;
	}
	addr = be32_to_cpup(prop);
	size = be32_to_cpup(prop + 1);
	of_node_put(np);
	if (addr != 0x9fffff80 || size < 32) {
		pr_err("g7615_warm_recovery: unexpected cookie region %08x/%u\n",
		       addr, size);
		return -ERANGE;
	}
	p = ioremap(addr, 32);
	if (!p)
		return -ENOMEM;
	writel(SYZYGY_MAGIC, p + 0);
	writel(~SYZYGY_MAGIC, p + 4);
	writel(0, p + 8);
	writel(0, p + 12);
	/* Ensure writes reach the point of coherency before PSCI reset. */
	asm volatile("dsb sy" ::: "memory");
	iounmap(p);
	pr_info("g7615_warm_recovery: SYZH cookie armed at %08x; normal warm reboot enters Web Recovery once\n",
		addr);
	return 0;
}

static void __exit warm_exit(void)
{
	pr_info("g7615_warm_recovery: unloaded without reboot; cookie may still be armed until DDR reset\n");
}

module_init(warm_init);
module_exit(warm_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Syzygy warm-recovery cookie writer for G7615 V1");
