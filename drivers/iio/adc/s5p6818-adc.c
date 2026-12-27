// SPDX-License-Identifier: GPL-2.0-only
/* Nexell S5P6818 12-bit SAR ADC, direct conversions. */
#include <linux/clk.h>
#include <linux/iio/iio.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/reset.h>

#define ADC_CON		0x00
#define ADC_DATA	0x04
#define ADC_INTEN	0x08
#define ADC_PENDING	0x0c
#define ADC_PRESCALE	0x10
#define ADC_START	BIT(0)
#define ADC_DONE	BIT(0)
#define ADC_DIV_ENABLE	BIT(15)
#define ADC_CYCLES	6
#define ADC_MAX_RATE	200000

struct nx_adc {
	void __iomem *base;
	struct mutex lock; /* All inputs share a single converter. */
};

static int nx_sample(struct nx_adc *adc, unsigned int channel, int *val)
{
	u32 con = (ADC_CYCLES << 6) | (channel << 3);
	u32 pending;
	int ret;

	guard(mutex)(&adc->lock);
	writel(ADC_DONE, adc->base + ADC_PENDING);
	writel(con, adc->base + ADC_CON);
	writel(con | ADC_START, adc->base + ADC_CON);
	ret = readl_poll_timeout(adc->base + ADC_PENDING, pending,
				 pending & ADC_DONE, 2, 100000);
	if (ret)
		return ret;

	writel(ADC_DONE, adc->base + ADC_PENDING);
	*val = readl(adc->base + ADC_DATA) & GENMASK(11, 0);
	return 0;
}

static int nx_read(struct iio_dev *indio, const struct iio_chan_spec *chan,
		   int *val, int *val2, long mask)
{
	int ret;

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		ret = nx_sample(iio_priv(indio), chan->channel, val);
		return ret ?: IIO_VAL_INT;
	case IIO_CHAN_INFO_SCALE:
		*val = 1800;
		*val2 = 12;
		return IIO_VAL_FRACTIONAL_LOG2;
	default:
		return -EINVAL;
	}
}

#define NX_CHAN(n) { .type = IIO_VOLTAGE, .indexed = 1, .channel = (n), \
	.info_mask_separate = BIT(IIO_CHAN_INFO_RAW), \
	.info_mask_shared_by_type = BIT(IIO_CHAN_INFO_SCALE) }

static const struct iio_chan_spec nx_channels[] = {
	NX_CHAN(0), NX_CHAN(1), NX_CHAN(2), NX_CHAN(3),
	NX_CHAN(4), NX_CHAN(5), NX_CHAN(6), NX_CHAN(7),
};

static const struct iio_info nx_info = { .read_raw = nx_read };

static int nx_adc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct reset_control *rst;
	struct iio_dev *indio;
	struct nx_adc *adc;
	struct clk *clk;
	unsigned long div;
	int discard, ret;

	indio = devm_iio_device_alloc(dev, sizeof(*adc));
	if (!indio)
		return -ENOMEM;
	adc = iio_priv(indio);
	mutex_init(&adc->lock);
	adc->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(adc->base))
		return PTR_ERR(adc->base);
	clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "missing PCLK\n");
	div = DIV_ROUND_UP(clk_get_rate(clk), ADC_CYCLES * ADC_MAX_RATE);
	if (div < 20 || div > 256)
		return -ERANGE;
	rst = devm_reset_control_get_exclusive_deasserted(dev, NULL);
	if (IS_ERR(rst))
		return dev_err_probe(dev, PTR_ERR(rst), "ADC reset\n");

	writel(0, adc->base + ADC_INTEN);
	writel(ADC_CYCLES << 6, adc->base + ADC_CON);
	writel(div, adc->base + ADC_PRESCALE);
	writel(div | ADC_DIV_ENABLE, adc->base + ADC_PRESCALE);
	/* The first sample after power-up is invalid. */
	ret = nx_sample(adc, 0, &discard);
	if (ret)
		return dev_err_probe(dev, ret, "ADC not ready\n");

	indio->name = "s5p6818-adc";
	indio->modes = INDIO_DIRECT_MODE;
	indio->info = &nx_info;
	indio->channels = nx_channels;
	indio->num_channels = ARRAY_SIZE(nx_channels);
	return devm_iio_device_register(dev, indio);
}

static const struct of_device_id nx_adc_match[] = {
	{ .compatible = "nexell,s5p6818-adc" },
	{}
};
MODULE_DEVICE_TABLE(of, nx_adc_match);

static struct platform_driver nx_adc_driver = {
	.probe = nx_adc_probe,
	.driver = { .name = "s5p6818-adc", .of_match_table = nx_adc_match },
};
module_platform_driver(nx_adc_driver);

MODULE_DESCRIPTION("Nexell S5P6818 ADC");
MODULE_LICENSE("GPL");
