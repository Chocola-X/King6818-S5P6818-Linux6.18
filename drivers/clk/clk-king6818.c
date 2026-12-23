// SPDX-License-Identifier: GPL-2.0-only
/* KING6818 SD firmware handoff. No runtime gating or other pinctrl owner.
 * Sequences from Nexell clk-s5pxx18, phy-nexell-usb2 and Mali platform.
 */
#include <linux/clk-provider.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/reset.h>

static void update(void __iomem *p, u32 mask, u32 bits)
{
	writel((readl(p) & ~mask) | bits, p);
}

/* Firmware leaves reset asserted. Never pulse an adjacent running device. */
static int release_reset(struct platform_device *pdev)
{
	struct reset_control *rst;
	int ret;

	rst = devm_reset_control_get_exclusive(&pdev->dev, NULL);
	if (IS_ERR(rst))
		return PTR_ERR(rst);
	ret = reset_control_deassert(rst);
	if (ret)
		return ret;
	udelay(10);
	return 0;
}

static int sdhc2_start(void __iomem *clk, struct platform_device *pdev)
{
	void __iomem *gpio = ioremap(0xc001c000, 0x68);
	u32 pins = GENMASK(23, 18);

	if (!gpio)
		return -ENOMEM;
	/* GPIOC18..23 only. The upper four data pins overlap Ethernet. */
	update(gpio + 4, pins, 0);
	update(gpio + 0x24, GENMASK(15, 4), 0xaaa0);
	update(gpio + 0x60, pins, 0);
	update(gpio + 0x64, pins, pins);
	iounmap(gpio);
	writel(3 << 5, clk + 4); /* PLL0 / 4 */
	writel(0xe, clk);
	return release_reset(pdev);
}

/* Preserve the tested B8 pulse for the external ports. On PRO6818
 * the board setup also releases C28 before this clock is probed.
 */
static int hub_reset(struct platform_device *pdev)
{
	void __iomem *b = devm_platform_ioremap_resource(pdev, 2);

	if (IS_ERR(b))
		return PTR_ERR(b);
	update(b, BIT(8), 0);
	update(b + 0x20, GENMASK(17, 16), 0);
	update(b + 4, 0, BIT(8));
	msleep(20);
	update(b, 0, BIT(8));
	msleep(100);
	return (readl(b + 0x18) & BIT(8)) ? 0 : -EIO;
}

static int usb_start(void __iomem *clk, struct platform_device *pdev)
{
	void __iomem *phy = devm_platform_ioremap_resource(pdev, 1);
	int ret;

	if (IS_ERR(phy))
		return PTR_ERR(phy);
	/* Two-stage CLKGEN32. PLL0 / 66, then pass through stage 0. */
	writel(65 << 5, clk + 4);
	writel(7 << 2, clk + 12);
	writel(BIT(2), clk);
	ret = release_reset(pdev);
	if (ret)
		return ret;

	/* TIEOFF words 5..9. Frame adjustment, bursts, 16-bit UTMI. */
	update(phy + 8, GENMASK(8, 0), 0x1e0 | GENMASK(28, 25));
	update(phy, 0, GENMASK(26, 25));
	update(phy + 16, 0, GENMASK(9, 8));
	update(phy + 12, GENMASK(8, 7), BIT(3));
	update(phy + 12, 0, BIT(7));
	udelay(10);
	update(phy, 0, GENMASK(21, 20));
	update(phy, 0, GENMASK(19, 17));
	return hub_reset(pdev);
}

static int vr_start(void __iomem *clk, struct platform_device *pdev)
{
	void __iomem *req;
	void __iomem *ack;
	u32 val, mask = BIT(13) | BIT(21);
	int ret;

	writel(3, clk);
	ret = release_reset(pdev);
	if (ret)
		return ret;
	req = ioremap(0xc0011114, 4);
	ack = ioremap(0xc001120c, 4);
	ret = -ENOMEM;
	if (req && ack) {
		update(req, 0, BIT(1) | BIT(2));
		ret = readl_poll_timeout(ack, val, (val & mask) == mask, 10, 10000);
	}
	if (req)
		iounmap(req);
	if (ack)
		iounmap(ack);
	return ret;
}

static int king_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	void __iomem *clk = devm_platform_ioremap_resource(pdev, 0);
	unsigned long rate = (unsigned long)device_get_match_data(dev);
	struct clk_hw *hw;
	int ret;

	if (IS_ERR(clk))
		return PTR_ERR(clk);
	switch (rate) {
	case 200000000:
		ret = sdhc2_start(clk, pdev);
		break;
	case 400000000:
		ret = vr_start(clk, pdev);
		break;
	default:
		ret = usb_start(clk, pdev);
		break;
	}
	if (ret)
		return dev_err_probe(dev, ret, "clock start failed\n");
	hw = devm_clk_hw_register_fixed_rate(dev, dev_name(dev), NULL, 0, rate);
	if (IS_ERR(hw))
		return PTR_ERR(hw);
	return devm_of_clk_add_hw_provider(dev, of_clk_hw_simple_get, hw);
}

static const struct of_device_id king_clocks[] = {
	{ .compatible = "king,king6818-sdhc2-clock", .data = (void *)200000000 },
	{ .compatible = "king,king6818-usb-clock", .data = (void *)12121212 },
	{ .compatible = "king,king6818-vr-clock", .data = (void *)400000000 },
	{}
};
MODULE_DEVICE_TABLE(of, king_clocks);

static struct platform_driver king_clk_driver = {
	.probe = king_probe,
	.driver = {
		.name = "king6818-clock",
		.of_match_table = king_clocks,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(king_clk_driver);
MODULE_DESCRIPTION("KING6818 SD peripheral clocks and reset handoff");
MODULE_LICENSE("GPL");
