// SPDX-License-Identifier: GPL-2.0-only
/* Nexell USB2 OTG PHY. Only TIEOFF words 12..15 belong to this block. */
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>

#define SCALE_DOWN	GENMASK(1, 0)
#define CORE_NRESET	BIT(2)
#define UTMI_NRESET	BIT(3)
#define POR_ENABLE	BIT(7)
#define POR		BIT(8)
#define VBUS_OVERRIDE	GENMASK(25, 24)
#define WORD_INTERFACE	GENMASK(9, 8)
#define OTG_TUNE	GENMASK(25, 23)
#define CHARGER_DETECT	GENMASK(15, 11)

static void nx_update(void __iomem *reg, u32 mask, u32 value)
{
	writel((readl(reg) & ~mask) | value, reg);
	readl(reg);
}

static int nx_otg_on(struct phy *phy)
{
	void __iomem *base = phy_get_drvdata(phy);
	void __iomem *ctrl = base + 4;

	/* Select 16-bit UTMI and sense real VBUS, without driving the port. */
	nx_update(base + 12, CHARGER_DETECT, 0);
	/* Match the S5P6818 BSP's VBUS comparator setting. */
	nx_update(base + 8, OTG_TUNE | WORD_INTERFACE,
		  FIELD_PREP(OTG_TUNE, 3) | WORD_INTERFACE);
	nx_update(base, SCALE_DOWN, 0);
	nx_update(ctrl, VBUS_OVERRIDE | POR_ENABLE | POR, POR_ENABLE);
	udelay(1);
	nx_update(ctrl, POR, POR);
	udelay(1);
	nx_update(ctrl, POR, 0);
	udelay(10);
	nx_update(ctrl, CORE_NRESET, CORE_NRESET);
	udelay(1);
	nx_update(ctrl, UTMI_NRESET, UTMI_NRESET);
	/* CSFTRST hangs if the core starts before UTMI has settled. */
	msleep(50);
	return 0;
}

static int nx_otg_off(struct phy *phy)
{
	void __iomem *ctrl = phy_get_drvdata(phy) + 4;

	nx_update(ctrl, CORE_NRESET, 0);
	udelay(10);
	nx_update(ctrl, UTMI_NRESET, 0);
	udelay(10);
	nx_update(ctrl, POR, POR);
	udelay(10);
	return 0;
}

static const struct phy_ops nx_otg_ops = {
	.power_on = nx_otg_on,
	.power_off = nx_otg_off,
	.owner = THIS_MODULE,
};

static int nx_otg_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct phy_provider *provider;
	void __iomem *base;
	struct phy *phy;

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);
	phy = devm_phy_create(dev, NULL, &nx_otg_ops);
	if (IS_ERR(phy))
		return PTR_ERR(phy);
	phy_set_drvdata(phy, base);
	phy_set_bus_width(phy, 16);
	provider = devm_of_phy_provider_register(dev, of_phy_simple_xlate);
	return PTR_ERR_OR_ZERO(provider);
}

static const struct of_device_id nx_otg_match[] = {
	{ .compatible = "nexell,s5p6818-usb2-phy" },
	{}
};
MODULE_DEVICE_TABLE(of, nx_otg_match);

static struct platform_driver nx_otg_driver = {
	.probe = nx_otg_probe,
	.driver = { .name = "s5p6818-usb2-phy", .of_match_table = nx_otg_match },
};
module_platform_driver(nx_otg_driver);

MODULE_DESCRIPTION("Nexell S5P6818 USB2 OTG PHY");
MODULE_LICENSE("GPL");
