/* SPDX-License-Identifier: MIT */
/* Power management. The domain never sleeps with its device, so a driver's callbacks are only kept. */
#ifndef LL_PM_H
#define LL_PM_H

#include "device.h"

struct dev_pm_ops {
	int (*prepare)(struct device *dev);
	void (*complete)(struct device *dev);
	int (*suspend)(struct device *dev);
	int (*resume)(struct device *dev);
	int (*freeze)(struct device *dev);
	int (*thaw)(struct device *dev);
	int (*poweroff)(struct device *dev);
	int (*restore)(struct device *dev);
	int (*runtime_suspend)(struct device *dev);
	int (*runtime_resume)(struct device *dev);
	int (*runtime_idle)(struct device *dev);
};
#define pm_ptr(pointer) (pointer)
#define pm_sleep_ptr(pointer) (pointer)
#define RUNTIME_PM_OPS(suspend, resume, idle) \
	.runtime_suspend = (suspend), .runtime_resume = (resume), .runtime_idle = (idle)
#define SYSTEM_SLEEP_PM_OPS(down, up) \
	.suspend = (down), .resume = (up), .freeze = (down), .thaw = (up), .poweroff = (down), .restore = (up)

#define _DEFINE_DEV_PM_OPS(name, down, up, stop, start, idle) \
	const struct dev_pm_ops name = { SYSTEM_SLEEP_PM_OPS(down, up), RUNTIME_PM_OPS(stop, start, idle) }
enum { SYSTEM_RUNNING, SYSTEM_POWER_OFF };
#define system_state SYSTEM_RUNNING

#define DPM_FLAG_NO_DIRECT_COMPLETE BIT(0)
#define DPM_FLAG_SMART_PREPARE BIT(1)
#define DPM_FLAG_SMART_SUSPEND BIT(2)
#define dev_pm_set_driver_flags(dev, flags) ((void)(dev), (void)(flags))

/* The device is always awake and in use. */
#define pm_runtime_get_sync(dev) ((void)(dev), 0)
#define pm_runtime_get_noresume(dev) ((void)(dev))
#define pm_runtime_put(dev) ((void)(dev), 0)
#define pm_runtime_put_sync(dev) ((void)(dev), 0)
#define pm_runtime_put_noidle(dev) ((void)(dev))
#define pm_runtime_resume(dev) ((void)(dev), 0)
#define pm_runtime_suspended(dev) ((void)(dev), false)
#define pm_schedule_suspend(dev, delay) ((void)(dev), (void)(delay), 0)
#define pm_suspend_via_firmware() false

#define device_wakeup_enable(dev) ((void)(dev), 0)
#define device_set_wakeup_enable(dev, enable) ((void)(dev), (void)(enable), 0)
#define device_set_wakeup_capable(dev, capable) ((void)(dev), (void)(capable))
#define device_can_wakeup(dev) ((void)(dev), false)
#define device_may_wakeup(dev) ((void)(dev), false)

struct pm_qos_request {
	s32 value;
};
#define PM_QOS_DEFAULT_VALUE (-1)
#define cpu_latency_qos_add_request(request, wanted) ((void)((request)->value = (wanted)))
#define cpu_latency_qos_update_request(request, wanted) ((void)((request)->value = (wanted)))
#define cpu_latency_qos_remove_request(request) ((void)((request)->value = PM_QOS_DEFAULT_VALUE))

#endif
