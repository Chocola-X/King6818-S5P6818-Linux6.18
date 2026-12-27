// SPDX-License-Identifier: GPL-2.0-only
/* Early PRO4418-6818B power handoff for the soldered RTL8723BU. */
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/of.h>

#define OUT		0x00
#define OE		0x04
#define PAD		0x18
#define MUX_HI		0x24
#define PULL_SEL	0x58
#define SEL_OVERRIDE	0x5c
#define PULL_EN		0x60
#define PULL_OVERRIDE	0x64

#define ALIVE_GATE	0x00
#define ALIVE_OE_CLR	0x74
#define ALIVE_OE_SET	0x78
#define ALIVE_OE	0x7c
#define ALIVE_PULL_SET	0x84
#define ALIVE_PULL	0x88
#define ALIVE_OUT_CLR	0x8c
#define ALIVE_OUT_SET	0x90
#define ALIVE_OUT	0x94
#define ALIVE_IN	0x11c

static void __init output(void __iomem *bank, unsigned int pin,
			  unsigned int mux, bool high)
{
	u32 bit = BIT(pin), shift = (pin - 16) * 2;
	u32 val = readl(bank + OUT);

	writel(high ? val | bit : val & ~bit, bank + OUT);
	writel((readl(bank + MUX_HI) & ~(3U << shift)) |
	       (mux << shift), bank + MUX_HI);
	writel(readl(bank + PULL_EN) & ~bit, bank + PULL_EN);
	writel(readl(bank + PULL_OVERRIDE) | bit, bank + PULL_OVERRIDE);
	writel(readl(bank + OE) | bit, bank + OE);
}

/* KING6818: the vendor config uses GPIOC17 as an input with a pull-down.
 * This alone enabled the soldered 0bda:b720 on our board. Never drive it.
 */
static void __init wifi_enable(void __iomem *c)
{
	u32 pin = BIT(17);
	bool before = readl(c + PAD) & pin;

	writel(readl(c + OE) & ~pin, c + OE);
	writel((readl(c + MUX_HI) & ~GENMASK(3, 2)) | BIT(2), c + MUX_HI);
	writel(readl(c + PULL_SEL) & ~pin, c + PULL_SEL);
	writel(readl(c + SEL_OVERRIDE) | pin, c + SEL_OVERRIDE);
	writel(readl(c + PULL_EN) | pin, c + PULL_EN);
	writel(readl(c + PULL_OVERRIDE) | pin, c + PULL_OVERRIDE);
	msleep(50);
	pr_info("king-usb C17 input pull-down %u -> %u\n",
		before, !!(readl(c + PAD) & pin));
}

static void __init snapshot(const char *stage, void __iomem *a,
			    void __iomem *b, void __iomem *c)
{
	pr_info("king-usb %s ALIVE oe=%#x out=%#x in=%#x pull=%#x\n",
		stage, readl(a + ALIVE_OE), readl(a + ALIVE_OUT),
		readl(a + ALIVE_IN), readl(a + ALIVE_PULL));
	pr_info("king-usb %s B24=%u C27=%u C28=%u B8=%u\n", stage,
		!!(readl(b + PAD) & BIT(24)), !!(readl(c + PAD) & BIT(27)),
		!!(readl(c + PAD) & BIT(28)), !!(readl(b + PAD) & BIT(8)));
}

/* Run before driver probing: GPIOC is later shared by CPU I2C and SDHC2.
 * Neither of those drivers can safely race a GPIOC read-modify-write.
 */
static int __init king6818_usb_power(void)
{
	void __iomem *a, *b, *c;
	u32 gate;
	int ret = -ENOMEM;

	if (!of_machine_is_compatible("king,king6818") ||
	    !of_property_read_bool(of_root, "king,pro6818-usb-power"))
		return 0;

	a = ioremap(0xc0010800, 0x120);
	b = ioremap(0xc001b000, 0x68);
	c = ioremap(0xc001c000, 0x68);
	if (!a || !b || !c)
		goto out;

	snapshot("handoff", a, b, c);
	gate = readl(a + ALIVE_GATE);
	writel(gate | BIT(0), a + ALIVE_GATE);
	/* Do not drop U24 EN between U-Boot and the EHCI probe. Legacy
	 * firmware leaves ALIVE2 as an input; keep its pull-up in that case.
	 */
	if (readl(a + ALIVE_OE) & readl(a + ALIVE_OUT) & BIT(2)) {
		pr_info("king-usb preserving U-Boot ALIVE2 high output\n");
	} else {
		writel(BIT(2), a + ALIVE_PULL_SET);
		writel(BIT(2), a + ALIVE_OE_CLR);
		writel(BIT(2), a + ALIVE_OUT_CLR);
	}
	writel(BIT(3) | BIT(5), a + ALIVE_PULL_SET);
	writel(BIT(3) | BIT(5), a + ALIVE_OUT_SET);
	writel(BIT(3) | BIT(5), a + ALIVE_OE_SET);
	writel(gate, a + ALIVE_GATE);

	/* C28 sources Micro-USB VBUS. Leave it off until DWC2 owns it. */
	output(c, 28, 0, false);
	output(c, 27, 1, true);		/* 5 V enable */
	output(b, 24, 1, false);	/* Q44, active low */
	wifi_enable(c);
	msleep(100);
	snapshot("ready", a, b, c);
	ret = 0;
out:
	if (c)
		iounmap(c);
	if (b)
		iounmap(b);
	if (a)
		iounmap(a);
	return ret;
}
arch_initcall(king6818_usb_power);
