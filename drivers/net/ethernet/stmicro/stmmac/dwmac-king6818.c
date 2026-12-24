// SPDX-License-Identifier: GPL-2.0-only
/* KING6818 GMAC clock and PHY reset sequence. */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/gpio/consumer.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/reset.h>

#include "stmmac_platform.h"

static void nx_update(void __iomem *reg, u32 mask, u32 value)
{
	writel((readl(reg) & ~mask) | (mask & value), reg);
}

static int king6818_probe(struct platform_device *pdev)
{
	struct plat_stmmacenet_data *plat;
	struct stmmac_resources res;
	void __iomem *clk;
	struct gpio_desc *phy;
	struct reset_control *rst;
	int ret;

	ret = stmmac_get_platform_resources(pdev, &res);
	if (ret)
		return ret;
	plat = devm_stmmac_probe_config_dt(pdev, res.mac);
	if (IS_ERR(plat))
		return PTR_ERR(plat);

	phy = devm_gpiod_get(&pdev->dev, "phy-reset", GPIOD_OUT_LOW);
	if (IS_ERR(phy))
		return PTR_ERR(phy);
	clk = devm_platform_ioremap_resource_byname(pdev, "clkgen10");
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	rst = devm_reset_control_get_exclusive(&pdev->dev, "gmac");
	if (IS_ERR(rst))
		return PTR_ERR(rst);

	/* Both CLKGEN10 stages use external clock input 1 (selector 4). */
	nx_update(clk + 4, GENMASK(12, 1), 4 << 2);
	nx_update(clk + 0xc, GENMASK(12, 1), 4 << 2);
	nx_update(clk, BIT(2), BIT(2));
	ret = reset_control_assert(rst);
	if (ret)
		return ret;
	udelay(10);
	ret = reset_control_deassert(rst);
	if (ret)
		return ret;
	gpiod_set_value_cansleep(phy, 1);
	msleep(10);
	gpiod_set_value_cansleep(phy, 0);
	msleep(30);

	plat->core_type = DWMAC_CORE_GMAC;
	plat->multicast_filter_bins = 256;
	return devm_stmmac_pltfr_probe(pdev, plat, &res);
}

static const struct of_device_id king6818_match[] = {
	{ .compatible = "king,king6818-gmac" },
	{ }
};

static struct platform_driver king6818_driver = {
	.probe = king6818_probe,
	.driver = {
		.name = "king6818-dwmac",
		.of_match_table = king6818_match,
		.pm = &stmmac_pltfr_pm_ops,
	},
};
builtin_platform_driver(king6818_driver);
