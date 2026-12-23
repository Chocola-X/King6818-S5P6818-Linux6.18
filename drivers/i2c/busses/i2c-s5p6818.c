// SPDX-License-Identifier: GPL-2.0-only
/* S5P6818 master. Hardware single transfers, GPIO-assisted STOP as in the BSP. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/iopoll.h>
#include <linux/i2c-algo-bit.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/reset.h>

#define ICCR	0x00
#define  CLEAR	BIT(8)
#define  ACK	BIT(7)
#define  DIV256	BIT(6)
#define  ENABLE	BIT(5)
#define  PEND	BIT(4)
#define ICSR	0x04
#define  TX	(3 << 6)
#define  RX	(2 << 6)
#define  START	BIT(5)
#define  OUTPUT	BIT(4)
#define  LOST	BIT(3)
#define  NACK	BIT(0)
#define DATA	0x0c
#define STOPCON	0x10
#define  LAST	BIT(2)
#define  RELEASE BIT(0)

struct nx_i2c {
	void __iomem *base;
	struct pinctrl *pctl;
	struct pinctrl_state *normal, *stop, *gpio;
	struct i2c_algo_bit_data bit;
	struct gpio_desc *sda, *scl;
	struct i2c_adapter adap;
	u32 control;
};

static int nx_wait(struct nx_i2c *i2c, bool ack)
{
	u32 status;
	int ret;

	ret = readl_poll_timeout_atomic(i2c->base + ICCR, status,
					status & PEND, 2, 2000);
	if (ret)
		return ret;
	status = readl(i2c->base + ICSR);
	if (status & LOST)
		return -EAGAIN;
	return ack && (status & NACK) ? -ENXIO : 0;
}

static int nx_stop(struct nx_i2c *i2c, u32 mode)
{
	int ret, level;

	/* Preload the low latch before handing SDA to GPIO. */
	ret = gpiod_direction_output(i2c->sda, 0);
	if (!ret)
		ret = pinctrl_select_state(i2c->pctl, i2c->stop);
	udelay(2);
	writel(RELEASE, i2c->base + STOPCON);
	writel(mode, i2c->base + ICSR);
	writel(CLEAR, i2c->base + ICCR);
	if (!ret)
		ret = read_poll_timeout(gpiod_get_value, level, level > 0,
					2, 10000, false, i2c->scl);
	udelay(2);
	if (gpiod_direction_input(i2c->sda) && !ret)
		ret = -EIO;
	udelay(5);
	if (pinctrl_select_state(i2c->pctl, i2c->normal) && !ret)
		ret = -EIO;
	return ret;
}

/* The controller lacks repeated START. Keep the adapter lock across
 * the entire combined transaction and release high levels, never drive them.
 */
static void nx_line(struct gpio_desc *line, int high)
{
	if (high)
		gpiod_direction_input(line);
	else
		gpiod_direction_output(line, 0);
}

static void nx_sda(void *data, int high)
{
	struct nx_i2c *i2c = data;

	nx_line(i2c->sda, high);
}

static void nx_scl(void *data, int high)
{
	struct nx_i2c *i2c = data;

	nx_line(i2c->scl, high);
}

static int nx_getsda(void *data)
{
	struct nx_i2c *i2c = data;

	return gpiod_get_value(i2c->sda);
}

static int nx_getscl(void *data)
{
	struct nx_i2c *i2c = data;

	return gpiod_get_value(i2c->scl);
}

static int nx_combined(struct nx_i2c *i2c, struct i2c_msg *msgs, int num)
{
	int ret, restore;

	ret = pinctrl_select_state(i2c->pctl, i2c->gpio);
	if (!ret) {
		ret = i2c_bit_algo.xfer(&i2c->adap, msgs, num);
		nx_sda(i2c, 1);
		nx_scl(i2c, 1);
	}
	restore = pinctrl_select_state(i2c->pctl, i2c->normal);
	return restore ?: ret;
}

static int nx_xfer(struct i2c_adapter *adap, struct i2c_msg *msg, int num)
{
	struct nx_i2c *i2c = i2c_get_adapdata(adap);
	bool read = msg->flags & I2C_M_RD;
	u32 mode = read ? RX : TX;
	void __iomem *base = i2c->base;
	int ret, end, i;

	for (i = 0; i < num; i++)
		if (!msg[i].len || msg[i].flags &
		    ~(I2C_M_RD | I2C_M_DMA_SAFE | I2C_M_STOP))
			return -EOPNOTSUPP;
	if (gpiod_get_value(i2c->scl) != 1 || gpiod_get_value(i2c->sda) != 1)
		return -EBUSY;
	if (num > 1)
		return nx_combined(i2c, msg, num);

	writel(i2c->control, base + ICCR);
	writel(OUTPUT, base + ICSR);
	writel(i2c_8bit_addr_from_msg(msg), base + DATA);
	writel(i2c->control | ENABLE, base + ICCR);
	writel(mode | OUTPUT | START, base + ICSR);
	ret = nx_wait(i2c, true);
	for (i = 0; !ret && i < msg->len; i++) {
		bool last = i + 1 == msg->len;
		u32 ctrl = i2c->control | ENABLE;

		if (!read)
			writel(msg->buf[i], base + DATA);
		else if (!last)
			ctrl |= ACK;
		writel(ctrl | PEND, base + ICCR);
		/* STOPCON[2] during TX loses the final pending event. */
		if (read && last)
			writel(LAST, base + STOPCON);
		writel(ctrl | CLEAR, base + ICCR);
		ret = nx_wait(i2c, !read);
		if (!ret && read)
			msg->buf[i] = readl(base + DATA);
	}
	if (ret == -EAGAIN) {
		writel(0, base + ICSR);
		writel(CLEAR, base + ICCR);
		return ret;
	}
	end = nx_stop(i2c, mode);
	return ret ?: end ?: 1;
}

static u32 nx_functions(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C;
}

static const struct i2c_algorithm nx_algo = {
	.xfer = nx_xfer,
	.functionality = nx_functions,
};

static const struct i2c_adapter_quirks nx_quirks = {
	.flags = I2C_AQ_NO_ZERO_LEN,
};

static int nx_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct reset_control *rst;
	struct nx_i2c *i2c;
	void __iomem *gate;
	struct clk *clk;
	u32 rate, div;
	int ret;

	i2c = devm_kzalloc(dev, sizeof(*i2c), GFP_KERNEL);
	if (!i2c)
		return -ENOMEM;
	i2c->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(i2c->base))
		return PTR_ERR(i2c->base);
	gate = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(gate))
		return PTR_ERR(gate);
	clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	if (device_property_read_u32(dev, "clock-frequency", &rate) ||
	    rate < 50000 || rate > 400000)
		return -EINVAL;
	div = DIV_ROUND_UP(clk_get_rate(clk), 256 * rate);
	if (div < 2 || div > 16)
		return -EINVAL;
	i2c->control = DIV256 | (div - 1);
	i2c->pctl = devm_pinctrl_get(dev);
	if (IS_ERR(i2c->pctl))
		return PTR_ERR(i2c->pctl);
	i2c->normal = pinctrl_lookup_state(i2c->pctl, PINCTRL_STATE_DEFAULT);
	if (IS_ERR(i2c->normal))
		return PTR_ERR(i2c->normal);
	i2c->stop = pinctrl_lookup_state(i2c->pctl, "stop");
	if (IS_ERR(i2c->stop))
		return PTR_ERR(i2c->stop);
	i2c->gpio = pinctrl_lookup_state(i2c->pctl, "gpio");
	if (IS_ERR(i2c->gpio))
		return PTR_ERR(i2c->gpio);
	i2c->sda = devm_gpiod_get(dev, "sda", GPIOD_IN);
	if (IS_ERR(i2c->sda))
		return PTR_ERR(i2c->sda);
	i2c->scl = devm_gpiod_get(dev, "scl", GPIOD_IN);
	if (IS_ERR(i2c->scl))
		return PTR_ERR(i2c->scl);
	rst = devm_reset_control_get_exclusive(dev, NULL);
	if (IS_ERR(rst))
		return PTR_ERR(rst);
	writel(readl(gate) | BIT(3), gate);
	ret = reset_control_deassert(rst);
	if (ret)
		return ret;
	udelay(10);
	writel(0, i2c->base + ICSR);
	writel(CLEAR, i2c->base + ICCR);

	i2c->bit = (struct i2c_algo_bit_data) {
		.data = i2c, .setsda = nx_sda, .setscl = nx_scl,
		.getsda = nx_getsda, .getscl = nx_getscl,
		.udelay = max(5U, DIV_ROUND_UP(500000U, rate)),
		.timeout = HZ / 10,
	};
	i2c->adap.algo_data = &i2c->bit;
	i2c->adap.owner = THIS_MODULE;
	i2c->adap.dev.parent = dev;
	i2c->adap.dev.of_node = dev->of_node;
	i2c->adap.algo = &nx_algo;
	i2c->adap.quirks = &nx_quirks;
	i2c_set_adapdata(&i2c->adap, i2c);
	strscpy(i2c->adap.name, "S5P6818 I2C");
	return devm_i2c_add_adapter(dev, &i2c->adap);
}

static const struct of_device_id nx_matches[] = {
	{ .compatible = "nexell,s5p6818-i2c" },
	{}
};
MODULE_DEVICE_TABLE(of, nx_matches);

static struct platform_driver nx_driver = {
	.probe = nx_probe,
	.driver = {
		.name = "s5p6818-i2c",
		.of_match_table = nx_matches,
	},
};
module_platform_driver(nx_driver);
MODULE_DESCRIPTION("Nexell S5P6818 hybrid I2C controller");
MODULE_LICENSE("GPL");
