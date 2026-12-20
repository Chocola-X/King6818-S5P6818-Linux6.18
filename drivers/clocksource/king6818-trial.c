// SPDX-License-Identifier: GPL-2.0-only
/* Bring-up only: keep U-Boot's already running watchdog alive for a
 * bounded SSH window. Without confirmation it returns to the 4.4 SD.
 */
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/workqueue.h>
#include <linux/reboot.h>

static void __iomem *wdt;
static unsigned long deadline;
static bool confirmed;
module_param(confirmed, bool, 0600);

static void trial_ping(struct work_struct *work);
static DECLARE_DELAYED_WORK(ping_work, trial_ping);

static void trial_ping(struct work_struct *work)
{
	if (time_after(jiffies, deadline) && !READ_ONCE(confirmed)) {
		pr_warn("KING6818: no SSH confirmation, requesting restart\n");
		emergency_restart();
		return;
	}
	if (wdt)
		writel(0xffff, wdt + 8);
	schedule_delayed_work(&ping_work, 2 * HZ);
}

static int __init trial_init(void)
{
	struct device_node *np;

	if (!of_machine_is_compatible("king,king6818"))
		return 0;
	np = of_find_compatible_node(NULL, NULL, "king,trial-watchdog");
	if (!np)
		return -ENODEV;
	wdt = of_iomap(np, 0);
	of_node_put(np);
	if (wdt && (readl(wdt) & 0xffff) != 0xff39) {
		iounmap(wdt);
		wdt = NULL;
	}

	deadline = jiffies + 180 * HZ;
	trial_ping(NULL);
	pr_info("KING6818: trial window 180 seconds\n");
	return 0;
}
core_initcall(trial_init);
