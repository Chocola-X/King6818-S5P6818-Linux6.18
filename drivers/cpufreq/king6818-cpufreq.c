// SPDX-License-Identifier: GPL-2.0-only
/* KING6818 2G firmware, 24 MHz input, one shared CPU PLL.
 * Nexell 4.4 clk-s5pxx18-pll and S5P6818 manual 4.9.1.1, 4.9.1.4.
 * Voltage limits are specific to the measured IDS=11 RO=100 sample.
 */
#include <linux/bitrev.h>
#include <linux/clk.h>
#include <linux/cpufreq.h>
#include <linux/regulator/consumer.h>
#include <linux/nvmem-consumer.h>
#include <linux/of.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/thermal.h>

#include <dt-bindings/clock/nexell,s5p6818-clkpwr.h>

#define PLL1 0x0c
#define NORMAL BIT(28)
#define POWER_DOWN BIT(29)

static void __iomem *clk;
static struct clk *cpu_pll;
#ifdef CONFIG_KING6818_OC_1500
static unsigned int max_mhz = 1500;
#else
static unsigned int max_mhz = 1400;
#endif
module_param(max_mhz, uint, 0444);
MODULE_PARM_DESC(max_mhz, "KING6818 maximum in MHz (1200, 1400 or 1500)");
static bool overclock;
module_param(overclock, bool, 0444);
MODULE_PARM_DESC(overclock, "Start with 1500 MHz boost enabled (default off)");
static bool lab;
module_param(lab, bool, 0400);
MODULE_PARM_DESC(lab, "Allow temporary ASV group 1 voltage tests via boost");

static struct regulator *cpu_supply;

static ssize_t dcdc2_mv_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	int uv = regulator_get_voltage(cpu_supply);

	if (uv < 0)
		return uv;
	return sysfs_emit(buf, "%d\n", uv / 1000);
}
static DEVICE_ATTR_RO(dcdc2_mv);

static int rail(int uv)
{
	int old = regulator_get_voltage(cpu_supply);
	int ret;

	if (old < 0)
		return old;
	if (old < 1200000 || old > 1280000 || uv < 1200000 || uv > 1280000)
		return -EIO;
	if (old == uv)
		return 0;

	ret = regulator_set_voltage(cpu_supply, uv, uv);
	if (ret)
		return ret;
	usleep_range(2000, 2500);
	if (regulator_get_voltage(cpu_supply) != uv ||
	    regulator_get_voltage(cpu_supply) != uv)
		return -EIO;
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

	/* Refresh the read-only CCF view and both cluster divider chains. */
	if (clk_get_rate(cpu_pll) != khz * 1000UL)
		return -EIO;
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
static int voltage_uv(unsigned int khz)
{
	if (max_mhz == 1500)
		return khz == 1500000 ? 1220000 : 1200000;
	return khz == 1400000 ? 1280000 : khz == 1300000 ? 1240000 : 1200000;
}

static int target(struct cpufreq_policy *policy, unsigned int index)
{
	unsigned int f = rates[index].frequency;
	unsigned int old = get_rate(0);
	int uv = voltage_uv(f);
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
	if (f > old && f > 1200000 && rail(uv))
		return -EIO;
	ret = set_pll(f);
	if (ret || get_rate(0) != f)
		return -EIO;
	if (old > 1200000 && f < old && rail(uv))
		pr_err("king6818: failed to restore DCDC2 after downclock\n");
	return 0;
}

static int king_init(struct cpufreq_policy *policy)
{
	cpufreq_generic_init(policy, rates, 5000000);
	policy->suspend_freq = 800000;
	return 0;
}

static struct cpufreq_driver king_driver = {
	.name = "king6818",
	.flags = CPUFREQ_IS_COOLING_DEV | CPUFREQ_NEED_INITIAL_FREQ_CHECK,
	.init = king_init,
	.verify = cpufreq_generic_frequency_table_verify,
	.get = get_rate,
	.target_index = target,
	.suspend = cpufreq_generic_suspend,
	.set_boost = cpufreq_boost_set_sw,
};

static void king_restore(void)
{
	if (!set_pll(800000) && get_rate(0) == 800000 && rail(1200000))
		pr_err("king6818: DCDC2 restore failed\n");
}

static void king_clk_put(void *data)
{
	clk_put(data);
}

/* Nexell 4.4 s5p6818-cpufreq.h. Both fuse fields are bit-reversed. */
static int king_asv_level(u32 bin, u32 fuse)
{
	static const u8 ids_limit[] = { 6, 15, 38, 78 };
	static const u8 ro_limit[] = { 90, 130, 170, 200 };
	u8 ids = bitrev8(bin >> 16), ro = bitrev8(bin >> 24);
	int i;

	if (fuse == U32_MAX)
		return -EINVAL;
	if (fuse & BIT(0)) {
		int group = bitrev8(fuse & 0xf0);
		int shift = bitrev8(fuse & 0x0e) >> 4;
		int level = max(group - shift, 0);

		return level <= ARRAY_SIZE(ids_limit) ? level : -EINVAL;
	}
	if (!ids || !ro || ids == U8_MAX || ro == U8_MAX)
		return -EINVAL;

	/* The slower of IDS and RO determines the voltage table. */
	for (i = 0; i < ARRAY_SIZE(ids_limit); i++)
		if (ids <= ids_limit[i] || ro <= ro_limit[i])
			break;
	return i;
}

static int king_probe(struct platform_device *pdev)
{
	struct of_phandle_args spec = {
		.np = pdev->dev.of_node,
		.args_count = 1,
		.args = { S5P6818_PLL1 },
	};
	void __iomem *uart, *sd, *ecid;
	u32 bin, fuse;
	unsigned int limit = max_mhz;
	int i, level, ret;

	if (max_mhz != 1200 && max_mhz != 1400 &&
	    !(IS_ENABLED(CONFIG_KING6818_OC_1500) && max_mhz == 1500))
		return -EINVAL;
	/* The default governor may immediately request a thermally gated OPP. */
	if (IS_ERR(thermal_zone_get_zone_by_name("cpu0-thermal")))
		return -EPROBE_DEFER;

	/* Same IDS/RO bit order as nxp_cpu_id_ecid and s5p6818-cpufreq.h. */
	if (device_property_present(&pdev->dev, "nvmem-cells")) {
		u64 asv;

		ret = nvmem_cell_read_u64(&pdev->dev, "asv", &asv);
		if (ret)
			return dev_err_probe(&pdev->dev, ret, "ASV cell unavailable\n");
		bin = lower_32_bits(asv);
		fuse = upper_32_bits(asv);
	} else {
		/* Compatibility with the original SD and eMMC device trees. */
		ecid = ioremap(0xc0067000, 12);
		if (!ecid)
			return -ENOMEM;
		bin = readl(ecid + 4);
		fuse = readl(ecid + 8);
		iounmap(ecid);
	}
	level = king_asv_level(bin, fuse);
	if (level < 0)
		return dev_err_probe(&pdev->dev, level, "invalid ASV data\n");
	if ((fuse & BIT(0)) || bitrev8(bin >> 16) != 11 || bitrev8(bin >> 24) != 100) {
		/*
		 * At 1.20 V, level 0 needs 1.225 V for 1200 MHz but only
		 * 1.175 V for 1100 MHz. Never raise the rail or expose boost
		 * for other samples, even if the bootloader requests it.
		 */
		limit = level ? 1200 : 1100;
		if (lab)
			return dev_err_probe(&pdev->dev, -EINVAL, "lab mode unavailable\n");
	}
	dev_info(&pdev->dev, "ASV level %d, limit %u MHz\n", level, limit);

	cpu_pll = of_clk_get_from_provider(&spec);
	if (IS_ERR(cpu_pll))
		return dev_err_probe(&pdev->dev, PTR_ERR(cpu_pll), "PLL1 unavailable\n");
	ret = devm_add_action_or_reset(&pdev->dev, king_clk_put, cpu_pll);
	if (ret)
		return ret;

	clk = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	uart = devm_platform_ioremap_resource(pdev, 1);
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

	/* Never accept a dummy regulator for the shared CPU rail. */
	cpu_supply = devm_regulator_get_optional(&pdev->dev, "cpu");
	if (IS_ERR(cpu_supply))
		return dev_err_probe(&pdev->dev, PTR_ERR(cpu_supply),
				     "CPU supply unavailable\n");
	/*
	 * RESET can leave DCDC2 at the sample's boost voltage while firmware
	 * has already restored both clusters to the verified 800 MHz state.
	 */
	if (regulator_is_enabled(cpu_supply) > 0 &&
	    regulator_get_voltage(cpu_supply) == 1220000 &&
	    regulator_get_voltage(cpu_supply) == 1220000) {
		ret = rail(1200000);
		if (ret)
			return dev_err_probe(&pdev->dev, ret, "cannot restore DCDC2\n");
	}
	if (regulator_is_enabled(cpu_supply) <= 0 ||
	    regulator_get_voltage(cpu_supply) != 1200000 ||
	    regulator_get_voltage(cpu_supply) != 1200000)
		return dev_err_probe(&pdev->dev, -EIO, "expected AXP228 DCDC2 1200 mV\n");
	dev_info(&pdev->dev, "AXP228 DCDC2 1200 mV, PLL1 800 MHz, lab=%d, max=%u\n",
		 lab, limit);
	for (i = 0; i <= (limit - 400) / 100; i++) {
		rates[i].frequency = 400000 + i * 100000;
		rates[i].flags = (lab && i >= 9) || i >= 11 ? CPUFREQ_BOOST_FREQ : 0;
	}
	rates[i].frequency = CPUFREQ_TABLE_END;
	ret = device_create_file(&pdev->dev, &dev_attr_dcdc2_mv);
	if (!ret) {
		/* Keep the validated voltage table independent of boost policy. */
		king_driver.boost_enabled = overclock && limit == 1500 && !lab;
		dev_info(&pdev->dev, "initial 1500 MHz boost: %s\n",
			 king_driver.boost_enabled ? "on" : "off");
		ret = cpufreq_register_driver(&king_driver);
		if (ret)
			device_remove_file(&pdev->dev, &dev_attr_dcdc2_mv);
	}
	return ret;
}

static void king_remove(struct platform_device *pdev)
{
	device_remove_file(&pdev->dev, &dev_attr_dcdc2_mv);
	cpufreq_unregister_driver(&king_driver);
	king_restore();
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
