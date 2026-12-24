// SPDX-License-Identifier: GPL-2.0-only
/* S5P6818 main GPIO banks. ALIVE has a different register model. */
#include <linux/gpio/driver.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irqchip/chained_irq.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/regmap.h>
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

#define A(n)	(n)
#define B(n)	(32 + (n))
#define C(n)	(64 + (n))
#define D(n)	(96 + (n))
#define E(n)	(128 + (n))

struct nx_pads {
	void __iomem *base[6];
	void __iomem *pmu;
	unsigned int parents[6];
	unsigned int map[166];
	raw_spinlock_t lock;
	struct gpio_chip gc;
	struct pinctrl_desc desc;
	struct pinctrl_pin_desc pins[166];
	const char *names[160];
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
static const unsigned int sdmmc0[] = { A(29), A(31), B(1), B(3), B(5), B(7) };
static const unsigned int sdmmc2[] = { C(18), C(19), C(20), C(21), C(22), C(23) };
static const unsigned int i2s0[] = { D(9), D(10), D(11), D(12), D(13) };
static const unsigned int i2c1[] = { D(4), D(5) };
static const unsigned int i2c2[] = { D(6), D(7) };
static const unsigned int i2c0[] = { D(2), D(3) };

#define NX_GROUP(n, a) { #n, n, ARRAY_SIZE(n), a }
static const struct nx_group groups[] = {
	NX_GROUP(rgmii, 1),
	NX_GROUP(sdmmc0, 1),
	NX_GROUP(sdmmc2, 2),
	NX_GROUP(i2s0, 1),
	NX_GROUP(i2c0, 1),
	{ "i2c0-stop", i2c0 + 1, 1, 0 },
	{ "i2c0-gpio", i2c0, 2, 0 },
	NX_GROUP(i2c1, 1),
	{ "i2c1-stop", i2c1 + 1, 1, 0 },
	{ "i2c1-gpio", i2c1, 2, 0 },
	NX_GROUP(i2c2, 1),
	{ "i2c2-stop", i2c2 + 1, 1, 0 },
	{ "i2c2-gpio", i2c2, 2, 0 },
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

static const char * const nx_alts[] = { "alt0", "alt1", "alt2", "alt3" };

static int nx_group_count(struct pinctrl_dev *pctldev)
{
	struct nx_pads *p = pinctrl_dev_get_drvdata(pctldev);

	return ARRAY_SIZE(groups) + ARRAY_SIZE(p->names);
}

static int nx_function_count(struct pinctrl_dev *pctldev)
{
	return ARRAY_SIZE(groups) + ARRAY_SIZE(nx_alts);
}

static const char *nx_name(struct pinctrl_dev *pctldev, unsigned int sel)
{
	struct nx_pads *p = pinctrl_dev_get_drvdata(pctldev);

	if (sel >= ARRAY_SIZE(groups))
		return p->names[sel - ARRAY_SIZE(groups)];
	return groups[sel].name;
}

static const char *nx_function(struct pinctrl_dev *pctldev, unsigned int sel)
{
	if (sel >= ARRAY_SIZE(groups))
		return nx_alts[sel - ARRAY_SIZE(groups)];
	return groups[sel].name;
}

static int nx_pins(struct pinctrl_dev *pctldev, unsigned int sel,
		   const unsigned int **pins, unsigned int *count)
{
	struct nx_pads *p = pinctrl_dev_get_drvdata(pctldev);

	if (sel >= ARRAY_SIZE(groups)) {
		*pins = &p->pins[sel - ARRAY_SIZE(groups)].number;
		*count = 1;
		return 0;
	}
	*pins = groups[sel].pins;
	*count = groups[sel].count;
	return 0;
}

static int nx_groups(struct pinctrl_dev *pctldev, unsigned int sel,
		     const char * const **names, unsigned int *count)
{
	struct nx_pads *p = pinctrl_dev_get_drvdata(pctldev);

	if (sel >= ARRAY_SIZE(groups)) {
		*names = p->names;
		*count = ARRAY_SIZE(p->names);
		return 0;
	}
	*names = &groups[sel].name;
	*count = 1;
	return 0;
}

static int nx_mux(struct pinctrl_dev *pctldev, unsigned int func, unsigned int sel)
{
	struct nx_pads *p = pinctrl_dev_get_drvdata(pctldev);
	const struct nx_group *group;
	unsigned long flags;
	unsigned int i;

	if (sel >= ARRAY_SIZE(groups)) {
		unsigned int pin = sel - ARRAY_SIZE(groups);

		if (func < ARRAY_SIZE(groups))
			return -EINVAL;
		raw_spin_lock_irqsave(&p->lock, flags);
		nx_alt(p->base[pin / 32], pin, func - ARRAY_SIZE(groups));
		raw_spin_unlock_irqrestore(&p->lock, flags);
		return 0;
	}
	if (func != sel)
		return -EINVAL;
	group = &groups[sel];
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
	.get_groups_count = nx_group_count,
	.get_group_name = nx_name,
	.get_group_pins = nx_pins,
	.dt_node_to_map = pinconf_generic_dt_node_to_map_group,
	.dt_free_map = pinconf_generic_dt_free_map,
};

static const struct pinmux_ops nx_mux_ops = {
	.get_functions_count = nx_function_count,
	.get_function_name = nx_function,
	.get_function_groups = nx_groups,
	.set_mux = nx_mux,
};

#define DET_MODE	0x08
#define INT_EN		0x10
#define PENDING		0x14
#define DET_EXT		0x28
#define DET_EN		0x3c
#define ALV_DET_RST	0x4c
#define ALV_INT_RST	0x58
#define ALV_PENDING	0x64
#define ALV_OE_RST	0x74
#define ALV_OUT_RST	0x8c

/* ALIVE uses reset/set/read triplets behind a write gate. */
static void nx_alive_bit(void __iomem *base, u32 offset, u32 mask, bool on)
{
	writel(mask, base + offset + (on ? 4 : 0));
}

static u32 nx_unlock(void __iomem *base)
{
	u32 gate = readl(base);

	writel(gate | BIT(0), base);
	return gate;
}

static unsigned int nx_gpio_alt(unsigned int pin)
{
	static const u8 special[] = { 2, 2, 1, 2, 1, 2, 1, 2, 1 };

	if (pin >= B(11) && pin <= B(19))
		return special[pin - B(11)];
	return (pin >= B(20) && pin < C(28)) || pin >= E(25);
}

static int nx_read(struct gpio_chip *gc, unsigned int pin, unsigned int reg)
{
	struct nx_pads *p = gpiochip_get_data(gc);

	if (pin >= 160)
		reg = reg == OE ? 0x7c : 0x11c;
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
	if (pin >= 160) {
		u32 gate = nx_unlock(base);

		if (output)
			nx_alive_bit(base, ALV_OUT_RST, bit, value);
		if (output >= 0)
			nx_alive_bit(base, ALV_OE_RST, bit, output);
		writel(gate, base);
	} else {
		if (output)
			nx_update(base + OUT, bit, value ? bit : 0);
		if (output >= 0) {
			nx_update(base + OE, bit, output ? bit : 0);
			/* The I2C adapters switch their own pins together. */
			if (pin < D(2) || pin > D(7))
				nx_alt(base, pin, nx_gpio_alt(pin));
		}
	}
	raw_spin_unlock_irqrestore(&p->lock, flags);
	return 0;
}

static void nx_irq_gate(struct irq_data *d, bool on)
{
	struct gpio_chip *gc = irq_data_get_irq_chip_data(d);
	struct nx_pads *p = gpiochip_get_data(gc);
	unsigned int pin = irqd_to_hwirq(d);
	void __iomem *base = p->base[pin / 32];
	u32 bit = BIT(pin % 32);
	unsigned long flags;

	if (on)
		gpiochip_enable_irq(gc, pin);
	raw_spin_lock_irqsave(&p->lock, flags);
	if (pin >= 160) {
		u32 gate = nx_unlock(base);

		nx_alive_bit(base, ALV_DET_RST, bit, on);
		nx_alive_bit(base, ALV_INT_RST, bit, on);
		writel(gate, base);
	} else {
		nx_update(base + DET_EN, bit, on ? bit : 0);
		nx_update(base + INT_EN, bit, on ? bit : 0);
	}
	raw_spin_unlock_irqrestore(&p->lock, flags);
	if (!on)
		gpiochip_disable_irq(gc, pin);
}

static void nx_mask(struct irq_data *d)
{
	nx_irq_gate(d, false);
}

static void nx_unmask(struct irq_data *d)
{
	nx_irq_gate(d, true);
}

static void nx_ack(struct irq_data *d)
{
	struct gpio_chip *gc = irq_data_get_irq_chip_data(d);
	struct nx_pads *p = gpiochip_get_data(gc);
	unsigned int pin = irqd_to_hwirq(d);
	void __iomem *base = p->base[pin / 32];
	unsigned long flags;
	u32 gate;

	if (pin < 160) {
		writel(BIT(pin % 32), base + PENDING);
		readl(base + PENDING);
		return;
	}
	raw_spin_lock_irqsave(&p->lock, flags);
	gate = nx_unlock(base);
	writel(BIT(pin % 32), base + ALV_PENDING);
	writel(gate, base);
	raw_spin_unlock_irqrestore(&p->lock, flags);
}

static int nx_type(struct irq_data *d, unsigned int type)
{
	struct gpio_chip *gc = irq_data_get_irq_chip_data(d);
	struct nx_pads *p = gpiochip_get_data(gc);
	unsigned int pin = irqd_to_hwirq(d);
	void __iomem *base = p->base[pin / 32];
	u32 bit = BIT(pin % 32), mode;
	unsigned long flags;

	switch (type & IRQ_TYPE_SENSE_MASK) {
	case IRQ_TYPE_LEVEL_LOW:
		mode = 0;
		break;
	case IRQ_TYPE_LEVEL_HIGH:
		mode = 1;
		break;
	case IRQ_TYPE_EDGE_FALLING:
		mode = 2;
		break;
	case IRQ_TYPE_EDGE_RISING:
		mode = 3;
		break;
	case IRQ_TYPE_EDGE_BOTH:
		mode = 4;
		break;
	default:
		return -EINVAL;
	}

	raw_spin_lock_irqsave(&p->lock, flags);
	if (pin >= 160) {
		u32 gate = nx_unlock(base);
		u32 modes = mode == 4 ? BIT(2) | BIT(3) : BIT(mode);
		unsigned int i;

		nx_alive_bit(base, ALV_OE_RST, bit, false);
		for (i = 0; i < 6; i++)
			nx_alive_bit(base, 4 + i * 12, bit, modes & BIT(i));
		writel(bit, base + ALV_PENDING);
		writel(gate, base);
	} else {
		unsigned int shift = (pin % 16) * 2;

		nx_update(base + OE, bit, 0);
		nx_alt(base, pin, nx_gpio_alt(pin));
		nx_update(base + DET_MODE + (pin % 32 / 16) * 4,
			  3U << shift, (mode & 3) << shift);
		nx_update(base + DET_EXT, bit, mode == 4 ? bit : 0);
		writel(bit, base + PENDING);
	}
	raw_spin_unlock_irqrestore(&p->lock, flags);
	irq_set_handler_locked(d, mode > 1 ? handle_edge_irq : handle_level_irq);
	return 0;
}

static int nx_set_wake(struct irq_data *d, unsigned int on)
{
	struct gpio_chip *gc = irq_data_get_irq_chip_data(d);
	struct nx_pads *p = gpiochip_get_data(gc);

	/* Only ALIVE retains its edge detector during low-power entry. */
	if (irqd_to_hwirq(d) < 160)
		return -EINVAL;

	return irq_set_irq_wake(p->parents[5], on);
}

static const struct irq_chip nx_irq_chip = {
	.name = "s5p6818-gpio",
	.irq_ack = nx_ack,
	.irq_mask = nx_mask,
	.irq_unmask = nx_unmask,
	.irq_set_type = nx_type,
	.irq_set_wake = nx_set_wake,
	.flags = IRQCHIP_IMMUTABLE | IRQCHIP_SET_TYPE_MASKED,
	GPIOCHIP_IRQ_RESOURCE_HELPERS,
};

static void nx_parent(struct irq_desc *desc)
{
	struct gpio_chip *gc = irq_desc_get_handler_data(desc);
	struct nx_pads *p = gpiochip_get_data(gc);
	struct irq_chip *chip = irq_desc_get_chip(desc);
	unsigned int bank, bit;
	unsigned long pending;
	void __iomem *base;

	chained_irq_enter(chip, desc);
	for (bank = 0; bank < gc->irq.num_parents; bank++)
		if (p->parents[bank] == irq_desc_get_irq(desc))
			break;
	if (bank == gc->irq.num_parents)
		goto out;
	base = p->base[bank];
	if (bank == 5)
		pending = readl(base + ALV_PENDING) & readl(base + 0x60) & 0x3f;
	else
		pending = readl(base + PENDING) & readl(base + INT_EN);
	for_each_set_bit(bit, &pending, 32)
		generic_handle_domain_irq(gc->irq.domain, bank * 32 + bit);
out:
	chained_irq_exit(chip, desc);
}

static void nx_irq_valid(struct gpio_chip *gc, unsigned long *mask, unsigned int n)
{
	/* Private bus lines and output-only resets cannot be IRQ inputs. */
	clear_bit(B(8), mask);
	bitmap_clear(mask, C(15), 2);
	bitmap_clear(mask, D(2), 6);
	clear_bit(E(22), mask);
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

/* ALIVE GPIO and the power switches share a write-enable register. */
static int nx_pmu_read(void *ctx, unsigned int reg, unsigned int *val)
{
	struct nx_pads *p = ctx;

	*val = readl(p->pmu + reg);
	return 0;
}

static int nx_pmu_write(void *ctx, unsigned int reg, unsigned int val)
{
	struct nx_pads *p = ctx;
	void __iomem *alive = p->base[5];
	unsigned long flags;
	u32 gate;

	raw_spin_lock_irqsave(&p->lock, flags);
	gate = readl(alive);
	writel(gate | BIT(0) | BIT(1), alive);
	writel(val, p->pmu + reg);
	readl(p->pmu + reg);
	writel(gate, alive);
	raw_spin_unlock_irqrestore(&p->lock, flags);
	return 0;
}

static const struct regmap_config nx_pmu_config = {
	.reg_bits = 32,
	.val_bits = 32,
	.reg_stride = 4,
	.max_register = 8,
	.reg_read = nx_pmu_read,
	.reg_write = nx_pmu_write,
};

static int nx_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct pinctrl_dev *pctldev;
	struct regmap *pmu;
	struct nx_pads *p;
	unsigned int i;
	int ret;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	raw_spin_lock_init(&p->lock);
	for (i = 0; i < ARRAY_SIZE(p->base); i++) {
		int irq = platform_get_irq(pdev, i);

		if (irq < 0)
			return irq;
		p->parents[i] = irq;
		p->base[i] = devm_platform_ioremap_resource(pdev, i);
		if (IS_ERR(p->base[i]))
			return PTR_ERR(p->base[i]);
	}
	for (i = 0; i < ARRAY_SIZE(p->pins); i++) {
		p->map[i] = p->parents[i / 32];
		p->pins[i].number = i;
		if (i >= 160) {
			p->pins[i].name = devm_kasprintf(dev, GFP_KERNEL, "ALIVE%u", i - 160);
			if (!p->pins[i].name)
				return -ENOMEM;
			continue;
		}
		p->pins[i].name = devm_kasprintf(dev, GFP_KERNEL, "%c%u",
						  'A' + i / 32, i % 32);
		if (!p->pins[i].name)
			return -ENOMEM;
		p->names[i] = p->pins[i].name;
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
		.get = nx_get, .set = nx_set, .get_direction = nx_direction,
		.direction_input = nx_input, .direction_output = nx_output,
	};
	gpio_irq_chip_set_chip(&p->gc.irq, &nx_irq_chip);
	p->gc.irq.parents = p->parents;
	p->gc.irq.num_parents = ARRAY_SIZE(p->parents);
	p->gc.irq.map = p->map;
	p->gc.irq.init_valid_mask = nx_irq_valid;
	p->gc.irq.handler = handle_bad_irq;
	p->gc.irq.parent_handler = nx_parent;
	ret = devm_gpiochip_add_data(dev, &p->gc, p);
	if (ret || !platform_get_resource(pdev, IORESOURCE_MEM, 6))
		return ret;

	p->pmu = devm_platform_ioremap_resource(pdev, 6);
	if (IS_ERR(p->pmu))
		return PTR_ERR(p->pmu);
	pmu = devm_regmap_init(dev, NULL, p, &nx_pmu_config);
	if (IS_ERR(pmu))
		return PTR_ERR(pmu);

	return of_syscon_register_regmap(dev->of_node, pmu);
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
