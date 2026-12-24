// SPDX-License-Identifier: GPL-2.0-only
/* Read-only S5P6818 CLKPWR tree. Only CPUFreq may change PLL1. */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of_address.h>
#include <linux/slab.h>

#include <dt-bindings/clock/nexell,s5p6818-clkpwr.h>

#define PLLSET(n)		(0x08 + (n) * 4)
#define PLL_POWER_DOWN		BIT(29)
#define PLL_NORMAL		BIT(28)
#define PLL_P			GENMASK(23, 18)
#define PLL_M			GENMASK(17, 8)
#define PLL_S			GENMASK(7, 0)
#define CLKDIV(n)		(0x20 + (n) * 4)
#define CLKDIV_SRC		GENMASK(2, 0)
#define PLL_SSCG(n)		(0x48 + (n) * 4)
#define PLL_K			GENMASK(31, 16)

struct s5p6818_pll {
	struct clk_hw hw;
	void __iomem *reg;
	void __iomem *sscg;
};

struct s5p6818_div {
	const char *name;
	u8 dvo;
	u8 stage;
	u8 parent;
};

static const struct s5p6818_div dividers[] __initconst = {
	[S5P6818_BCLK] = { "bus-bclk", 1 },
	[S5P6818_PCLK] = { "bus-pclk", 1, 1, S5P6818_BCLK },
	[S5P6818_DISP_BCLK] = { "disp-bclk", 5 },
	[S5P6818_DISP_PCLK] = { "disp-pclk", 5, 1, S5P6818_DISP_BCLK },
	[S5P6818_HDMI_PCLK] = { "hdmi-pclk", 6 },
	[S5P6818_CPU0_FCLK] = { "cpu0-fclk", 0 },
	[S5P6818_CPU0_BCLK] = { "cpu0-bclk", 0, 1, S5P6818_CPU0_FCLK },
	[S5P6818_CPU1_FCLK] = { "cpu1-fclk", 7 },
	[S5P6818_CPU1_BCLK] = { "cpu1-bclk", 7, 1, S5P6818_CPU1_FCLK },
	[S5P6818_MEM_DCLK] = { "mem-dclk", 2 },
	[S5P6818_MEM_FCLK] = { "mem-fclk", 2, 1, S5P6818_MEM_DCLK },
	[S5P6818_MEM_BCLK] = { "mem-bclk", 2, 2, S5P6818_MEM_FCLK },
	[S5P6818_MEM_PCLK] = { "mem-pclk", 2, 3, S5P6818_MEM_BCLK },
	[S5P6818_G3D_BCLK] = { "g3d-bclk", 3 },
	[S5P6818_CODA_BCLK] = { "coda-bclk", 4 },
	[S5P6818_CODA_PCLK] = { "coda-pclk", 4, 1, S5P6818_CODA_BCLK },
	[S5P6818_CCI_BCLK] = { "cci-bclk", 8 },
	[S5P6818_CCI_PCLK] = { "cci-pclk", 8, 1, S5P6818_CCI_BCLK },
};

static unsigned long s5p6818_pll_rate(struct clk_hw *hw, unsigned long parent_rate)
{
	struct s5p6818_pll *pll = container_of(hw, struct s5p6818_pll, hw);
	u32 val = readl(pll->reg);
	u32 p = FIELD_GET(PLL_P, val);
	u32 m = FIELD_GET(PLL_M, val);
	u32 s = FIELD_GET(PLL_S, val);
	u32 k = pll->sscg ? FIELD_GET(PLL_K, readl(pll->sscg)) : 0;

	if (!(val & PLL_NORMAL))
		return parent_rate;
	if (!p || !m || s > 6 || (val & PLL_POWER_DOWN))
		return 0;

	return div64_u64((u64)parent_rate * ((m << 16) + k), (u64)p << (16 + s));
}

static const struct clk_ops s5p6818_pll_ops = {
	.recalc_rate = s5p6818_pll_rate,
};

static const unsigned int pll_ids[] __initconst = {
	S5P6818_PLL0, S5P6818_PLL1, S5P6818_PLL2, S5P6818_PLL3,
};

static void __init s5p6818_clkpwr_init(struct device_node *np)
{
	static const char * const names[] = { "pll0", "pll1", "pll2", "pll3" };
	struct clk_hw_onecell_data *data;
	struct s5p6818_pll *plls;
	struct clk_hw *parent, *hw;
	struct resource res;
	void __iomem *base;
	struct clk *osc;
	int i, n, ret;

	if (of_address_to_resource(np, 0, &res))
		return;
	base = of_iomap(np, 0);
	if (!base)
		return;

	osc = of_clk_get(np, 0);
	if (IS_ERR(osc)) {
		iounmap(base);
		return;
	}

	data = kzalloc(struct_size(data, hws, ARRAY_SIZE(dividers)), GFP_KERNEL);
	plls = kcalloc(ARRAY_SIZE(pll_ids), sizeof(*plls), GFP_KERNEL);
	ret = -ENOMEM;
	if (!data || !plls)
		goto free;

	data->num = ARRAY_SIZE(dividers);
	parent = __clk_get_hw(osc);
	for (n = 0; n < ARRAY_SIZE(pll_ids); n++) {
		struct clk_init_data init = {
			.name = names[n],
			.ops = &s5p6818_pll_ops,
			.parent_hws = (const struct clk_hw *[]){ parent },
			.num_parents = 1,
			.flags = n == 1 ? CLK_GET_RATE_NOCACHE : 0,
		};

		plls[n].hw.init = &init;
		plls[n].reg = base + PLLSET(n);
		/* Older DTs describe only the divider registers. */
		if (n >= 2 && resource_size(&res) >= PLL_SSCG(n) + 4)
			plls[n].sscg = base + PLL_SSCG(n);
		ret = clk_hw_register(NULL, &plls[n].hw);
		if (ret)
			goto unregister_plls;
		data->hws[pll_ids[n]] = &plls[n].hw;
	}

	/* Each DVO selects one PLL and chains up to four six-bit dividers. */
	for (i = 0; i < data->num; i++) {
		const struct s5p6818_div *d = &dividers[i];
		u32 val, src, div;

		if (!d->name)
			continue;

		val = readl(base + CLKDIV(d->dvo));
		src = FIELD_GET(CLKDIV_SRC, val);
		if (src >= ARRAY_SIZE(pll_ids)) {
			ret = -EINVAL;
			goto unregister;
		}
		parent = data->hws[d->stage ? d->parent : pll_ids[src]];
		div = ((val >> (3 + 6 * d->stage)) & 0x3f) + 1;
		hw = clk_hw_register_fixed_factor_parent_hw(NULL, d->name, parent,
							   0, 1, div);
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
	while (i--)
		if (dividers[i].name)
			clk_hw_unregister_fixed_factor(data->hws[i]);
unregister_plls:
	while (n--)
		clk_hw_unregister(&plls[n].hw);
free:
	pr_err("%pOF: cannot register clocks: %d\n", np, ret);
	kfree(plls);
	kfree(data);
	clk_put(osc);
	iounmap(base);
}

CLK_OF_DECLARE_DRIVER(s5p6818, "nexell,s5p6818-clkpwr", s5p6818_clkpwr_init);
