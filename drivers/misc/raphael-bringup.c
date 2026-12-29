// SPDX-License-Identifier: GPL-2.0-only
/*
 * End a test boot of raphael in the recovery and keep its log.
 *
 * The RAM does not survive the resets of this phone reliably, so copy the
 * kernel log to the unused logdump partition while the system runs. Every
 * test boot ends in a panic after a fixed time, even if it works. The panic
 * does a hard reset, and qcom-pon has already asked the bootloader for the
 * recovery.
 */

#include <linux/blkdev.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/kmsg_dump.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/panic.h>
#include <linux/pid.h>
#include <linux/pid_namespace.h>
#include <linux/printk.h>
#include <linux/qcom_early_wdt.h>
#include <linux/rcupdate.h>
#include <linux/reboot.h>
#include <linux/sched.h>
#include <linux/sched/debug.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/utsname.h>

#define LOG_PARTITION	"logdump"
#define LOG_MAGIC	"RAPHLOG "
#define LOG_MAGIC_LEN	(sizeof(LOG_MAGIC) - 1)
#define LOG_SLOT_SIZE	SZ_8M
#define LOG_SLOTS	8
#define LOG_LINE_MAX	2048

/* Logger states in the progress marker. */
#define LOG_STATE_NO_PARTITION	1
#define LOG_STATE_BUSY		2
#define LOG_STATE_SAVING	3
#define LOG_STATE_FAILED	4

static DEFINE_MUTEX(log_lock);
static struct kmsg_dump_iter log_iter;
static struct file *log_file;
static loff_t log_pos, log_end;
static bool log_ready, log_failed;
static char log_buf[SZ_64K];
static unsigned long log_deadline;

static int raphael_log_match(struct device *dev, const void *data)
{
	struct block_device *bdev = dev_to_bdev(dev);

	return bdev->bd_meta_info && !strcmp(data, bdev->bd_meta_info->volname);
}

/* Take the slot after the newest one. Leave foreign data alone. */
static int raphael_log_pick_slot(struct file *file)
{
	unsigned int newest = 0, seq;
	int slot = 0, i;

	if (bdev_nr_bytes(file_bdev(file)) < (loff_t)LOG_SLOTS * LOG_SLOT_SIZE)
		return -ENOSPC;

	for (i = 0; i < LOG_SLOTS; i++) {
		loff_t pos = (loff_t)i * LOG_SLOT_SIZE;
		char head[32] = {};
		ssize_t ret;

		ret = kernel_read(file, head, sizeof(head) - 1, &pos);
		if (ret < 0)
			return ret;
		if (!memchr_inv(head, 0, sizeof(head)))
			continue;
		if (strncmp(head, LOG_MAGIC, LOG_MAGIC_LEN) ||
		    sscanf(head + LOG_MAGIC_LEN, "%u", &seq) != 1)
			return -EEXIST;
		if (seq >= newest) {
			newest = seq;
			slot = (i + 1) % LOG_SLOTS;
		}
	}

	log_pos = (loff_t)slot * LOG_SLOT_SIZE;
	log_end = log_pos + LOG_SLOT_SIZE - SZ_4K;
	return newest + 1;
}

static int raphael_log_write(size_t len)
{
	static const char end[16];
	loff_t pos;
	ssize_t ret;

	if (log_pos + len > log_end)
		return -ENOSPC;

	ret = kernel_write(log_file, log_buf, len, &log_pos);
	if (ret != len)
		return ret < 0 ? ret : -EIO;

	/* The reader stops at the first zero byte. */
	pos = log_pos;
	ret = kernel_write(log_file, end, sizeof(end), &pos);
	return ret < 0 ? ret : 0;
}

static int raphael_log_open(void)
{
	struct device *dev;
	struct file *file;
	dev_t devt;
	int ret;

	dev = class_find_device(&block_class, NULL, LOG_PARTITION, raphael_log_match);
	if (!dev)
		return -ENODEV;
	devt = dev->devt;
	put_device(dev);

	file = bdev_file_open_by_dev(devt, BLK_OPEN_READ | BLK_OPEN_WRITE, NULL, NULL);
	if (IS_ERR(file))
		return -EAGAIN;

	ret = raphael_log_pick_slot(file);
	if (ret < 0) {
		fput(file);
		return ret;
	}

	log_file = file;
	pr_emerg("raphael-bringup: log %d goes to " LOG_PARTITION " at %#llx\n",
		 ret, log_pos);
	return raphael_log_write(scnprintf(log_buf, sizeof(log_buf),
					   LOG_MAGIC "%08u %s\n", ret,
					   init_utsname()->version));
}

static void raphael_log_flush(void)
{
	size_t used = 0, len;
	bool more, dirty = false;
	int ret = 0;

	guard(mutex)(&log_lock);
	if (!READ_ONCE(log_ready) || log_failed)
		return;

	if (!log_file) {
		ret = raphael_log_open();
		if (ret == -ENODEV || ret == -EAGAIN) {
			qcom_early_mark_log_state(ret == -ENODEV ?
						  LOG_STATE_NO_PARTITION : LOG_STATE_BUSY);
			return;
		}
	}

	while (!ret) {
		more = kmsg_dump_get_line(&log_iter, true, log_buf + used,
					  sizeof(log_buf) - used, &len);
		if (more)
			used += len;
		if (used && (!more || sizeof(log_buf) - used < LOG_LINE_MAX)) {
			ret = raphael_log_write(used);
			used = 0;
			dirty = true;
		}
		if (!more)
			break;
	}
	if (!ret && dirty)
		ret = vfs_fsync(log_file, 0);
	qcom_early_mark_log_state(ret ? LOG_STATE_FAILED : LOG_STATE_SAVING);
	if (ret) {
		log_failed = true;
		pr_emerg("raphael-bringup: cannot save the log: %d\n", ret);
	}
}

static int raphael_bringup_thread(void *unused)
{
	struct task_struct *init;

	while (time_before(jiffies, log_deadline)) {
		raphael_log_flush();
		msleep(50);
	}

	qcom_early_mark_stage(EARLY_MARK_TIME_UP);
	pr_emerg("raphael-bringup: time is up, state of the system follows\n");
	rcu_read_lock();
	init = find_task_by_pid_ns(1, &init_pid_ns);
	if (init) {
		pr_emerg("raphael-bringup: pid 1 is %s\n", init->comm);
		sched_show_task(init);
	}
	rcu_read_unlock();
	show_state_filter(TASK_UNINTERRUPTIBLE);
	raphael_log_flush();

	panic("raphael-bringup: planned end of the test boot");
	return 0;
}

/* In case the thread is stuck in the storage driver. */
static void raphael_bringup_expired(struct timer_list *unused)
{
	panic("raphael-bringup: the log thread is stuck");
}

static DEFINE_TIMER(raphael_bringup_timer, raphael_bringup_expired);

static void raphael_bringup_beat(struct timer_list *timer)
{
	qcom_early_mark_alive();
	mod_timer(timer, jiffies + HZ / 2);
}

static DEFINE_TIMER(raphael_bringup_beat_timer, raphael_bringup_beat);

static int raphael_bringup_reboot(struct notifier_block *nb, unsigned long action,
				  void *data)
{
	pr_emerg("raphael-bringup: %s (%d) restarts the system: %s\n",
		 current->comm, task_pid_nr(current), data ? (char *)data : "");
	raphael_log_flush();
	return NOTIFY_DONE;
}

static struct notifier_block raphael_bringup_reboot_nb = {
	.notifier_call = raphael_bringup_reboot,
	.priority = INT_MAX,
};

static int __init raphael_bringup_init(void)
{
	struct task_struct *task;

	if (!of_machine_is_compatible("xiaomi,raphael"))
		return 0;

	/* An oops that is not fatal still reaches the log. */
	panic_on_oops = 0;
	reboot_mode = REBOOT_HARD;
	kmsg_dump_rewind(&log_iter);
	log_deadline = jiffies + CONFIG_RAPHAEL_BRINGUP_SECONDS * HZ;
	mod_timer(&raphael_bringup_timer, log_deadline + 10 * HZ);
	mod_timer(&raphael_bringup_beat_timer, jiffies + HZ / 2);
	register_reboot_notifier(&raphael_bringup_reboot_nb);
	pr_emerg("raphael-bringup: test boot ends in %d s\n",
		 CONFIG_RAPHAEL_BRINGUP_SECONDS);

	task = kthread_run(raphael_bringup_thread, NULL, "raphael-bringup");
	return PTR_ERR_OR_ZERO(task);
}
core_initcall(raphael_bringup_init);

/* The block class is registered by now. */
static int __init raphael_bringup_log_ready(void)
{
	WRITE_ONCE(log_ready, true);
	return 0;
}
fs_initcall(raphael_bringup_log_ready);
