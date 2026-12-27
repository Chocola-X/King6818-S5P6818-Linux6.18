// SPDX-License-Identifier: GPL-2.0-only
/* KING6818 firmware handoff. No runtime gating.
 * Sequences from Nexell clk-s5pxx18, phy-nexell-usb2 and Mali platform.
 */
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/iopoll.h>
#include <linux/gpio/consumer.h>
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

static int uart_start(void __iomem *clk, struct platform_device *pdev)
{
	writel(15 << 5, clk + 4); /* PLL0 / 16, independent of CPU DVFS */
	writel(BIT(3) | BIT(2), clk);
	return release_reset(pdev);
}

static int spi_start(void __iomem *clk, struct platform_device *pdev)
{
	struct reset_control *rst;

	rst = devm_reset_control_array_get_exclusive(&pdev->dev);
	if (IS_ERR(rst))
		return PTR_ERR(rst);

	writel(199 << 5, clk + 4); /* Start at 4 MHz before the first transfer. */
	writel(BIT(3) | BIT(2), clk);
	return reset_control_deassert(rst);
}

static int sdhc_start(void __iomem *clk, struct platform_device *pdev)
{
	writel(3 << 5, clk + 4); /* PLL0 / 4 */
	writel(0xe, clk);
	return release_reset(pdev);
}

/* Preserve the tested B8 pulse for the external ports. On PRO6818
 * the board setup also releases C28 before this clock is probed.
 */
static int hub_reset(struct platform_device *pdev)
{
	struct gpio_desc *rst;

	rst = devm_gpiod_get(&pdev->dev, "hub-reset", GPIOD_OUT_HIGH);
	if (IS_ERR(rst))
		return PTR_ERR(rst);
	msleep(20);
	gpiod_set_value_cansleep(rst, 0);
	msleep(100);
	return gpiod_get_value_cansleep(rst) == 0 ? 0 : -EIO;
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

struct king_clk_data {
	int (*start)(void __iomem *clk, struct platform_device *pdev);
	unsigned int div;
	unsigned long parent_rate;
};

static const struct king_clk_data uart_clk = { uart_start, 16, 800000000 };
static const struct king_clk_data spi_clk = { spi_start, 0, 800000000 };
static const struct king_clk_data mmc_clk = { sdhc_start, 4, 800000000 };
static const struct king_clk_data usb_clk = { usb_start, 66, 800000000 };
static const struct king_clk_data gpu_clk = { vr_start, 1, 400000000 };

static int king_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct king_clk_data *data = device_get_match_data(dev);
	void __iomem *clk = devm_platform_ioremap_resource(pdev, 0);
	struct clk *parent;
	struct clk_hw *hw;
	int ret;

	if (IS_ERR(clk))
		return PTR_ERR(clk);

	parent = devm_clk_get_optional(dev, NULL);
	if (IS_ERR(parent))
		return dev_err_probe(dev, PTR_ERR(parent), "parent clock unavailable\n");
	if (!parent && !data->div)
		return -EINVAL;
	if (parent && clk_get_rate(parent) != data->parent_rate)
		return dev_err_probe(dev, -EINVAL, "unexpected parent rate\n");

	ret = data->start(clk, pdev);
	if (ret)
		return dev_err_probe(dev, ret, "clock start failed\n");

	if (!data->div)
		hw = devm_clk_hw_register_divider_parent_hw(dev, dev_name(dev),
				__clk_get_hw(parent), 0, clk + 4, 5, 8, 0, NULL);
	else if (parent)
		hw = devm_clk_hw_register_fixed_factor_parent_hw(dev, dev_name(dev),
								__clk_get_hw(parent),
								0, 1, data->div);
	else
		/* The original SD DT did not provide a parent. */
		hw = devm_clk_hw_register_fixed_rate(dev, dev_name(dev), NULL, 0,
						    data->parent_rate / data->div);
	if (IS_ERR(hw))
		return PTR_ERR(hw);
	return devm_of_clk_add_hw_provider(dev, of_clk_hw_simple_get, hw);
}

static const struct of_device_id king_clocks[] = {
	{ .compatible = "nexell,s5p6818-uart-clock", .data = &uart_clk },
	{ .compatible = "nexell,s5p6818-spi-clock", .data = &spi_clk },
	{ .compatible = "nexell,s5p6818-sdhc0-clock", .data = &mmc_clk },
	{ .compatible = "king,king6818-sdhc2-clock", .data = &mmc_clk },
	{ .compatible = "king,king6818-usb-clock", .data = &usb_clk },
	{ .compatible = "king,king6818-vr-clock", .data = &gpu_clk },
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
