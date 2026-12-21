// SPDX-License-Identifier: GPL-2.0-only
/* KING6818 2G SD firmware, 24 MHz input, one shared CPU PLL.
 * Nexell 4.4 clk-s5pxx18-pll and S5P6818 manual 4.9.1.1, 4.9.1.4.
 * Voltage limits are specific to the measured IDS=11 RO=100 sample.
 */
#include <linux/bitrev.h>
#include <linux/cpufreq.h>
#include <linux/i2c-algo-bit.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/thermal.h>

#define PLL1 0x0c
#define NORMAL BIT(28)
#define POWER_DOWN BIT(29)
#define SCL BIT(15)
#define SDA BIT(16)
#define ARM_1200 30 /* DCDC2: 600 mV + 20 mV per step */
#define ARM_1500 31 /* 1.5 GHz at 1.22 V (IDS=11 RO=100 sample) */

static void __iomem *clk;
#ifdef CONFIG_KING6818_OC_1500
static unsigned int max_mhz = 1500;
#else
static unsigned int max_mhz = 1400;
#endif
module_param(max_mhz, uint, 0444);
MODULE_PARM_DESC(max_mhz, "KING6818 maximum in MHz (1200, 1400 or 1500)");
static bool lab;
module_param(lab, bool, 0400);
MODULE_PARM_DESC(lab, "Allow temporary ASV group 1 voltage tests via boost");

static void set_line(void __iomem *gpio, u32 mask, int release)
{
	u32 oe = readl(gpio + 4);

	writel(release ? oe & ~mask : oe | mask, gpio + 4);
}

static void set_scl(void *data, int high)
{
	set_line(data, SCL, high);
}

static void set_sda(void *data, int high)
{
	set_line(data, SDA, high);
}

static int get_scl(void *data)
{
	return !!(readl(data + 0x18) & SCL);
}

static int get_sda(void *data)
{
	return !!(readl(data + 0x18) & SDA);
}

static struct i2c_algo_bit_data lines = {
	.setsda = set_sda, .setscl = set_scl,
	.getsda = get_sda, .getscl = get_scl,
	.udelay = 6, .timeout = HZ / 10,
};

static struct i2c_adapter bus = {
	.owner = THIS_MODULE,
	.name = "KING6818 AXP228",
	.algo_data = &lines,
};

static int axp_read(u8 reg)
{
	union i2c_smbus_data val;
	int ret = i2c_smbus_xfer(&bus, 0x34, 0, I2C_SMBUS_READ, reg,
				 I2C_SMBUS_BYTE_DATA, &val);

	return ret ? ret : val.byte;
}

static ssize_t dcdc2_mv_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	int code = axp_read(0x22);

	if (code < 0)
		return code;
	return sysfs_emit(buf, "%d\n", 600 + (code & 63) * 20);
}
static DEVICE_ATTR_RO(dcdc2_mv);

static int rail(u8 code)
{
	union i2c_smbus_data data = { .byte = code };
	int old = axp_read(0x22);
	int ret;

	if (old == code)
		return 0;
	if (old < ARM_1200 || old > 34 || code < ARM_1200 || code > 34)
		return -EIO;
	ret = i2c_smbus_xfer(&bus, 0x34, 0, I2C_SMBUS_WRITE, 0x22,
			     I2C_SMBUS_BYTE_DATA, &data);
	usleep_range(2000, 2500);
	if (ret || axp_read(0x22) != code || axp_read(0x22) != code)
		return -EIO;
	pr_debug("king6818: DCDC2 readback %u mV\n", 600 + code * 20);
	return 0;
}

static int update_pll(u32 word)
{
	u32 busy;

	writel(word, clk + PLL1);
	writel(BIT(1), clk);
	return readl_poll_timeout_atomic(clk, busy, !(busy & BIT(31)), 1, 2000);
}

static int set_pll(unsigned int khz)
{
	/* S5P6818 PLL0/1 uses P=6,S=0 above 1.2 GHz. */
	u32 p = khz > 1200000 ? 6 : 3;
	u32 s = khz > 1200000 ? 0 : (khz < 600000 ? 2 : 1);
	u32 m = khz / (s == 2 ? 2000 : 4000);
	u32 pms = (p << 18) | (m << 8) | s;
	unsigned long flags;
	int ret;

	local_irq_save(flags);
	ret = update_pll(readl(clk + PLL1) & ~NORMAL);
	if (!ret)
		ret = update_pll(pms | POWER_DOWN);
	if (!ret) {
		udelay(10);
		ret = update_pll(pms);
	}
	if (!ret) {
		udelay(100);
		ret = update_pll(pms | NORMAL);
	}
	local_irq_restore(flags);
	return ret;
}

static unsigned int get_rate(unsigned int cpu)
{
	u32 v = readl(clk + PLL1);
	u32 p = (v >> 18) & 63;
	u32 m = (v >> 8) & 1023;
	u32 s = v & 255;

	if (!p || s > 6 || !(v & NORMAL) || (v & POWER_DOWN))
		return 0;
	return 24000 * m / (p << s);
}

static struct cpufreq_frequency_table rates[13];

/* Use a monotonic rail. Keep the boot voltage through 1400 MHz on the
 * tested OC sample. Stock builds use the original ASV voltages.
 */
static u8 voltage_code(unsigned int khz)
{
	if (max_mhz == 1500)
		return khz == 1500000 ? ARM_1500 : ARM_1200;
	return khz == 1400000 ? 34 : khz == 1300000 ? 32 : ARM_1200;
}

static int target(struct cpufreq_policy *policy, unsigned int index)
{
	unsigned int f = rates[index].frequency;
	unsigned int old = get_rate(0);
	u8 code = voltage_code(f);
	int ret;

	if (!old)
		return -EIO;
	if (f > old && f > 1200000) {
		struct thermal_zone_device *tz = thermal_zone_get_zone_by_name("cpu0-thermal");
		int temp;

		if (IS_ERR(tz) || thermal_zone_get_temp(tz, &temp) ||
		    temp <= 0 || temp >= 60000)
			return -EAGAIN;
	}
	if (f > old && f > 1200000 && rail(code))
		return -EIO;
	ret = set_pll(f);
	if (ret || get_rate(0) != f)
		return -EIO;
	if (old > 1200000 && f < old && rail(code))
		pr_err("king6818: failed to restore DCDC2 after downclock\n");
	return 0;
}

static int king_init(struct cpufreq_policy *policy)
{
	cpufreq_generic_init(policy, rates, 5000000);
	return 0;
}

static struct cpufreq_driver king_driver = {
	.name = "king6818",
	.flags = CPUFREQ_IS_COOLING_DEV | CPUFREQ_NEED_INITIAL_FREQ_CHECK,
	.init = king_init,
	.verify = cpufreq_generic_frequency_table_verify,
	.get = get_rate,
	.target_index = target,
	.set_boost = cpufreq_boost_set_sw,
};

static void king_restore(void)
{
	if (!set_pll(800000) && get_rate(0) == 800000 && rail(ARM_1200))
		pr_err("king6818: DCDC2 restore failed\n");
}

static int king_probe(struct platform_device *pdev)
{
	void __iomem *gpio, *uart, *sd, *ecid;
	u32 bin, fused;
	int i, ret;

	if (max_mhz != 1200 && max_mhz != 1400 &&
	    !(IS_ENABLED(CONFIG_KING6818_OC_1500) && max_mhz == 1500))
		return -EINVAL;
	/* Same IDS/RO bit order as nxp_cpu_id_ecid and s5p6818-cpufreq.h. */
	ecid = ioremap(0xc0067000, 12);
	if (!ecid)
		return -ENOMEM;
	bin = readl(ecid + 4);
	fused = readl(ecid + 8) & 1;
	iounmap(ecid);
	if (fused || bitrev8(bin >> 16) != 11 || bitrev8(bin >> 24) != 100)
		return dev_err_probe(&pdev->dev, -ENODEV, "untested ASV sample\n");

	clk = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	gpio = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(gpio))
		return PTR_ERR(gpio);
	uart = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(uart))
		return PTR_ERR(uart);
	if (readl(clk + 8) != 0x100cc801 || get_rate(0) != 800000 ||
	    readl(clk + 0x20) != 0x601 || readl(clk + 0x3c) != 0x601)
		return -EINVAL;
	sd = ioremap(device_property_read_bool(&pdev->dev, "king,emmc-boot") ?
		     0xc00cd004 : 0xc00c5004, 4);
	if (!sd)
		return -ENOMEM;
	ret = readl(sd) == 0x60 ? 0 : -EINVAL;
	iounmap(sd);
	if (ret)
		return dev_err_probe(&pdev->dev, ret, "boot MMC must use PLL0/4\n");
	if (readl(uart + 4) == 0x1e4)
		writel(0x1e0, uart + 4);
	if (readl(uart + 4) != 0x1e0)
		return -EINVAL;

	/* Firmware muxes C15/C16 to GPIO. Drive low or release, never high. */
	if ((readl(gpio + 0x20) >> 30) != 1 || (readl(gpio + 0x24) & 3) != 1 ||
	    (readl(gpio + 4) & (SCL | SDA)) || !get_scl(gpio) || !get_sda(gpio))
		return -EBUSY;
	writel(readl(gpio) & ~(SCL | SDA), gpio);
	lines.data = gpio;
	bus.dev.parent = &pdev->dev;
	ret = i2c_bit_add_bus(&bus);
	if (ret)
		return ret;
	if (axp_read(3) != 6 || axp_read(0x22) != ARM_1200 || axp_read(0x22) != ARM_1200) {
		i2c_del_adapter(&bus);
		return dev_err_probe(&pdev->dev, -EIO, "expected AXP228 DCDC2 1200 mV\n");
	}
	dev_info(&pdev->dev, "AXP228 DCDC2 1200 mV, PLL1 800 MHz, lab=%d, max=%u\n",
		 lab, max_mhz);
	for (i = 0; i <= (max_mhz - 400) / 100; i++) {
		rates[i].frequency = 400000 + i * 100000;
		rates[i].flags = (lab && i >= 9) || i >= 11 ? CPUFREQ_BOOST_FREQ : 0;
	}
	rates[i].frequency = CPUFREQ_TABLE_END;
	ret = device_create_file(&pdev->dev, &dev_attr_dcdc2_mv);
	if (!ret) {
		/* Keep boost off until userspace has confirmed network startup. */
		king_driver.boost_enabled = false;
		ret = cpufreq_register_driver(&king_driver);
		if (ret)
			device_remove_file(&pdev->dev, &dev_attr_dcdc2_mv);
	}
	if (ret) {
		i2c_del_adapter(&bus);
		return ret;
	}
	return 0;
}

static void king_remove(struct platform_device *pdev)
{
	device_remove_file(&pdev->dev, &dev_attr_dcdc2_mv);
	cpufreq_unregister_driver(&king_driver);
	king_restore();
	i2c_del_adapter(&bus);
}

static const struct of_device_id king_ids[] = {
	{ .compatible = "king,king6818-cpufreq" },
	{}
};
MODULE_DEVICE_TABLE(of, king_ids);

static struct platform_driver king_cpu = {
	.driver = { .name = "king6818-cpufreq", .of_match_table = king_ids },
	.probe = king_probe,
	.remove = king_remove,
};
module_platform_driver(king_cpu);
MODULE_DESCRIPTION("KING6818 shared CPU PLL1 and board supply checks");
MODULE_LICENSE("GPL");
