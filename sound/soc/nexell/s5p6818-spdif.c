// SPDX-License-Identifier: GPL-2.0-only
/* Nexell S5P6818 IEC 60958 transmitter feeding the internal HDMI input. */
#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/reset.h>

#include <sound/asoundef.h>
#include <sound/dmaengine_pcm.h>
#include <sound/soc.h>

#define SPDIF_CLKCON		0x00
#define SPDIF_POWER		BIT(0)
#define SPDIF_CON		0x04
#define SPDIF_FIFO_TH		GENMASK(21, 19)
#define SPDIF_USER_DATA		BIT(12)
#define SPDIF_SW_RESET		BIT(5)
#define SPDIF_PCM		BIT(0)
#define SPDIF_CSTAS		0x0c
#define SPDIF_DATA		0x10

#define CLKGEN_ENABLE		0x00
#define CLKGEN_RUN		BIT(2)
#define CLKGEN_SOURCE		0x04
#define CLKGEN_DIV		GENMASK(12, 5)

struct nx_spdif {
	void __iomem *base;
	void __iomem *clkgen;
	struct clk *mclk;
	struct snd_dmaengine_dai_dma_data tx;
};

static int nx_spdif_dai_probe(struct snd_soc_dai *dai)
{
	struct nx_spdif *spdif = snd_soc_dai_get_drvdata(dai);

	snd_soc_dai_init_dma_data(dai, &spdif->tx, NULL);
	return 0;
}

static int nx_spdif_startup(struct snd_pcm_substream *s, struct snd_soc_dai *dai)
{
	struct nx_spdif *spdif = snd_soc_dai_get_drvdata(dai);

	return clk_prepare_enable(spdif->mclk);
}

static void nx_spdif_shutdown(struct snd_pcm_substream *s, struct snd_soc_dai *dai)
{
	struct nx_spdif *spdif = snd_soc_dai_get_drvdata(dai);

	clk_disable_unprepare(spdif->mclk);
}

static int nx_spdif_prepare(struct snd_pcm_substream *substream, struct snd_soc_dai *dai)
{
	struct nx_spdif *spdif = snd_soc_dai_get_drvdata(dai);
	u32 status = IEC958_AES0_CON_NOT_COPYRIGHT |
		     (IEC958_AES1_CON_IEC908_CD << 8) |
		     (IEC958_AES3_CON_FS_48000 << 24);

	writel(0, spdif->base + SPDIF_CLKCON);
	writel(SPDIF_SW_RESET, spdif->base + SPDIF_CON);
	udelay(10);
	/* PCM16, DMA, 256fs. The FIFO threshold encoding 7 selects 15. */
	writel(FIELD_PREP(SPDIF_FIFO_TH, 7) | SPDIF_USER_DATA | SPDIF_PCM,
	       spdif->base + SPDIF_CON);
	writel(status, spdif->base + SPDIF_CSTAS);
	return 0;
}

static int nx_spdif_trigger(struct snd_pcm_substream *substream, int cmd,
			    struct snd_soc_dai *dai)
{
	struct nx_spdif *spdif = snd_soc_dai_get_drvdata(dai);

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		writel(SPDIF_POWER, spdif->base + SPDIF_CLKCON);
		break;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		writel(0, spdif->base + SPDIF_CLKCON);
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static const struct snd_soc_dai_ops nx_spdif_ops = {
	.probe = nx_spdif_dai_probe,
	.startup = nx_spdif_startup,
	.shutdown = nx_spdif_shutdown,
	.prepare = nx_spdif_prepare,
	.trigger = nx_spdif_trigger,
};

static struct snd_soc_dai_driver nx_spdif_dai = {
	.name = "s5p6818-spdif-tx",
	.playback = {
		.stream_name = "SPDIF Playback",
		.channels_min = 2,
		.channels_max = 2,
		.rates = SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
	},
	.ops = &nx_spdif_ops,
};

static const struct snd_soc_component_driver nx_spdif_component = {
	.name = "s5p6818-spdif",
};

static void nx_spdif_disable(void *data)
{
	struct nx_spdif *spdif = data;

	writel(0, spdif->base + SPDIF_CLKCON);
	writel(0, spdif->clkgen + CLKGEN_ENABLE);
}

/* Older DTs supply PLL0 and the raw divider registers. */
static int nx_spdif_legacy_clock(struct platform_device *pdev, struct nx_spdif *spdif)
{
	struct device *dev = &pdev->dev;
	unsigned long rate, div;
	struct clk *pll;

	spdif->clkgen = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(spdif->clkgen))
		return PTR_ERR(spdif->clkgen);

	pll = devm_clk_get_enabled(dev, "pll0");
	if (IS_ERR(pll))
		return dev_err_probe(dev, PTR_ERR(pll), "PLL0 unavailable\n");

	/* CLKGEN11 source 0 is fixed PLL0. Leave the CPU PLL untouched. */
	rate = clk_get_rate(pll);
	div = DIV_ROUND_CLOSEST(rate, 48000 * 256);
	if (!div || div > 256 || abs((long)(rate / div) - 12288000) > 122880)
		return dev_err_probe(dev, -EINVAL, "unsupported PLL0 rate %lu\n", rate);

	writel(FIELD_PREP(CLKGEN_DIV, div - 1), spdif->clkgen + CLKGEN_SOURCE);
	writel(CLKGEN_RUN, spdif->clkgen + CLKGEN_ENABLE);
	return devm_add_action_or_reset(dev, nx_spdif_disable, spdif);
}

static int nx_spdif_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct reset_control *rst;
	struct nx_spdif *spdif;
	struct resource *res;
	int ret;

	spdif = devm_kzalloc(dev, sizeof(*spdif), GFP_KERNEL);
	if (!spdif)
		return -ENOMEM;

	platform_set_drvdata(pdev, spdif);
	spdif->base = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(spdif->base))
		return PTR_ERR(spdif->base);
	rst = devm_reset_control_get_exclusive_deasserted(dev, NULL);
	if (IS_ERR(rst))
		return dev_err_probe(dev, PTR_ERR(rst), "reset unavailable\n");

	spdif->mclk = devm_clk_get_optional(dev, "mclk");
	if (IS_ERR(spdif->mclk))
		return dev_err_probe(dev, PTR_ERR(spdif->mclk), "MCLK unavailable\n");
	if (!spdif->mclk) {
		ret = nx_spdif_legacy_clock(pdev, spdif);
		if (ret)
			return ret;
	}

	spdif->tx.addr = res->start + SPDIF_DATA;
	spdif->tx.addr_width = DMA_SLAVE_BUSWIDTH_2_BYTES;
	spdif->tx.maxburst = 1;
	ret = devm_snd_dmaengine_pcm_register(dev, NULL, 0);
	if (ret)
		return dev_err_probe(dev, ret, "PCM DMA unavailable\n");

	return devm_snd_soc_register_component(dev, &nx_spdif_component, &nx_spdif_dai, 1);
}

static const struct of_device_id nx_spdif_match[] = {
	{ .compatible = "nexell,s5p6818-spdif-tx" },
	{ }
};
MODULE_DEVICE_TABLE(of, nx_spdif_match);

static struct platform_driver nx_spdif_driver = {
	.probe = nx_spdif_probe,
	.driver = {
		.name = "s5p6818-spdif",
		.of_match_table = nx_spdif_match,
	},
};
module_platform_driver(nx_spdif_driver);

MODULE_DESCRIPTION("Nexell S5P6818 SPDIF transmitter");
MODULE_LICENSE("GPL");
