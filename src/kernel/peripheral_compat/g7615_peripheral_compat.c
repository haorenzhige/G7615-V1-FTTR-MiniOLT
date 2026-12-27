// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal /dev/peripheral compatibility shim for the original ARM32
 * xpondrvARM32.bin mini-OLT SDK on ZWRT 7.3.
 *
 * Implements only the two miniolt SPI register commands:
 *   ioctl 0x35: read  one 32-bit big-endian register through SSP0 (spi1.0)
 *   ioctl 0x36: write one 32-bit big-endian register through SSP0 (spi1.0)
 * Every other peripheral command returns -ENOSYS and is logged, so this shim
 * cannot silently perform unrelated board GPIO/CPLD operations.
 */
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/spi/spi.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#define PERIPH_REQ_LEN 16
#define PERIPH_IOC_READ 0x35
#define PERIPH_IOC_WRITE 0x36
#define PERIPH_IOC_HEARTBEAT 0x39
#define PERIPH_TX_CFG_RAW 0x4400
#define PERIPH_TX_CFG_SAFE_OFF 0x00000005

static char *spi_dev_name = "spi1.0";
module_param(spi_dev_name, charp, 0444);
static uint spi_speed_hz = 1000000;
module_param(spi_speed_hz, uint, 0644);
static int allow_writes = 1;
module_param(allow_writes, int, 0644);
MODULE_PARM_DESC(allow_writes, "0 = accept write ioctls but do not put them on SPI (dry run)");
static int trace_limit = 64;
module_param(trace_limit, int, 0644);
MODULE_PARM_DESC(trace_limit, "number of read/write operations to print to kmsg");
static uint lease_ms = 5000;
module_param(lease_ms, uint, 0644);
MODULE_PARM_DESC(lease_ms, "if nonzero and txen is written at raw0x4400, auto-write safe off unless ioctl 0x39 heartbeats arrive within this window");

static DEFINE_MUTEX(periph_lock);
static struct spi_device *periph_spi;
static unsigned int read_count, write_count, dropped_writes, unknown_count, trace_count;
static bool tx_guard_armed;
static unsigned long tx_last_heartbeat;
static unsigned int tx_guard_trips;
static struct delayed_work tx_guard_work;

struct spi_match_ctx {
	const char *name;
	struct spi_device *spi;
};

static int periph_spi_match(struct device *dev, void *data)
{
	struct spi_match_ctx *ctx = data;

	if (strcmp(dev_name(dev), ctx->name) != 0)
		return 0;
	ctx->spi = to_spi_device(dev);
	get_device(dev);
	return 1;
}

static int periph_spi_xfer(struct spi_device *spi, const u8 *tx, u8 *rx)
{
	struct spi_transfer xfer = {
		.tx_buf = tx,
		.rx_buf = rx,
		.len = 7,
		.speed_hz = spi_speed_hz,
		.bits_per_word = 8,
	};
	struct spi_message msg;
	int ret;

	spi_message_init(&msg);
	spi_message_add_tail(&xfer, &msg);
	ret = spi_sync(spi, &msg);
	return ret;
}

static int periph_spi_write_raw(struct spi_device *spi, u32 addr, u32 val)
{
	u8 tx[8] = { 0 }, rx[8] = { 0 };

	tx[0] = 0x80 | ((addr >> 8) & 0x7f);
	tx[1] = addr & 0xff;
	tx[2] = val >> 24;
	tx[3] = val >> 16;
	tx[4] = val >> 8;
	tx[5] = val;
	tx[6] = 0;
	return periph_spi_xfer(spi, tx, rx);
}

static void tx_guard_workfn(struct work_struct *work)
{
	u32 addr = PERIPH_TX_CFG_RAW;
	u32 safe_off = PERIPH_TX_CFG_SAFE_OFF;

	mutex_lock(&periph_lock);
	if (!tx_guard_armed) {
		mutex_unlock(&periph_lock);
		return;
	}
	if (time_before(jiffies, tx_last_heartbeat +
			msecs_to_jiffies(lease_ms))) {
		unsigned long left = tx_last_heartbeat +
			msecs_to_jiffies(lease_ms) - jiffies;

		schedule_delayed_work(&tx_guard_work, left);
		mutex_unlock(&periph_lock);
		return;
	}
	if (periph_spi)
		(void)periph_spi_write_raw(periph_spi, addr, safe_off);
	tx_guard_armed = false;
	tx_guard_trips++;
	pr_warn("g7615_peripheral_compat: TX SAFETY LEASE EXPIRED after %u ms; forced raw0x%04x=0x%08x (trips=%u)\n",
		lease_ms, addr, safe_off, tx_guard_trips);
	mutex_unlock(&periph_lock);
}

static long periph_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	u8 req[PERIPH_REQ_LEN], tx[8] = { 0 }, rx[8] = { 0 };
	struct spi_device *spi;
	int ret;

	if (cmd == PERIPH_IOC_HEARTBEAT) {
		mutex_lock(&periph_lock);
		tx_last_heartbeat = jiffies;
		mutex_unlock(&periph_lock);
		return 0;
	}
	if (cmd != PERIPH_IOC_READ && cmd != PERIPH_IOC_WRITE) {
		u8 peek[32];

		if (unknown_count++ < 16) {
			if (!copy_from_user(peek, (void __user *)arg, sizeof(peek)))
				pr_warn("g7615_peripheral_compat: unsupported ioctl 0x%x arg=0x%lx bytes=%*ph (count=%u)\n",
					cmd, arg, (int)sizeof(peek), peek, unknown_count);
			else
				pr_warn("g7615_peripheral_compat: unsupported ioctl 0x%x arg=0x%lx unreadable (count=%u)\n",
					cmd, arg, unknown_count);
		}
		return -ENOSYS;
	}
	if (copy_from_user(req, (void __user *)arg, PERIPH_REQ_LEN))
		return -EFAULT;
	if (!periph_spi)
		return -ENODEV;

	mutex_lock(&periph_lock);
	spi = periph_spi;
	if (cmd == PERIPH_IOC_READ) {
		u32 val;

		tx[0] = req[2] & 0x7f;
		tx[1] = req[3];
		tx[2] = 0;
		ret = periph_spi_xfer(spi, tx, rx);
		if (!ret) {
			val = ((u32)rx[3] << 24) | ((u32)rx[4] << 16) |
			      ((u32)rx[5] << 8) | rx[6];
			req[0] = 0;
			req[1] = 0;
			memcpy(req + 12, &val, sizeof(val));
			read_count++;
			if (trace_count++ < trace_limit)
				pr_info("g7615_peripheral_compat: RD raw=0x%04x -> 0x%08x\n",
					((u32)tx[0] << 8) | tx[1], val);
		}
	} else {
		u32 val = ((u32)req[4] << 24) | ((u32)req[5] << 16) |
			  ((u32)req[6] << 8) | req[7];

		tx[0] = req[2] | 0x80;
		tx[1] = req[3];
		memcpy(tx + 2, req + 4, 4);
		tx[6] = 0;
		if (!allow_writes) {
			ret = 0;
			dropped_writes++;
			pr_info("g7615_peripheral_compat: WR-DROPPED raw=0x%04x val=0x%08x\n",
				((u32)tx[0] & 0x7f) << 8 | tx[1], val);
		} else {
			ret = periph_spi_xfer(spi, tx, rx);
			if (!ret && trace_count++ < trace_limit)
				pr_info("g7615_peripheral_compat: WR raw=0x%04x val=0x%08x\n",
					((u32)tx[0] & 0x7f) << 8 | tx[1], val);
		}
		if (!ret) {
			u32 addr = ((u32)(tx[0] & 0x7f) << 8) | tx[1];
			u32 val = ((u32)tx[2] << 24) | ((u32)tx[3] << 16) |
				  ((u32)tx[4] << 8) | tx[5];

			req[0] = 0;
			req[1] = 0;
			write_count++;
			if (addr == PERIPH_TX_CFG_RAW) {
				if (val & 0x2) {
					if (lease_ms) {
						tx_guard_armed = true;
						tx_last_heartbeat = jiffies;
						schedule_delayed_work(&tx_guard_work,
								      msecs_to_jiffies(lease_ms));
					}
				} else {
					tx_guard_armed = false;
				}
			}
		}
	}
	mutex_unlock(&periph_lock);
	if (!ret) {
		if (copy_to_user((void __user *)arg, req, PERIPH_REQ_LEN))
			return -EFAULT;
	}
	return ret;
}

static int periph_open(struct inode *inode, struct file *file)
{
	return 0;
}

static int periph_release(struct inode *inode, struct file *file)
{
	return 0;
}

static const struct file_operations periph_fops = {
	.owner = THIS_MODULE,
	.open = periph_open,
	.release = periph_release,
	.unlocked_ioctl = periph_ioctl,
	.compat_ioctl = periph_ioctl,
	.llseek = noop_llseek,
};

static struct miscdevice periph_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "peripheral",
	.fops = &periph_fops,
	.mode = 0600,
};

static int __init periph_init(void)
{
	struct spi_match_ctx ctx = { .name = spi_dev_name };
	int ret;

	bus_for_each_dev(&spi_bus_type, NULL, &ctx, periph_spi_match);
	if (!ctx.spi) {
		pr_err("g7615_peripheral_compat: SPI device %s not found\n", spi_dev_name);
		return -ENODEV;
	}
	periph_spi = ctx.spi;
	INIT_DELAYED_WORK(&tx_guard_work, tx_guard_workfn);
	tx_last_heartbeat = jiffies;
	ret = misc_register(&periph_misc);
	if (ret) {
		put_device(&periph_spi->dev);
		periph_spi = NULL;
		return ret;
	}
	pr_info("g7615_peripheral_compat: /dev/peripheral ready, SPI %s mode=0x%x max=%u Hz, using %u Hz allow_writes=%d trace_limit=%d\n",
		spi_dev_name, periph_spi->mode, periph_spi->max_speed_hz, spi_speed_hz,
		allow_writes, trace_limit);
	return 0;
}

static void __exit periph_exit(void)
{
	cancel_delayed_work_sync(&tx_guard_work);
	if (tx_guard_armed && periph_spi) {
		mutex_lock(&periph_lock);
		(void)periph_spi_write_raw(periph_spi, PERIPH_TX_CFG_RAW,
					   PERIPH_TX_CFG_SAFE_OFF);
		tx_guard_armed = false;
		mutex_unlock(&periph_lock);
		pr_warn("g7615_peripheral_compat: module unload forced raw0x4400=0x00000005\n");
	}
	misc_deregister(&periph_misc);
	if (periph_spi) {
		put_device(&periph_spi->dev);
		periph_spi = NULL;
	}
	pr_info("g7615_peripheral_compat: unloaded reads=%u writes=%u dropped=%u unknown=%u tx_guard_trips=%u\n",
		read_count, write_count, dropped_writes, unknown_count, tx_guard_trips);
}

module_init(periph_init);
module_exit(periph_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("G7615 V1 /dev/peripheral miniolt SPI compatibility shim");
