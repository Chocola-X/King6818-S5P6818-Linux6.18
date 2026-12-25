// SPDX-License-Identifier: GPL-2.0-only
/* S5P6818 firmware implements CPU_ON but rejects standby state zero. */
#include <linux/cpuidle.h>
#include <linux/module.h>
#include <linux/of.h>

#include <asm/cpuidle.h>

static __cpuidle int s5p6818_enter_idle(struct cpuidle_device *dev,
				       struct cpuidle_driver *drv, int index)
{
	cpu_do_idle();
	return index;
}

static struct cpuidle_driver s5p6818_idle = {
	.name = "s5p6818",
	.owner = THIS_MODULE,
	.states[0] = {
		.enter = s5p6818_enter_idle,
		.exit_latency = 1,
		.target_residency = 1,
		.name = "WFI",
		.desc = "ARM WFI",
	},
	.state_count = 1,
};

static int __init s5p6818_idle_init(void)
{
	if (!of_machine_is_compatible("nexell,s5p6818") || cpuidle_get_driver())
		return -ENODEV;

	return cpuidle_register(&s5p6818_idle, NULL);
}
late_initcall(s5p6818_idle_init);
