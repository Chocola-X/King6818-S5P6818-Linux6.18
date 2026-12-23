// SPDX-License-Identifier: GPL-2.0-only
/* KING6818 WM8960, GPIO D2/3 and I2S0. S5P6818 manual chapters 5 and 28. */
#include <linux/delay.h>
#include <linux/i2c-algo-bit.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/reset.h>
#include <sound/dmaengine_pcm.h>
#include <sound/soc.h>

#define CON		0x00
#define MODE		0x04
#define FIFO		0x08
#define TX_DMA		BIT(2)
#define RX_DMA		BIT(1)
#define RUN		BIT(0)
#define SCL		BIT(2)
#define SDA		BIT(3)
#define DAI_PINS	GENMASK(13, 9)

struct king_audio {
	void __iomem *gpio, *i2s, *clk;
	struct i2c_adapter bus;
	struct device_node *bus_node;
	struct i2c_algo_bit_data bit;
	struct snd_dmaengine_dai_dma_data tx, rx;
	spinlock_t lock;
	u32 active;
};

static void update(void __iomem *r, u32 mask, u32 val)
{
	writel((readl(r) & ~mask) | val, r);
}

/* Open drain: leave OUT low and switch only the direction. */
static void set_scl(void *data, int high)
{
	struct king_audio *a = data;

	update(a->gpio + 4, SCL, high ? 0 : SCL);
}

static void set_sda(void *data, int high)
{
	struct king_audio *a = data;

	update(a->gpio + 4, SDA, high ? 0 : SDA);
}

static int get_scl(void *data)
{
	struct king_audio *a = data;

	return !!(readl(a->gpio + 0x18) & SCL);
}

static int get_sda(void *data)
{
	struct king_audio *a = data;

	return !!(readl(a->gpio + 0x18) & SDA);
}

static int king_dai_probe(struct snd_soc_dai *dai)
{
	struct king_audio *a = snd_soc_dai_get_drvdata(dai);

	snd_soc_dai_init_dma_data(dai, &a->tx, &a->rx);
	return 0;
}

static int king_trigger(struct snd_pcm_substream *s, int cmd,
			struct snd_soc_dai *dai)
{
	struct king_audio *a = snd_soc_dai_get_drvdata(dai);
	bool tx = s->stream == SNDRV_PCM_STREAM_PLAYBACK;
	u32 bit = tx ? TX_DMA : RX_DMA;
	unsigned long flags;
	u32 mode;

	spin_lock_irqsave(&a->lock, flags);
	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
		writel(tx ? BIT(15) : BIT(7), a->i2s + FIFO);
		writel(0, a->i2s + FIFO);
		fallthrough;
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		a->active |= bit;
		break;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		a->active &= ~bit;
		break;
	default:
		spin_unlock_irqrestore(&a->lock, flags);
		return -EINVAL;
	}

	mode = a->active == RX_DMA ? BIT(8) :
		a->active == (TX_DMA | RX_DMA) ? BIT(9) : 0;
	writel(mode, a->i2s + MODE);
	writel(a->active ? a->active | RUN : 0, a->i2s + CON);
	spin_unlock_irqrestore(&a->lock, flags);
	return 0;
}

static const struct snd_soc_dai_ops king_ops = {
	.probe = king_dai_probe,
	.trigger = king_trigger,
};

static struct snd_soc_dai_driver king_dai = {
	.name = "king6818-i2s0",
	.ops = &king_ops,
	.playback = {
		.channels_min = 2, .channels_max = 2,
		.rates = SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
	},
	.capture = {
		.channels_min = 2, .channels_max = 2,
		.rates = SNDRV_PCM_RATE_48000,
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
	},
	.symmetric_rate = 1,
};

static const struct snd_soc_component_driver king_component = {
	.name = "king6818-i2s",
};

static void king_cleanup(void *data)
{
	struct king_audio *a = data;

	of_node_put(a->bus_node);
	writel(0, a->i2s + CON);
	writel(0, a->clk);
}

static void king_remove_bus(void *data)
{
	struct king_audio *a = data;

	i2c_del_adapter(&a->bus);
}

static int king_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct king_audio *a;
	struct resource *res;
	struct reset_control *rst;
	int ret;

	rst = devm_reset_control_get_exclusive(dev, NULL);
	if (IS_ERR(rst))
		return PTR_ERR(rst);

	a = devm_kzalloc(dev, sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;
	platform_set_drvdata(pdev, a);
	spin_lock_init(&a->lock);
	a->i2s = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(a->i2s))
		return PTR_ERR(a->i2s);
	a->clk = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(a->clk))
		return PTR_ERR(a->clk);
	a->gpio = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(a->gpio))
		return PTR_ERR(a->gpio);

	update(a->gpio + 4, SDA | SCL | DAI_PINS, 0);
	update(a->gpio, SDA | SCL, 0);
	update(a->gpio + 0x20, GENMASK(7, 4) | GENMASK(27, 18), 0x155 << 18);
	update(a->gpio + 0x60, DAI_PINS, 0);
	update(a->gpio + 0x64, DAI_PINS, DAI_PINS);
	if (!get_scl(a) || !get_sda(a))
		return dev_err_probe(dev, -EBUSY, "I2C0 lines not idle\n");

	/*
	 * Like the vendor kernel, use the SoC as clock provider. Source
	 * MCLK, BCLK and LRCLK from the same fixed PLL0, not CPU PLL1.
	 * 800 MHz / 65 / 256 gives about 48077 frames/s.
	 */
	writel(64 << 5, a->clk + 4);
	writel(7 << 2, a->clk + 12);
	writel(BIT(2), a->clk);
	ret = reset_control_deassert(rst);
	if (ret) {
		writel(0, a->clk);
		return ret;
	}
	udelay(10);
	writel(0, a->i2s + CON);
	writel(0, a->i2s + MODE);
	ret = devm_add_action_or_reset(dev, king_cleanup, a);
	if (ret)
		return ret;

	a->tx.addr = res->start + 0x10;
	a->tx.addr_width = DMA_SLAVE_BUSWIDTH_4_BYTES;
	a->tx.maxburst = 1;
	a->rx = a->tx;
	a->rx.addr = res->start + 0x14;

	a->bit = (struct i2c_algo_bit_data) {
		.data = a, .setscl = set_scl, .setsda = set_sda,
		.getscl = get_scl, .getsda = get_sda,
		.udelay = 5, .timeout = HZ / 10,
	};
	a->bus.owner = THIS_MODULE;
	a->bus.algo_data = &a->bit;
	a->bus.dev.parent = dev;
	a->bus_node = of_get_child_by_name(dev->of_node, "i2c");
	if (!a->bus_node)
		return -EINVAL;
	a->bus.dev.of_node = a->bus_node;
	strscpy(a->bus.name, "KING6818 audio I2C0");
	ret = i2c_bit_add_bus(&a->bus);
	if (ret)
		return ret;
	ret = devm_add_action_or_reset(dev, king_remove_bus, a);
	if (ret)
		return ret;
	ret = devm_snd_dmaengine_pcm_register(dev, NULL, 0);
	if (ret)
		return dev_err_probe(dev, ret, "DMA0 channels\n");
	return devm_snd_soc_register_component(dev, &king_component, &king_dai, 1);
}

static const struct of_device_id king_match[] = {
	{ .compatible = "king,king6818-i2s0" },
	{}
};
MODULE_DEVICE_TABLE(of, king_match);

static struct platform_driver king_driver = {
	.probe = king_probe,
	.driver = { .name = "king6818-i2s", .of_match_table = king_match },
};
module_platform_driver(king_driver);

MODULE_DESCRIPTION("KING6818 I2S0 with WM8960 control bus");
MODULE_LICENSE("GPL");
