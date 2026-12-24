// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (C) 2016 Nexell Co., Ltd. Original driver by Youngbok Park. */
/* S5P6818 single CPU bring-up, based on Nexell's s5pxx18_timer.c.
 * Firmware leaves TIMER running from 200 MHz PCLK. Channels 0 and 1
 * share a prescaler. Leave the other channels untouched.
 */
#include <linux/clk.h>
#include <linux/clockchips.h>
#include <linux/clocksource.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/sched_clock.h>
#include <clocksource/arm_arch_timer.h>

#define TCFG0		0x00
#define TCFG1		0x04
#define TCON		0x08
#define TCNTB(n)	(0x0c + 12 * (n))
#define TCMPB(n)	(0x10 + 12 * (n))
#define TCNTO0		0x14
#define CSTAT		0x44
#define PRESCALE	20

static void __iomem *base;
static u32 rate;

static u64 notrace nx_count(void)
{
	return (u32)~readl_relaxed(base + TCNTO0);
}

/* Low five bits enable IRQs, next five are write-one-to-clear. */
static void nx_ack(bool enable)
{
	u32 mask = readl_relaxed(base + CSTAT) & GENMASK(4, 2);

	writel_relaxed(mask | BIT(6) | (enable ? BIT(1) : 0), base + CSTAT);
}

static void nx_reload(int ch, u32 ticks)
{
	int shift = ch ? 8 : 0;
	u32 ctl = readl_relaxed(base + TCON) & ~(0xf << shift);

	writel_relaxed(ctl, base + TCON);
	writel_relaxed(ticks - 1, base + TCNTB(ch));
	writel_relaxed(ticks - 1, base + TCMPB(ch));
	writel_relaxed(ctl | (2 << shift), base + TCON);
	writel_relaxed(ctl | (9 << shift), base + TCON);
}

static int nx_shutdown(struct clock_event_device *evt)
{
	nx_ack(false);
	writel_relaxed(readl_relaxed(base + TCON) & ~BIT(8), base + TCON);
	return 0;
}

static int nx_periodic(struct clock_event_device *evt)
{
	nx_shutdown(evt);
	nx_reload(1, DIV_ROUND_CLOSEST(rate, HZ));
	nx_ack(true);
	return 0;
}

static struct clock_event_device nx_event = {
	.name = "s5p6818-timer1",
	.features = CLOCK_EVT_FEAT_PERIODIC,
	.rating = 50, /* Below dummy_timer so timer1 broadcasts ticks. */
	.set_state_shutdown = nx_shutdown,
	.set_state_periodic = nx_periodic,
};

static irqreturn_t nx_irq(int irq, void *data)
{
	nx_ack(true);
	nx_event.event_handler(&nx_event);
	return IRQ_HANDLED;
}

static int __init nx_init(struct device_node *np)
{
	struct clk *clk;
	u32 pclk, val;
	int ret, irq;

	if (of_property_present(np, "clocks")) {
		clk = of_clk_get(np, 0);
		if (IS_ERR(clk))
			return PTR_ERR(clk);
		pclk = clk_get_rate(clk);
		clk_put(clk);
	} else if (of_property_read_u32(np, "clock-frequency", &pclk)) {
		return -EINVAL;
	}
	if (!pclk)
		return -EINVAL;
	irq = irq_of_parse_and_map(np, 0);
	if (!irq)
		return -EINVAL;
	base = of_iomap(np, 0);
	if (!base)
		return -ENOMEM;

	nx_shutdown(&nx_event);
	val = readl(base + TCFG0) & ~0xff;
	writel(val | (PRESCALE - 1), base + TCFG0);
	writel(readl(base + TCFG1) & ~0xff, base + TCFG1);
	rate = pclk / PRESCALE;
	nx_reload(0, 0); /* unsigned wrap loads 0xffffffff */
	ret = clocksource_mmio_init(base + TCNTO0, "s5p6818-timer0", rate,
				    300, 32, clocksource_mmio_readl_down);
	if (ret)
		return ret;
	sched_clock_register(nx_count, 32, rate);
	arch_timer_read_counter = nx_count;
	s5p6818_counter_rate = rate;

	ret = request_irq(irq, nx_irq, IRQF_TIMER | IRQF_NOBALANCING,
			  "s5p6818-timer1", &nx_event);
	if (ret)
		panic("S5P6818 timer IRQ unavailable: %d", ret);
	nx_event.cpumask = cpumask_of(0);
	nx_event.irq = irq;
	clockevents_config_and_register(&nx_event, rate, 16, U32_MAX);
	return 0;
}
TIMER_OF_DECLARE(s5p6818, "nexell,s5p6818-timer", nx_init);
