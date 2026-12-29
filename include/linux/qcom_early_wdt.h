/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __LINUX_QCOM_EARLY_WDT_H__
#define __LINUX_QCOM_EARLY_WDT_H__

#include <linux/errno.h>
#include <linux/types.h>

struct device_node;

/* What the progress marker of a raphael test boot says outside of drivers. */
enum qcom_early_mark_stage {
	EARLY_MARK_START = 1,
	EARLY_MARK_SMC_DONE,
	EARLY_MARK_MODULE,
	EARLY_MARK_INIT,
	EARLY_MARK_TIME_UP,
	EARLY_MARK_PANIC,
	EARLY_MARK_RESTART,
};

#if IS_ENABLED(CONFIG_QCOM_EARLY_WDT)
void qcom_early_wdt_bringup_start(void);
void qcom_early_wdt_pet(void);
bool qcom_early_wdt_begin_handoff(struct device_node *np);
void qcom_early_wdt_abort_handoff(void);
void qcom_early_wdt_finish_handoff(void);
void qcom_early_wdt_complete_boot(void);
void qcom_early_wdt_set_fastboot_cookie(void);
void qcom_early_wdt_cancel_boot_rescue(void);
bool qcom_early_wdt_expire_boot_rescue(void);
void qcom_early_mark(const void *ptr, bool done);
void qcom_early_mark_stage(enum qcom_early_mark_stage stage);
void qcom_early_mark_log_state(u8 state);
void qcom_early_mark_alive(void);
#else
static inline void qcom_early_wdt_bringup_start(void) {}
static inline void qcom_early_wdt_pet(void) {}
static inline bool qcom_early_wdt_begin_handoff(struct device_node *np) { return false; }
static inline void qcom_early_wdt_abort_handoff(void) {}
static inline void qcom_early_wdt_finish_handoff(void) {}
static inline void qcom_early_wdt_complete_boot(void) {}
static inline void qcom_early_wdt_set_fastboot_cookie(void) {}
static inline void qcom_early_wdt_cancel_boot_rescue(void) {}
static inline bool qcom_early_wdt_expire_boot_rescue(void) { return false; }
static inline void qcom_early_mark(const void *ptr, bool done) {}
static inline void qcom_early_mark_stage(enum qcom_early_mark_stage stage) {}
static inline void qcom_early_mark_log_state(u8 state) {}
static inline void qcom_early_mark_alive(void) {}
#endif

#if IS_REACHABLE(CONFIG_POWER_RESET_QCOM_PON)
void qcom_pon_set_bootloader_mode(void);
int qcom_pon_clear_bootloader_mode(void);
#else
static inline void qcom_pon_set_bootloader_mode(void) {}
static inline int qcom_pon_clear_bootloader_mode(void) { return -ENODEV; }
#endif

#endif /* __LINUX_QCOM_EARLY_WDT_H__ */
