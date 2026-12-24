// SPDX-License-Identifier: GPL-2.0-only
/* S5P6818 TMU. Use the vendor BSP's 25 C trim and poll without IRQs. */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/iopoll.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/thermal.h>

#include "thermal_hwmon.h"

#define TMU_TRIMINFO	0x00
#define TMU_CONTROL	0x20
#define TMU_STATUS	0x28
#define TMU_CURRENT	0x40
#define TMU_ENABLE	BIT(0)
#define TMU_GAIN	GENMASK(11, 8)
#define TMU_FILTER	GENMASK(15, 13)
#define TMU_REF		GENMASK(28, 24)
#define SENSE_START(n)	BIT(n)
#define SENSE_DONE(n)	BIT(3 + (n))

struct nx_tmu {
	void __iomem *base;
	struct regmap *sense;
	unsigned int id;
	u32 saved_ctrl;
	bool started;
	int trim;
};

static int nx_get_temp(struct thermal_zone_device *tz, int *temp)
{
	struct nx_tmu *t = thermal_zone_device_priv(tz);
	int code = readb(t->base + TMU_CURRENT);

	if (!code || code == 0xff)
		return -EAGAIN;

	*temp = (code - t->trim + 25) * 1000;
	return 0;
}

static const struct thermal_zone_device_ops nx_thermal_ops = {
	.get_temp = nx_get_temp,
};

static void nx_restore(void *data)
{
	struct nx_tmu *t = data;

	writel(t->saved_ctrl, t->base + TMU_CONTROL);
	if (t->started)
		regmap_clear_bits(t->sense, 0, SENSE_START(t->id));
}

static struct regmap *nx_tmu_sense(struct platform_device *pdev)
{
	static const struct regmap_config config = {
		.reg_bits = 32,
		.val_bits = 32,
	};
	struct device *dev = &pdev->dev;
	void __iomem *base;

	if (device_property_present(dev, "nexell,tieoff"))
		return syscon_regmap_lookup_by_phandle(dev->of_node, "nexell,tieoff");

	/* Legacy single-sensor DT has a private mapping of TIEOFF word 76. */
	base = devm_platform_ioremap_resource_byname(pdev, "sense");
	if (IS_ERR(base))
		return ERR_CAST(base);
	return devm_regmap_init_mmio(dev, base, &config);
}

static int nx_tmu_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct thermal_zone_device *tz;
	struct nx_tmu *t;
	struct clk *clk;
	u32 v, ctrl;
	int ret;

	t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;

	t->base = devm_platform_ioremap_resource_byname(pdev, "tmu");
	if (IS_ERR(t->base))
		return PTR_ERR(t->base);
	t->id = of_device_is_compatible(dev->of_node, "nexell,s5p6818-tmu1");
	t->sense = nx_tmu_sense(pdev);
	if (IS_ERR(t->sense))
		return PTR_ERR(t->sense);

	clk = devm_clk_get_enabled(dev, "tmu_apbif");
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "cannot enable TMU clock\n");

	t->saved_ctrl = readl(t->base + TMU_CONTROL);
	ret = devm_add_action_or_reset(dev, nx_restore, t);
	if (ret)
		return ret;

	/* Both sensors share a register with independent start/done bits. */
	ret = regmap_update_bits_check(t->sense, 0, SENSE_START(t->id),
				       SENSE_START(t->id), &t->started);
	if (ret)
		return ret;
	ret = regmap_read_poll_timeout(t->sense, 0, v, v & SENSE_DONE(t->id),
				       100, 20000);
	t->trim = readb(t->base + TMU_TRIMINFO);
	if (ret || t->trim < 16 || t->trim > 76) {
		dev_warn(dev, "sense=%#x trim=%d, using BSP fallback 45\n",
			 v, t->trim);
		t->trim = 45;
	}

	/* The idle status must be sampled before continuous sensing. */
	ret = readb_poll_timeout(t->base + TMU_STATUS, v, v & BIT(0),
				 1000, 200000);
	if (ret)
		return dev_err_probe(dev, ret, "TMU not ready (%#x)\n", v);

	ctrl = t->saved_ctrl & ~(TMU_REF | TMU_GAIN | TMU_FILTER);
	ctrl |= FIELD_PREP(TMU_REF, 16) | FIELD_PREP(TMU_GAIN, 5) |
		FIELD_PREP(TMU_FILTER, 4) | TMU_ENABLE;
	writel(ctrl, t->base + TMU_CONTROL);

	/* TMU_CURRENT can retain a nonzero reset value until conversion. */
	msleep(50);
	ret = readb_poll_timeout(t->base + TMU_CURRENT, v, v && v != 0xff,
				 5000, 500000);
	if (ret)
		return dev_err_probe(dev, ret, "no sample (%#x, status=%#x)\n", v,
				     readl(t->base + TMU_STATUS));

	dev_info(dev, "25C trim=%d initial sample=%u\n", t->trim, v & 0xff);
	tz = devm_thermal_of_zone_register(dev, 0, t, &nx_thermal_ops);
	if (IS_ERR(tz))
		return dev_err_probe(dev, PTR_ERR(tz), "cannot register zone\n");
	return devm_thermal_add_hwmon_sysfs(dev, tz);
}

static const struct of_device_id nx_tmu_match[] = {
	{ .compatible = "nexell,s5p6818-tmu0" },
	{ .compatible = "nexell,s5p6818-tmu1" },
	{}
};
MODULE_DEVICE_TABLE(of, nx_tmu_match);

static struct platform_driver nx_tmu_driver = {
	.probe = nx_tmu_probe,
	.driver = {
		.name = "s5p6818-tmu",
		.of_match_table = nx_tmu_match,
	},
};
module_platform_driver(nx_tmu_driver);

MODULE_DESCRIPTION("Nexell S5P6818 TMU temperature sensors");
MODULE_LICENSE("GPL");
