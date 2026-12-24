// SPDX-License-Identifier: GPL-2.0-only
/* Nexell S5P6818 CLKGEN11 and CLKGEN15, 48 kHz stereo at 256fs. */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#define CLKGEN_DIV	GENMASK(12, 5)
#define CLKGEN_PREV	GENMASK(4, 2)
#define MCLK_RATE	(48000 * 256)

static int nx_audio_clk_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct clk_hw *factor, *gate;
	unsigned long rate, div;
	void __iomem *base;
	struct clk *parent;
	const char *name;

	parent = devm_clk_get(dev, NULL);
	if (IS_ERR(parent))
		return dev_err_probe(dev, PTR_ERR(parent), "missing PLL0\n");

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);

	rate = clk_get_rate(parent);
	div = DIV_ROUND_CLOSEST(rate, MCLK_RATE);
	if (!div || div > 256 || abs((long)(rate / div) - MCLK_RATE) > MCLK_RATE / 100)
		return dev_err_probe(dev, -EINVAL, "unsupported PLL0 rate %lu\n", rate);

	name = devm_kasprintf(dev, GFP_KERNEL, "%s-div", dev_name(dev));
	if (!name)
		return -ENOMEM;
	factor = devm_clk_hw_register_fixed_factor_parent_hw(dev, name,
							    __clk_get_hw(parent),
							    0, 1, div);
	if (IS_ERR(factor))
		return PTR_ERR(factor);

	/* Source 0 is PLL0. The second I2S stage forwards the first. */
	writel(FIELD_PREP(CLKGEN_DIV, div - 1), base + 4);
	if (of_device_is_compatible(dev->of_node, "nexell,s5p6818-i2s-clock"))
		writel(CLKGEN_PREV, base + 12);

	gate = devm_clk_hw_register_gate_parent_hw(dev, dev_name(dev), factor,
						  0, base, 2, 0, NULL);
	if (IS_ERR(gate))
		return PTR_ERR(gate);

	return devm_of_clk_add_hw_provider(dev, of_clk_hw_simple_get, gate);
}

static const struct of_device_id nx_audio_clks[] = {
	{ .compatible = "nexell,s5p6818-i2s-clock" },
	{ .compatible = "nexell,s5p6818-spdif-clock" },
	{}
};
MODULE_DEVICE_TABLE(of, nx_audio_clks);

static struct platform_driver nx_audio_clk_driver = {
	.probe = nx_audio_clk_probe,
	.driver = {
		.name = "s5p6818-audio-clock",
		.of_match_table = nx_audio_clks,
	},
};
module_platform_driver(nx_audio_clk_driver);

MODULE_DESCRIPTION("Nexell S5P6818 audio clock generators");
MODULE_LICENSE("GPL");
