// SPDX-License-Identifier: GPL-2.0-only
/*
 * End a test boot of raphael in the recovery, with the log still in RAM.
 *
 * Every test boot ends in a panic after a fixed time, even if it works. The
 * panic restarts warm, and qcom-pon has already asked the bootloader for the
 * recovery, so ramoops can be read there without touching a key.
 */

#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/of.h>
#include <linux/panic.h>
#include <linux/pid.h>
#include <linux/pid_namespace.h>
#include <linux/printk.h>
#include <linux/rcupdate.h>
#include <linux/reboot.h>
#include <linux/sched.h>
#include <linux/sched/debug.h>
#include <linux/timer.h>

static void raphael_bringup_expired(struct timer_list *unused)
{
	struct task_struct *init;

	pr_emerg("raphael-bringup: time is up, state of the system follows\n");

	rcu_read_lock();
	init = find_task_by_pid_ns(1, &init_pid_ns);
	if (init) {
		pr_emerg("raphael-bringup: pid 1 is %s\n", init->comm);
		sched_show_task(init);
	}
	rcu_read_unlock();

	show_state_filter(TASK_UNINTERRUPTIBLE);
	panic("raphael-bringup: planned end of the test boot");
}

static DEFINE_TIMER(raphael_bringup_timer, raphael_bringup_expired);

static int __init raphael_bringup_init(void)
{
	if (!of_machine_is_compatible("xiaomi,raphael"))
		return 0;

	/* Restarts that userspace asks for have to keep the log as well. */
	reboot_mode = REBOOT_WARM;
	mod_timer(&raphael_bringup_timer,
		  jiffies + CONFIG_RAPHAEL_BRINGUP_SECONDS * HZ);
	pr_emerg("raphael-bringup: test boot ends in %d s\n",
		 CONFIG_RAPHAEL_BRINGUP_SECONDS);
	return 0;
}
core_initcall(raphael_bringup_init);
