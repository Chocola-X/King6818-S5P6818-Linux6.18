// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2016  Nexell Co., Ltd.
 * Author: Youngbok, Park <ybpark@nexell.co.kr>
 * Ported to linux-6.18 for the KING6818 board.
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/clk.h>
#include <linux/mmc/host.h>
#include <linux/mmc/mmc.h>
#include <linux/of.h>
#include <linux/slab.h>

#include "dw_mmc.h"
#include "dw_mmc-pltfm.h"

#define SDMMC_CLKCTRL			0x114
#define NX_SDMMC_CLK_DIV		2

#define NX_MMC_CLK_DELAY(x, y, a, b)	(((x & 0xFF) << 0) |\
					((y & 0x03) << 16) |\
					((a & 0xFF) << 8)  |\
					((b & 0x03) << 24))

struct dw_mci_nexell_priv_data {
	u32 clkdly;
};

static int dw_mci_nexell_priv_init(struct dw_mci *host)
{
	struct dw_mci_nexell_priv_data *priv = host->priv;

	/* Optional reset is handled by the DW core under the name "reset". */
	mci_writel(host, CLKCTRL, priv->clkdly);

	/*
	 * The 4.4 BSP divided host->bus_hz in its setup_clock callback.
	 * The callback is gone in 6.18 but dw_mci_probe() has already
	 * derived bus_hz from the ciu clock when ->init() runs.
	 */
	host->bus_hz /= NX_SDMMC_CLK_DIV;

	return 0;
}

static int dw_mci_nexell_parse_dt(struct dw_mci *host)
{
	struct dw_mci_nexell_priv_data *priv;
	struct device_node *np = host->dev->of_node;
	u32 drive_delay, drive_shift, sample_delay, sample_shift;

	priv = devm_kzalloc(host->dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	if (of_property_read_u32(np, "nexell,drive_dly", &drive_delay))
		drive_delay = 0;

	if (of_property_read_u32(np, "nexell,drive_shift", &drive_shift))
		drive_shift = 2;

	if (of_property_read_u32(np, "nexell,sample_dly", &sample_delay))
		sample_delay = 0;

	if (of_property_read_u32(np, "nexell,sample_shift", &sample_shift))
		sample_shift = 1;

	priv->clkdly = NX_MMC_CLK_DELAY(drive_delay, drive_shift,
					sample_delay, sample_shift);

	host->priv = priv;
	return 0;
}

static const struct dw_mci_drv_data nexell_drv_data = {
	.common_caps	= MMC_CAP_CMD23,
	.init		= dw_mci_nexell_priv_init,
	.parse_dt	= dw_mci_nexell_parse_dt,
};

static const struct of_device_id dw_mci_nexell_match[] = {
	{ .compatible = "nexell,s5p6818-dw-mshc",
			.data = &nexell_drv_data, },
	{},
};
MODULE_DEVICE_TABLE(of, dw_mci_nexell_match);

static int dw_mci_nexell_probe(struct platform_device *pdev)
{
	/* Move SD0 off CPU PLL1 before the first block request.
	 * Both PLLs start at 800 MHz on the KING SD firmware.
	 */
	if (platform_get_resource_byname(pdev, IORESOURCE_MEM, "sdclk")) {
		void __iomem *clk = devm_platform_ioremap_resource_byname(pdev, "sdclk");

		if (IS_ERR(clk))
			return PTR_ERR(clk);
		if (readl(clk + 4) == 0x64) {
			writel(0x60, clk + 4);
			readl(clk + 4);
			dev_info(&pdev->dev, "SD0 reparented to PLL0/4\n");
		}
	}

	return dw_mci_pltfm_register(pdev, device_get_match_data(&pdev->dev));
}

static void dw_mci_nexell_remove(struct platform_device *pdev)
{
	dw_mci_pltfm_remove(pdev);
}

static struct platform_driver dw_mci_nexell_pltfm_driver = {
	.probe		= dw_mci_nexell_probe,
	.remove		= dw_mci_nexell_remove,
	.driver		= {
		.name		= "dwmmc_nexell",
		.of_match_table	= dw_mci_nexell_match,
	},
};

module_platform_driver(dw_mci_nexell_pltfm_driver);

MODULE_DESCRIPTION("Nexell S5PXX18 Specific DW-MSHC Driver Extension");
MODULE_AUTHOR("Youngbok Park <ybpark@nexell.co.kr>");
MODULE_LICENSE("GPL v2");
MODULE_ALIAS("platform:dwmmc-nexell");
