// SPDX-License-Identifier: GPL-2.0-only
/* Read-only S5P6818 CLKPWR clocks inherited from the boot loader. */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of_address.h>
#include <linux/slab.h>

#include <dt-bindings/clock/nexell,s5p6818-clkpwr.h>

#define PLLSET0			0x08
#define PLL_POWER_DOWN		BIT(29)
#define PLL_NORMAL		BIT(28)
#define PLL_P			GENMASK(23, 18)
#define PLL_M			GENMASK(17, 8)
#define PLL_S			GENMASK(7, 0)
#define CLKDIV_BUS		0x24
#define CLKDIV_DISP		0x34
#define CLKDIV_HDMI		0x38
#define CLKDIV_SRC		GENMASK(2, 0)
#define CLKDIV_FIRST		GENMASK(8, 3)
#define CLKDIV_SECOND		GENMASK(14, 9)

struct s5p6818_clk_desc {
	const char *name;
	unsigned int parent;
};

static const struct s5p6818_clk_desc s5p6818_clks[] __initconst = {
	[S5P6818_PLL0] = { "pll0" },
	[S5P6818_BCLK] = { "bus-bclk", S5P6818_PLL0 },
	[S5P6818_PCLK] = { "bus-pclk", S5P6818_BCLK },
	[S5P6818_DISP_BCLK] = { "disp-bclk", S5P6818_PLL0 },
	[S5P6818_DISP_PCLK] = { "disp-pclk", S5P6818_DISP_BCLK },
	[S5P6818_HDMI_PCLK] = { "hdmi-pclk", S5P6818_PLL0 },
};

static void __init s5p6818_clkpwr_init(struct device_node *np)
{
	struct clk_hw_onecell_data *data;
	unsigned int div[ARRAY_SIZE(s5p6818_clks)];
	u32 pll, bus, disp, hdmi, mult;
	struct clk_hw *parent, *hw;
	void __iomem *base;
	struct clk *osc;
	int i, ret;

	/* Snapshot only the firmware-owned PLL0 paths. CPUFreq owns PLL1. */
	base = of_iomap(np, 0);
	if (!base)
		return;

	pll = readl(base + PLLSET0);
	bus = readl(base + CLKDIV_BUS);
	disp = readl(base + CLKDIV_DISP);
	hdmi = readl(base + CLKDIV_HDMI);
	iounmap(base);

	if ((pll & (PLL_POWER_DOWN | PLL_NORMAL)) != PLL_NORMAL ||
	    !FIELD_GET(PLL_P, pll) || !FIELD_GET(PLL_M, pll) ||
	    FIELD_GET(PLL_S, pll) > 6 || ((bus | disp | hdmi) & CLKDIV_SRC)) {
		pr_err("%pOF: unsupported PLL0 or bus clock source\n", np);
		return;
	}

	osc = of_clk_get(np, 0);
	if (IS_ERR(osc)) {
		pr_err("%pOF: missing oscillator: %pe\n", np, osc);
		return;
	}

	mult = FIELD_GET(PLL_M, pll);
	div[S5P6818_PLL0] = FIELD_GET(PLL_P, pll) << FIELD_GET(PLL_S, pll);
	div[S5P6818_BCLK] = FIELD_GET(CLKDIV_FIRST, bus) + 1;
	div[S5P6818_PCLK] = FIELD_GET(CLKDIV_SECOND, bus) + 1;
	div[S5P6818_DISP_BCLK] = FIELD_GET(CLKDIV_FIRST, disp) + 1;
	div[S5P6818_DISP_PCLK] = FIELD_GET(CLKDIV_SECOND, disp) + 1;
	div[S5P6818_HDMI_PCLK] = FIELD_GET(CLKDIV_FIRST, hdmi) + 1;

	data = kzalloc(struct_size(data, hws, ARRAY_SIZE(div)), GFP_KERNEL);
	if (!data) {
		clk_put(osc);
		return;
	}

	data->num = ARRAY_SIZE(div);
	for (i = 0; i < data->num; i++) {
		parent = i ? data->hws[s5p6818_clks[i].parent] : __clk_get_hw(osc);
		hw = clk_hw_register_fixed_factor_parent_hw(NULL, s5p6818_clks[i].name,
							   parent, 0, i ? 1 : mult, div[i]);
		if (IS_ERR(hw)) {
			ret = PTR_ERR(hw);
			goto unregister;
		}
		data->hws[i] = hw;
	}

	ret = of_clk_add_hw_provider(np, of_clk_hw_onecell_get, data);
	if (!ret) {
		clk_put(osc);
		return;
	}

unregister:
	pr_err("%pOF: cannot register clocks: %d\n", np, ret);
	while (i--)
		clk_hw_unregister_fixed_factor(data->hws[i]);
	kfree(data);
	clk_put(osc);
}

/* Leave the shared CLKPWR node available for the CPUFreq platform driver. */
CLK_OF_DECLARE_DRIVER(s5p6818, "nexell,s5p6818-clkpwr", s5p6818_clkpwr_init);
