// SPDX-License-Identifier: GPL-2.0-only
/* S5P6818 main GPIO banks. ALIVE has a different register model. */
#include <linux/gpio/driver.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/pinctrl.h>
#include <linux/pinctrl/pinconf-generic.h>
#include <linux/pinctrl/pinmux.h>
#include <linux/platform_device.h>

#define OUT		0x00
#define OE		0x04
#define PAD		0x18
#define ALT		0x20
#define DRV1		0x48
#define DRV0		0x50
#define PULL_EN		0x60
#define PULL_OVERRIDE	0x64

#define B(n)	(32 + (n))
#define C(n)	(64 + (n))
#define D(n)	(96 + (n))
#define E(n)	(128 + (n))

struct nx_pads {
	void __iomem *base[5];
	raw_spinlock_t lock;
	struct gpio_chip gc;
	struct pinctrl_desc desc;
	struct pinctrl_pin_desc pins[160];
};

struct nx_group {
	const char *name;
	const unsigned int *pins;
	unsigned int count;
	unsigned int alt;
};

static const unsigned int rgmii[] = {
	E(7), E(8), E(9), E(10), E(11), E(14), E(15), E(16),
	E(17), E(18), E(19), E(20), E(21), E(24),
};
static const unsigned int sdmmc2[] = { C(18), C(19), C(20), C(21), C(22), C(23) };
static const unsigned int i2s0[] = { D(9), D(10), D(11), D(12), D(13) };
static const unsigned int i2c0[] = { D(2), D(3) };

#define NX_GROUP(n, a) { #n, n, ARRAY_SIZE(n), a }
static const struct nx_group groups[] = {
	NX_GROUP(rgmii, 1),
	NX_GROUP(sdmmc2, 2),
	NX_GROUP(i2s0, 1),
	NX_GROUP(i2c0, 1),
	{ "i2c0-stop", i2c0 + 1, 1, 0 },
};

static void nx_update(void __iomem *reg, u32 mask, u32 value)
{
	writel((readl(reg) & ~mask) | (value & mask), reg);
}

static void nx_alt(void __iomem *base, unsigned int pin, u32 alt)
{
	unsigned int shift = pin % 16 * 2;

	nx_update(base + ALT + (pin % 32 / 16) * 4, 3U << shift, alt << shift);
}

static int nx_count(struct pinctrl_dev *pctldev)
{
	return ARRAY_SIZE(groups);
}

static const char *nx_name(struct pinctrl_dev *pctldev, unsigned int sel)
{
	return groups[sel].name;
}

static int nx_pins(struct pinctrl_dev *pctldev, unsigned int sel,
		   const unsigned int **pins, unsigned int *count)
{
	*pins = groups[sel].pins;
	*count = groups[sel].count;
	return 0;
}

static int nx_groups(struct pinctrl_dev *pctldev, unsigned int sel,
		     const char * const **names, unsigned int *count)
{
	*names = &groups[sel].name;
	*count = 1;
	return 0;
}

static int nx_mux(struct pinctrl_dev *pctldev, unsigned int func, unsigned int sel)
{
	struct nx_pads *p = pinctrl_dev_get_drvdata(pctldev);
	const struct nx_group *group = &groups[sel];
	unsigned long flags;
	unsigned int i;

	if (func != sel)
		return -EINVAL;
	raw_spin_lock_irqsave(&p->lock, flags);
	for (i = 0; i < group->count; i++) {
		unsigned int pin = group->pins[i];
		void __iomem *base = p->base[pin / 32];
		u32 bit = BIT(pin % 32);

		/* Keep the GPIO latch for the I2C STOP workaround. */
		if (group->alt)
			nx_update(base + OE, bit, 0);
		nx_alt(base, pin, group->alt);
		nx_update(base + PULL_EN, bit, 0);
		nx_update(base + PULL_OVERRIDE, bit, bit);
		if (group->pins == rgmii) {
			nx_update(base + DRV1, bit, pin == E(24) ? 0 : bit);
			nx_update(base + DRV0, bit, bit);
			nx_update(base + DRV1 + 4, bit, bit);
			nx_update(base + DRV0 + 4, bit, bit);
		}
	}
	raw_spin_unlock_irqrestore(&p->lock, flags);
	return 0;
}

static const struct pinctrl_ops nx_pctl_ops = {
	.get_groups_count = nx_count,
	.get_group_name = nx_name,
	.get_group_pins = nx_pins,
	.dt_node_to_map = pinconf_generic_dt_node_to_map_group,
	.dt_free_map = pinconf_generic_dt_free_map,
};

static const struct pinmux_ops nx_mux_ops = {
	.get_functions_count = nx_count,
	.get_function_name = nx_name,
	.get_function_groups = nx_groups,
	.set_mux = nx_mux,
};

/* Only expose lines with verified GPIO mux and ownership on this board. */
static int nx_valid(struct gpio_chip *gc, unsigned long *mask, unsigned int n)
{
	bitmap_zero(mask, n);
	set_bit(B(8), mask);
	set_bit(C(15), mask);
	set_bit(C(16), mask);
	set_bit(D(2), mask);
	set_bit(D(3), mask);
	set_bit(E(22), mask);
	return 0;
}

static int nx_read(struct gpio_chip *gc, unsigned int pin, unsigned int reg)
{
	struct nx_pads *p = gpiochip_get_data(gc);

	return !!(readl(p->base[pin / 32] + reg) & BIT(pin % 32));
}

static int nx_get(struct gpio_chip *gc, unsigned int pin)
{
	return nx_read(gc, pin, PAD);
}

static int nx_direction(struct gpio_chip *gc, unsigned int pin)
{
	return nx_read(gc, pin, OE) ? GPIO_LINE_DIRECTION_OUT : GPIO_LINE_DIRECTION_IN;
}

static int nx_drive(struct gpio_chip *gc, unsigned int pin, int value, int output)
{
	struct nx_pads *p = gpiochip_get_data(gc);
	void __iomem *base = p->base[pin / 32];
	u32 bit = BIT(pin % 32);
	unsigned long flags;

	raw_spin_lock_irqsave(&p->lock, flags);
	if (output)
		nx_update(base + OUT, bit, value ? bit : 0);
	if (output >= 0) {
		nx_update(base + OE, bit, output ? bit : 0);
		/* D2/D3 are switched together by the I2C pinctrl states. */
		if (pin != D(2) && pin != D(3))
			nx_alt(base, pin, pin / 32 == 2 ? 1 : 0);
	}
	raw_spin_unlock_irqrestore(&p->lock, flags);
	return 0;
}

static int nx_set(struct gpio_chip *gc, unsigned int pin, int value)
{
	return nx_drive(gc, pin, value, -1);
}

static int nx_input(struct gpio_chip *gc, unsigned int pin)
{
	return nx_drive(gc, pin, 0, 0);
}

static int nx_output(struct gpio_chip *gc, unsigned int pin, int value)
{
	return nx_drive(gc, pin, value, 1);
}

static int nx_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pinctrl_dev *pctldev;
	struct nx_pads *p;
	unsigned int i;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	raw_spin_lock_init(&p->lock);
	for (i = 0; i < ARRAY_SIZE(p->base); i++) {
		p->base[i] = devm_platform_ioremap_resource(pdev, i);
		if (IS_ERR(p->base[i]))
			return PTR_ERR(p->base[i]);
	}
	for (i = 0; i < ARRAY_SIZE(p->pins); i++) {
		p->pins[i].number = i;
		p->pins[i].name = devm_kasprintf(dev, GFP_KERNEL, "%c%u",
						  'A' + i / 32, i % 32);
		if (!p->pins[i].name)
			return -ENOMEM;
	}
	p->desc.name = dev_name(dev);
	p->desc.owner = THIS_MODULE;
	p->desc.pins = p->pins;
	p->desc.npins = ARRAY_SIZE(p->pins);
	p->desc.pctlops = &nx_pctl_ops;
	p->desc.pmxops = &nx_mux_ops;
	pctldev = devm_pinctrl_register(dev, &p->desc, p);
	if (IS_ERR(pctldev))
		return PTR_ERR(pctldev);
	p->gc = (struct gpio_chip) {
		.label = dev_name(dev), .parent = dev, .owner = THIS_MODULE,
		.base = -1, .ngpio = ARRAY_SIZE(p->pins),
		.init_valid_mask = nx_valid,
		.get = nx_get, .set = nx_set, .get_direction = nx_direction,
		.direction_input = nx_input, .direction_output = nx_output,
	};
	return devm_gpiochip_add_data(dev, &p->gc, p);
}

static const struct of_device_id nx_match[] = {
	{ .compatible = "nexell,s5p6818-pinctrl" },
	{}
};

static struct platform_driver nx_driver = {
	.probe = nx_probe,
	.driver = {
		.name = "s5p6818-pinctrl",
		.of_match_table = nx_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(nx_driver);
