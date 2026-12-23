// SPDX-License-Identifier: GPL-2.0-only
/* Dedicated, temporary KING6818 glue. No runtime PM or other GPIOE users. */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/reset.h>

#include "stmmac_platform.h"

#define TX_RX_PINS (GENMASK(11, 7) | GENMASK(21, 14))
#define RGMII_PINS (TX_RX_PINS | BIT(24))
#define PHY_RST BIT(22)

static void nx_update(void __iomem *reg, u32 mask, u32 value)
{
	writel((readl(reg) & ~mask) | (mask & value), reg);
}

static int king6818_probe(struct platform_device *pdev)
{
	struct plat_stmmacenet_data *plat;
	struct stmmac_resources res;
	void __iomem *gpio, *clk;
	struct reset_control *rst;
	u32 pin, shift;
	int ret;

	ret = stmmac_get_platform_resources(pdev, &res);
	if (ret)
		return ret;
	plat = devm_stmmac_probe_config_dt(pdev, res.mac);
	if (IS_ERR(plat))
		return PTR_ERR(plat);

	gpio = devm_platform_ioremap_resource_byname(pdev, "gpioe");
	if (IS_ERR(gpio))
		return PTR_ERR(gpio);
	clk = devm_platform_ioremap_resource_byname(pdev, "clkgen10");
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	rst = devm_reset_control_get_exclusive(&pdev->dev, "gmac");
	if (IS_ERR(rst))
		return PTR_ERR(rst);

	/* GPIO E22 is active low. All RGMII pads use alternate function 1. */
	nx_update(gpio, PHY_RST, PHY_RST);
	nx_update(gpio + 4, RGMII_PINS | PHY_RST, PHY_RST);
	nx_update(gpio + 0x24, GENMASK(13, 12), 0);
	for (pin = 7; pin <= 24; pin++) {
		if (!(RGMII_PINS & BIT(pin)))
			continue;
		shift = (pin % 16) * 2;
		nx_update(gpio + 0x20 + (pin / 16) * 4, 3 << shift, 1 << shift);
	}

	/* Match the drive and pull settings measured on the working 4.4 SD. */
	nx_update(gpio + 0x48, RGMII_PINS, TX_RX_PINS);
	nx_update(gpio + 0x50, RGMII_PINS, RGMII_PINS);
	nx_update(gpio + 0x4c, RGMII_PINS, RGMII_PINS);
	nx_update(gpio + 0x54, RGMII_PINS, RGMII_PINS);
	nx_update(gpio + 0x60, RGMII_PINS, 0);
	nx_update(gpio + 0x64, RGMII_PINS, RGMII_PINS);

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
	nx_update(gpio, PHY_RST, 0);
	msleep(10);
	nx_update(gpio, PHY_RST, PHY_RST);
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
	},
};
builtin_platform_driver(king6818_driver);
