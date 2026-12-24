// SPDX-License-Identifier: GPL-2.0-only
/* Nexell S5P6818 always-on seconds counter and alarm. */
#include <linux/interrupt.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeirq.h>
#include <linux/rtc.h>

#define CNT_SET		0x00
#define CNT_READ	0x04
#define ALARM		0x08
#define CTRL		0x0c
#define  WRITE_EN	BIT(0)
#define  ALARM_BUSY	BIT(3)
#define  CNT_BUSY	BIT(4)
#define INT_EN		0x10
#define INT_PEND	0x14
#define  INT_ALARM	BIT(1)

struct nx_rtc {
	void __iomem *base;
	struct rtc_device *rtc;
};

static int nx_wait(struct nx_rtc *nx, u32 mask)
{
	u32 v;

	return readl_poll_timeout(nx->base + CTRL, v, !(v & mask), 50, 100000);
}

static int nx_read_time(struct device *dev, struct rtc_time *tm)
{
	struct nx_rtc *nx = dev_get_drvdata(dev);

	rtc_time64_to_tm(readl(nx->base + CNT_READ), tm);
	return 0;
}

static int nx_set_time(struct device *dev, struct rtc_time *tm)
{
	struct nx_rtc *nx = dev_get_drvdata(dev);
	u32 ctrl;
	int ret;

	ret = nx_wait(nx, CNT_BUSY);
	if (ret)
		return ret;
	ctrl = readl(nx->base + CTRL) & ~WRITE_EN;
	writel(ctrl | WRITE_EN, nx->base + CTRL);
	writel(rtc_tm_to_time64(tm), nx->base + CNT_SET);
	ret = nx_wait(nx, CNT_BUSY);
	writel(ctrl, nx->base + CTRL);
	return ret ?: nx_wait(nx, CNT_BUSY);
}

static int nx_read_alarm(struct device *dev, struct rtc_wkalrm *alarm)
{
	struct nx_rtc *nx = dev_get_drvdata(dev);

	rtc_time64_to_tm(readl(nx->base + ALARM), &alarm->time);
	alarm->enabled = !!(readl(nx->base + INT_EN) & INT_ALARM);
	alarm->pending = !!(readl(nx->base + INT_PEND) & INT_ALARM);
	return 0;
}

static int nx_alarm_enable(struct device *dev, unsigned int enable)
{
	struct nx_rtc *nx = dev_get_drvdata(dev);

	writel(enable ? INT_ALARM : 0, nx->base + INT_EN);
	return 0;
}

static int nx_set_alarm(struct device *dev, struct rtc_wkalrm *alarm)
{
	struct nx_rtc *nx = dev_get_drvdata(dev);
	int ret;

	ret = nx_wait(nx, ALARM_BUSY);
	if (ret)
		return ret;
	nx_alarm_enable(dev, 0);
	writel(rtc_tm_to_time64(&alarm->time), nx->base + ALARM);
	ret = nx_wait(nx, ALARM_BUSY);
	if (ret)
		return ret;
	writel(INT_ALARM, nx->base + INT_PEND);
	return nx_alarm_enable(dev, alarm->enabled);
}

static irqreturn_t nx_irq(int irq, void *data)
{
	struct nx_rtc *nx = data;

	if (!(readl(nx->base + INT_PEND) & INT_ALARM))
		return IRQ_NONE;
	writel(INT_ALARM, nx->base + INT_PEND);
	rtc_update_irq(nx->rtc, 1, RTC_IRQF | RTC_AF);
	return IRQ_HANDLED;
}

static const struct rtc_class_ops nx_ops = {
	.read_time = nx_read_time,
	.set_time = nx_set_time,
	.read_alarm = nx_read_alarm,
	.set_alarm = nx_set_alarm,
	.alarm_irq_enable = nx_alarm_enable,
};

static int nx_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct nx_rtc *nx;
	int irq, ret;

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	nx = devm_kzalloc(dev, sizeof(*nx), GFP_KERNEL);
	if (!nx)
		return -ENOMEM;
	nx->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(nx->base))
		return PTR_ERR(nx->base);
	platform_set_drvdata(pdev, nx);
	nx->rtc = devm_rtc_allocate_device(dev);
	if (IS_ERR(nx->rtc))
		return PTR_ERR(nx->rtc);
	nx->rtc->ops = &nx_ops;
	nx->rtc->range_max = U32_MAX;

	/* Leave the battery-backed time and ALIVE wake policy alone. */
	writel(0, nx->base + INT_EN);
	writel(INT_ALARM | BIT(0), nx->base + INT_PEND);
	ret = devm_request_irq(dev, irq, nx_irq, 0, dev_name(dev), nx);
	if (ret)
		return ret;

	if (device_property_read_bool(dev, "wakeup-source")) {
		ret = devm_device_init_wakeup(dev);
		if (ret)
			return ret;
		ret = devm_pm_set_wake_irq(dev, irq);
		if (ret)
			return dev_err_probe(dev, ret, "cannot set alarm wake IRQ\n");
	}

	return devm_rtc_register_device(nx->rtc);
}

static const struct of_device_id nx_rtc_match[] = {
	{ .compatible = "nexell,s5p6818-rtc" },
	{}
};
MODULE_DEVICE_TABLE(of, nx_rtc_match);

static struct platform_driver nx_rtc_driver = {
	.probe = nx_probe,
	.driver = {
		.name = "s5p6818-rtc",
		.of_match_table = nx_rtc_match,
	},
};
module_platform_driver(nx_rtc_driver);

MODULE_DESCRIPTION("Nexell S5P6818 RTC");
MODULE_LICENSE("GPL");
