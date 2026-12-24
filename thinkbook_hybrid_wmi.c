// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lenovo ThinkBook Plus Gen 5 Hybrid (21N9) WMI platform driver
 *
 * Binds to LENOVO_TB_G5_CTRL ({E8FFBD48-5673-1B2D-816F-C01E972A130E}) and
 * WMTB event GUIDs to:
 *  - Automatically enable the docked Android Hybrid Tab speakers via
 *    AndroidSmartAmpControl(2) on boot, resume, lid open, and mode switch.
 *  - Expose the docked Android Hybrid Tab battery as a native Linux
 *    power_supply device (UPower / desktop battery widget integration).
 *  - Expose dual Station fan RPM telemetry via hwmon and dust-cleaning
 *    full-speed fan boost via EC VPC commands.
 *  - Expose sysfs telemetry and controls for tablet status, battery/charging
 *    policies, display owner switching, camera policy, USB MTP/ACM, and
 *    Smart Key swap.
 */

#include <linux/acpi.h>
#include <linux/device.h>
#include <linux/hwmon.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/power_supply.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/suspend.h>
#include <linux/sysfs.h>
#include <linux/types.h>
#include <linux/version.h>
#include <linux/wmi.h>
#include <linux/workqueue.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 18, 0)
#define TB_HYBRID_WQ system_percpu_wq
#else
#define TB_HYBRID_WQ system_wq
#endif

#define LENOVO_TB_G5_CTRL_GUID           "E8FFBD48-5673-1B2D-816F-C01E972A130E"
#define LENOVO_SLATE_STATUS_EVENT_GUID   "0245439E-A022-B4C4-F713-ADDC9379042C"
#define LENOVO_LID_CHANGE_EVENT_GUID     "838CAB95-0693-4F00-D6C7-602DD209BD92"
#define LENOVO_SLATE_EXEC_EVENT_GUID     "A413453A-7564-E6EB-B550-5244B327DA73"

#define WMI_METHOD_GET_SLATE_STATUS             0x01
#define WMI_METHOD_GET_AC_CHARGING_POLICY       0x07
#define WMI_METHOD_SET_AC_CHARGING_POLICY       0x08
#define WMI_METHOD_GET_BASE_BATT_OUTPUT_POLICY  0x09
#define WMI_METHOD_SET_BASE_BATT_OUTPUT_POLICY  0x0A
#define WMI_METHOD_GET_HYBRID_CAMERA_POLICY     0x0B
#define WMI_METHOD_SET_HYBRID_CAMERA_POLICY     0x0C
#define WMI_METHOD_GET_HYBRID_AUDIO_POLICY      0x0F
#define WMI_METHOD_SET_HYBRID_AUDIO_POLICY      0x10
#define WMI_METHOD_GET_LID_STATUS               0x11
#define WMI_METHOD_SET_SLATE_PANEL_OWNER        0x12
#define WMI_METHOD_GET_SLATE_PANEL_OWNER        0x13
#define WMI_METHOD_SET_ANIMATION_FUNCTION       0x14
#define WMI_METHOD_GET_ANIMATION_FUNCTION       0x15
#define WMI_METHOD_SET_BATTERY_OUTPUT_LEVEL     0x17
#define WMI_METHOD_ANDROID_SMART_AMP_CONTROL    0x19
#define WMI_METHOD_GET_HYBRID_MANAGER_STATUS    0x1A
#define WMI_METHOD_SET_MTP_AND_ACM              0x1C
#define WMI_METHOD_GET_MTP_AND_ACM              0x1D
#define WMI_METHOD_SET_SMART_KEY_SWAP           0x1E
#define WMI_METHOD_GET_SMART_KEY_SWAP           0x1F
#define WMI_METHOD_GET_SLATE_BATTERY_STATUS     0x20

#define SLATE_STATUS_DETACHED  1
#define PANEL_OWNER_PC         1
#define PANEL_OWNER_TABLET     2
#define SMART_AMP_STOP         1
#define SMART_AMP_START        2
#define LID_STATUS_CLOSED      0x55
#define LID_STATUS_OPEN        0xAA
#define SLATE_EXEC_PC_MODE     0x107

/* EC0 ACPI EmbeddedControl RAM offsets & ECM1 commands (ITE8380-EC-V1.43) */
#define EC_REG_FAN1_RPM_DIV100 0x06
#define EC_REG_FAN2_RPM_DIV100 0xFE
#define EC_ECM1_ACPI_PATH      "\\_SB.PC00.LPCB.EC0.ECM1"
#define EC_CMD_VPC             0x59
#define EC_VPC_FAN_FULL_OFF    0x76
#define EC_VPC_FAN_FULL_ON     0x77

/* BOPL (SetBatteryOutputLevel 0x17) high-byte selectors */
#define BOPL_SEL_BASE_MIN_SOC  0x01
#define BOPL_SEL_TAB_MAX_SOC   0x03

#define ENABLE_DELAY_BOOT_MS   500
#define ENABLE_DELAY_EVENT_MS  1200
#define ENABLE_RETRY_MS        1500
#define ENABLE_MAX_RETRIES     2

struct tb_hybrid_ctrl {
	struct wmi_device *wdev;
#if IS_REACHABLE(CONFIG_POWER_SUPPLY)
	struct power_supply *tablet_psy;
#endif
	struct delayed_work enable_work;
	struct notifier_block pm_nb;
	bool auto_enable;
	bool has_smart_amp;
	u16 last_smart_amp;
	bool has_base_min_soc;
	u8 base_min_soc;
	bool has_tablet_max_soc;
	u8 tablet_max_soc;
	bool fan_full_speed;
	u8 retries_left;
};

static DEFINE_MUTEX(tb_ctrl_lock);
static struct tb_hybrid_ctrl *tb_ctrl_dev;

static int tb_hybrid_call(struct wmi_device *wdev, u32 method_id,
			  u16 arg, u32 *ret_val)
{
	__le16 in_data = cpu_to_le16(arg);
	struct acpi_buffer in = {
		.length = sizeof(in_data),
		.pointer = &in_data,
	};
	struct acpi_buffer out = { ACPI_ALLOCATE_BUFFER, NULL };
	union acpi_object *obj;
	acpi_status status;
	int ret = 0;

	status = wmidev_evaluate_method(wdev, 0, method_id, &in, &out);
	if (ACPI_FAILURE(status)) {
		dev_err(&wdev->dev, "WMI method 0x%02x(0x%04x) failed: %s\n",
			method_id, arg, acpi_format_exception(status));
		return -EIO;
	}

	obj = out.pointer;
	if (!obj)
		return -ENODATA;

	if (obj->type == ACPI_TYPE_INTEGER) {
		if (ret_val)
			*ret_val = (u32)obj->integer.value;
	} else if (obj->type == ACPI_TYPE_BUFFER && obj->buffer.length >= 2) {
		if (ret_val)
			*ret_val = le16_to_cpup((__le16 *)obj->buffer.pointer);
	} else {
		dev_warn(&wdev->dev, "WMI method 0x%02x returned unexpected type %u\n",
			 method_id, obj->type);
		ret = -EINVAL;
	}

	kfree(obj);
	return ret;
}

static int tb_hybrid_ec_cmd(struct tb_hybrid_ctrl *ctrl, u8 cmd, u8 data)
{
	union acpi_object args[2] = {
		{ .integer = { .type = ACPI_TYPE_INTEGER, .value = cmd } },
		{ .integer = { .type = ACPI_TYPE_INTEGER, .value = data } },
	};
	struct acpi_object_list arg_list = {
		.count = 2,
		.pointer = args,
	};
	unsigned long long res = 0;
	acpi_status status;

	status = acpi_evaluate_integer(NULL, EC_ECM1_ACPI_PATH, &arg_list, &res);
	if (ACPI_FAILURE(status)) {
		dev_err(&ctrl->wdev->dev, "EC ECM1(0x%02x, 0x%02x) failed: %s\n",
			cmd, data, acpi_format_exception(status));
		return -EIO;
	}
	if (res != 0) {
		dev_err(&ctrl->wdev->dev, "EC ECM1(0x%02x, 0x%02x) timed out (%llu)\n",
			cmd, data, res);
		return -ETIMEDOUT;
	}
	return 0;
}

static int tb_hybrid_set_fan_full_speed(struct tb_hybrid_ctrl *ctrl, bool enable)
{
	u8 sub = enable ? EC_VPC_FAN_FULL_ON : EC_VPC_FAN_FULL_OFF;
	int ret;

	ret = tb_hybrid_ec_cmd(ctrl, EC_CMD_VPC, sub);
	if (ret)
		return ret;

	WRITE_ONCE(ctrl->fan_full_speed, enable);
	dev_info(&ctrl->wdev->dev, "Fan full-speed / dust-cleaning mode %s\n",
		 enable ? "enabled" : "disabled");
	return 0;
}

static int tb_hybrid_set_smart_amp(struct tb_hybrid_ctrl *ctrl, u16 val)
{
	u32 res = 0;
	int ret;

	ret = tb_hybrid_call(ctrl->wdev, WMI_METHOD_ANDROID_SMART_AMP_CONTROL,
			     val, &res);
	if (ret)
		return ret;

	ctrl->last_smart_amp = val;
	ctrl->has_smart_amp = true;
	dev_info(&ctrl->wdev->dev, "AndroidSmartAmpControl(%u) -> %u\n", val, res);
	return 0;
}

static void tb_hybrid_enable_work_fn(struct work_struct *work)
{
	struct tb_hybrid_ctrl *ctrl =
		container_of(work, struct tb_hybrid_ctrl, enable_work.work);
	u32 slate_status = 0, panel_owner = 0;
	int ret;

	if (!READ_ONCE(ctrl->auto_enable))
		return;

	ret = tb_hybrid_call(ctrl->wdev, WMI_METHOD_GET_SLATE_STATUS,
			     0, &slate_status);
	if (ret)
		return;

	if (slate_status == SLATE_STATUS_DETACHED) {
		dev_dbg(&ctrl->wdev->dev, "Tablet detached (slate_status=%u), skipping amp enable\n",
			slate_status);
		return;
	}

	ret = tb_hybrid_call(ctrl->wdev, WMI_METHOD_GET_SLATE_PANEL_OWNER,
			     0, &panel_owner);
	if (ret)
		return;

	if (panel_owner != PANEL_OWNER_PC) {
		dev_dbg(&ctrl->wdev->dev,
			"Panel owned by tablet (slate_status=%u, panel_owner=%u, retries=%u)\n",
			slate_status, panel_owner, ctrl->retries_left);
		if (ctrl->retries_left > 0) {
			ctrl->retries_left--;
			schedule_delayed_work(&ctrl->enable_work,
					      msecs_to_jiffies(ENABLE_RETRY_MS));
		}
		return;
	}

	tb_hybrid_set_smart_amp(ctrl, SMART_AMP_START);
}

static void tb_hybrid_schedule_enable(unsigned int delay_ms, u8 retries)
{
	mutex_lock(&tb_ctrl_lock);
	if (tb_ctrl_dev && READ_ONCE(tb_ctrl_dev->auto_enable)) {
		tb_ctrl_dev->retries_left = retries;
		mod_delayed_work(TB_HYBRID_WQ, &tb_ctrl_dev->enable_work,
				 msecs_to_jiffies(delay_ms));
	}
	mutex_unlock(&tb_ctrl_lock);
}

static void tb_hybrid_release_smart_amp(struct tb_hybrid_ctrl *ctrl)
{
	u32 slate_status = 0, panel_owner = 0;

	cancel_delayed_work_sync(&ctrl->enable_work);

	if (!ctrl->has_smart_amp || ctrl->last_smart_amp != SMART_AMP_START)
		return;

	if (tb_hybrid_call(ctrl->wdev, WMI_METHOD_GET_SLATE_STATUS,
			   0, &slate_status))
		return;

	if (slate_status == SLATE_STATUS_DETACHED)
		return;

	if (tb_hybrid_call(ctrl->wdev, WMI_METHOD_GET_SLATE_PANEL_OWNER,
			   0, &panel_owner))
		return;

	if (panel_owner != PANEL_OWNER_PC)
		return;

	tb_hybrid_set_smart_amp(ctrl, SMART_AMP_STOP);
}

static void tb_hybrid_notify_battery(void)
{
#if IS_REACHABLE(CONFIG_POWER_SUPPLY)
	mutex_lock(&tb_ctrl_lock);
	if (tb_ctrl_dev && tb_ctrl_dev->tablet_psy)
		power_supply_changed(tb_ctrl_dev->tablet_psy);
	mutex_unlock(&tb_ctrl_lock);
#endif
}

static int tb_hybrid_pm_notify(struct notifier_block *nb,
			       unsigned long action, void *data)
{
	struct tb_hybrid_ctrl *ctrl =
		container_of(nb, struct tb_hybrid_ctrl, pm_nb);

	switch (action) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
		if (READ_ONCE(ctrl->fan_full_speed))
			tb_hybrid_set_fan_full_speed(ctrl, false);
		tb_hybrid_release_smart_amp(ctrl);
		break;
	case PM_POST_SUSPEND:
	case PM_POST_HIBERNATION:
		tb_hybrid_notify_battery();
		tb_hybrid_schedule_enable(ENABLE_DELAY_EVENT_MS, ENABLE_MAX_RETRIES);
		break;
	}

	return NOTIFY_DONE;
}

/* Helpers for simple uint16 WMI getters/setters */
static ssize_t tb_hybrid_u16_show(struct device *dev, u32 method_id, char *buf)
{
	struct wmi_device *wdev = to_wmi_device(dev);
	u32 val = 0;
	int ret = tb_hybrid_call(wdev, method_id, 0, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t tb_hybrid_u16_store(struct device *dev, u32 method_id,
				   const char *label, const char *buf,
				   size_t count, u16 min_val, u16 max_val)
{
	struct wmi_device *wdev = to_wmi_device(dev);
	u16 val;
	u32 res = 0;
	int ret;

	ret = kstrtou16(buf, 0, &val);
	if (ret)
		return ret;

	if (val < min_val || val > max_val)
		return -EINVAL;

	ret = tb_hybrid_call(wdev, method_id, val, &res);
	if (ret)
		return ret;

	dev_info(dev, "%s(%u) -> %u\n", label, val, res);
	return count;
}

/* --- Audio controls --- */

static ssize_t auto_enable_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(ctrl->auto_enable) ? 1 : 0);
}

static ssize_t auto_enable_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);
	bool val;
	int ret;

	ret = kstrtobool(buf, &val);
	if (ret)
		return ret;

	WRITE_ONCE(ctrl->auto_enable, val);
	if (val)
		tb_hybrid_schedule_enable(100, 0);

	return count;
}
static DEVICE_ATTR_RW(auto_enable);

static ssize_t android_smart_amp_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);

	if (!ctrl->has_smart_amp)
		return sysfs_emit(buf, "unset\n");
	return sysfs_emit(buf, "%u\n", ctrl->last_smart_amp);
}

static ssize_t android_smart_amp_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);
	u16 val;
	int ret;

	ret = kstrtou16(buf, 0, &val);
	if (ret)
		return ret;

	if (val != SMART_AMP_STOP && val != SMART_AMP_START)
		return -EINVAL;

	ret = tb_hybrid_set_smart_amp(ctrl, val);
	if (ret)
		return ret;

	return count;
}
static DEVICE_ATTR_RW(android_smart_amp);

static ssize_t hybrid_audio_policy_show(struct device *dev,
					struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_HYBRID_AUDIO_POLICY, buf);
}

static ssize_t hybrid_audio_policy_store(struct device *dev,
					 struct device_attribute *attr,
					 const char *buf, size_t count)
{
	return tb_hybrid_u16_store(dev, WMI_METHOD_SET_HYBRID_AUDIO_POLICY,
				   "SetHybridAudioPolicy", buf, count, 0, 255);
}
static DEVICE_ATTR_RW(hybrid_audio_policy);

/* --- Tablet / dock / display telemetry & controls --- */

static ssize_t slate_status_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_SLATE_STATUS, buf);
}
static DEVICE_ATTR_RO(slate_status);

static ssize_t slate_panel_owner_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_SLATE_PANEL_OWNER, buf);
}

static ssize_t slate_panel_owner_store(struct device *dev,
				       struct device_attribute *attr,
				       const char *buf, size_t count)
{
	return tb_hybrid_u16_store(dev, WMI_METHOD_SET_SLATE_PANEL_OWNER,
				   "SetSlatePanelOwner", buf, count,
				   PANEL_OWNER_PC, PANEL_OWNER_TABLET);
}
static DEVICE_ATTR_RW(slate_panel_owner);

static ssize_t slate_battery_status_show(struct device *dev,
					 struct device_attribute *attr, char *buf)
{
	struct wmi_device *wdev = to_wmi_device(dev);
	u32 val = 0;
	int ret = tb_hybrid_call(wdev, WMI_METHOD_GET_SLATE_BATTERY_STATUS, 0, &val);

	if (ret)
		return ret;
	return sysfs_emit(buf, "0x%04x\n", val);
}
static DEVICE_ATTR_RO(slate_battery_status);

static ssize_t lid_status_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct wmi_device *wdev = to_wmi_device(dev);
	u32 val = 0;
	int ret = tb_hybrid_call(wdev, WMI_METHOD_GET_LID_STATUS, 0, &val);

	if (ret)
		return ret;
	if (val == LID_STATUS_OPEN)
		return sysfs_emit(buf, "open\n");
	if (val == LID_STATUS_CLOSED)
		return sysfs_emit(buf, "closed\n");
	return sysfs_emit(buf, "0x%x\n", val);
}
static DEVICE_ATTR_RO(lid_status);

static ssize_t hybrid_manager_status_show(struct device *dev,
					  struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_HYBRID_MANAGER_STATUS, buf);
}
static DEVICE_ATTR_RO(hybrid_manager_status);

static ssize_t animation_function_show(struct device *dev,
				       struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_ANIMATION_FUNCTION, buf);
}

static ssize_t animation_function_store(struct device *dev,
					struct device_attribute *attr,
					const char *buf, size_t count)
{
	return tb_hybrid_u16_store(dev, WMI_METHOD_SET_ANIMATION_FUNCTION,
				   "SetAnimationFunction", buf, count, 0, 2);
}
static DEVICE_ATTR_RW(animation_function);

/* --- Battery & charging policies --- */

static ssize_t ac_charging_policy_show(struct device *dev,
				       struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_AC_CHARGING_POLICY, buf);
}

static ssize_t ac_charging_policy_store(struct device *dev,
					struct device_attribute *attr,
					const char *buf, size_t count)
{
	return tb_hybrid_u16_store(dev, WMI_METHOD_SET_AC_CHARGING_POLICY,
				   "SetACChargingPolicy", buf, count, 0, 255);
}
static DEVICE_ATTR_RW(ac_charging_policy);

static ssize_t base_battery_output_policy_show(struct device *dev,
					       struct device_attribute *attr,
					       char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_BASE_BATT_OUTPUT_POLICY, buf);
}

static ssize_t base_battery_output_policy_store(struct device *dev,
						struct device_attribute *attr,
						const char *buf, size_t count)
{
	return tb_hybrid_u16_store(dev, WMI_METHOD_SET_BASE_BATT_OUTPUT_POLICY,
				   "SetBaseBatteryOutputPolicy", buf, count, 0, 255);
}
static DEVICE_ATTR_RW(base_battery_output_policy);

static ssize_t base_battery_min_level_show(struct device *dev,
					   struct device_attribute *attr,
					   char *buf)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);

	if (!ctrl->has_base_min_soc)
		return sysfs_emit(buf, "unset\n");
	return sysfs_emit(buf, "%u\n", ctrl->base_min_soc);
}

static ssize_t base_battery_min_level_store(struct device *dev,
					    struct device_attribute *attr,
					    const char *buf, size_t count)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);
	u8 pct;
	u16 arg;
	u32 res = 0;
	int ret;

	ret = kstrtou8(buf, 0, &pct);
	if (ret)
		return ret;
	if (pct > 100)
		return -EINVAL;

	arg = ((u16)BOPL_SEL_BASE_MIN_SOC << 8) | pct;
	ret = tb_hybrid_call(ctrl->wdev, WMI_METHOD_SET_BATTERY_OUTPUT_LEVEL,
			     arg, &res);
	if (ret)
		return ret;

	ctrl->base_min_soc = pct;
	ctrl->has_base_min_soc = true;
	dev_info(dev, "SetBatteryOutputLevel(base_min=%u%%, raw=0x%04x) -> %u\n",
		 pct, arg, res);
	return count;
}
static DEVICE_ATTR_RW(base_battery_min_level);

static ssize_t tablet_charge_max_level_show(struct device *dev,
					    struct device_attribute *attr,
					    char *buf)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);

	if (!ctrl->has_tablet_max_soc)
		return sysfs_emit(buf, "unset\n");
	return sysfs_emit(buf, "%u\n", ctrl->tablet_max_soc);
}

static ssize_t tablet_charge_max_level_store(struct device *dev,
					     struct device_attribute *attr,
					     const char *buf, size_t count)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);
	u8 pct;
	u16 arg;
	u32 res = 0;
	int ret;

	ret = kstrtou8(buf, 0, &pct);
	if (ret)
		return ret;
	if (pct > 100)
		return -EINVAL;

	arg = ((u16)BOPL_SEL_TAB_MAX_SOC << 8) | pct;
	ret = tb_hybrid_call(ctrl->wdev, WMI_METHOD_SET_BATTERY_OUTPUT_LEVEL,
			     arg, &res);
	if (ret)
		return ret;

	ctrl->tablet_max_soc = pct;
	ctrl->has_tablet_max_soc = true;
	dev_info(dev, "SetBatteryOutputLevel(tablet_max=%u%%, raw=0x%04x) -> %u\n",
		 pct, arg, res);
	return count;
}
static DEVICE_ATTR_RW(tablet_charge_max_level);

static ssize_t battery_output_level_store(struct device *dev,
					  struct device_attribute *attr,
					  const char *buf, size_t count)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);
	u16 val;
	u8 sel, pct;
	u32 res = 0;
	int ret;

	ret = kstrtou16(buf, 0, &val);
	if (ret)
		return ret;

	ret = tb_hybrid_call(ctrl->wdev, WMI_METHOD_SET_BATTERY_OUTPUT_LEVEL,
			     val, &res);
	if (ret)
		return ret;

	sel = val >> 8;
	pct = val & 0xFF;
	if ((sel == 1 || sel == 2) && pct <= 100) {
		ctrl->base_min_soc = pct;
		ctrl->has_base_min_soc = true;
	} else if ((sel == 3 || sel == 4) && pct <= 100) {
		ctrl->tablet_max_soc = pct;
		ctrl->has_tablet_max_soc = true;
	}

	dev_info(dev, "SetBatteryOutputLevel(0x%04x) -> %u\n", val, res);
	return count;
}
static DEVICE_ATTR_WO(battery_output_level);

/* --- Peripheral & hotkey policies --- */

static ssize_t hybrid_camera_policy_show(struct device *dev,
					 struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_HYBRID_CAMERA_POLICY, buf);
}

static ssize_t hybrid_camera_policy_store(struct device *dev,
					  struct device_attribute *attr,
					  const char *buf, size_t count)
{
	return tb_hybrid_u16_store(dev, WMI_METHOD_SET_HYBRID_CAMERA_POLICY,
				   "SetHybridCameraPolicy", buf, count, 0, 255);
}
static DEVICE_ATTR_RW(hybrid_camera_policy);

static ssize_t mtp_and_acm_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_MTP_AND_ACM, buf);
}

static ssize_t mtp_and_acm_store(struct device *dev,
				 struct device_attribute *attr,
				 const char *buf, size_t count)
{
	return tb_hybrid_u16_store(dev, WMI_METHOD_SET_MTP_AND_ACM,
				   "SetMTPandACM", buf, count, 0, 255);
}
static DEVICE_ATTR_RW(mtp_and_acm);

static ssize_t smart_key_swap_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	return tb_hybrid_u16_show(dev, WMI_METHOD_GET_SMART_KEY_SWAP, buf);
}

static ssize_t smart_key_swap_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	return tb_hybrid_u16_store(dev, WMI_METHOD_SET_SMART_KEY_SWAP,
				   "SetSmartKeySwap", buf, count, 0, 255);
}
static DEVICE_ATTR_RW(smart_key_swap);

static ssize_t fan_full_speed_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(ctrl->fan_full_speed) ? 1 : 0);
}

static ssize_t fan_full_speed_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(dev);
	bool val;
	int ret;

	ret = kstrtobool(buf, &val);
	if (ret)
		return ret;

	ret = tb_hybrid_set_fan_full_speed(ctrl, val);
	if (ret)
		return ret;

	return count;
}
static DEVICE_ATTR_RW(fan_full_speed);

static struct attribute *tb_hybrid_attrs[] = {
	/* Audio */
	&dev_attr_auto_enable.attr,
	&dev_attr_android_smart_amp.attr,
	&dev_attr_hybrid_audio_policy.attr,
	/* Tablet / display / telemetry */
	&dev_attr_slate_status.attr,
	&dev_attr_slate_panel_owner.attr,
	&dev_attr_slate_battery_status.attr,
	&dev_attr_lid_status.attr,
	&dev_attr_hybrid_manager_status.attr,
	&dev_attr_animation_function.attr,
	/* Power / battery policies */
	&dev_attr_ac_charging_policy.attr,
	&dev_attr_base_battery_output_policy.attr,
	&dev_attr_base_battery_min_level.attr,
	&dev_attr_tablet_charge_max_level.attr,
	&dev_attr_battery_output_level.attr,
	/* Thermal / fans */
	&dev_attr_fan_full_speed.attr,
	/* Peripherals / hotkeys */
	&dev_attr_hybrid_camera_policy.attr,
	&dev_attr_mtp_and_acm.attr,
	&dev_attr_smart_key_swap.attr,
	NULL
};
ATTRIBUTE_GROUPS(tb_hybrid);

#if IS_REACHABLE(CONFIG_HWMON)
static const char * const tb_hybrid_fan_labels[] = {
	"Fan 1",
	"Fan 2",
};

static umode_t tb_hybrid_hwmon_is_visible(const void *drvdata,
					  enum hwmon_sensor_types type,
					  u32 attr, int channel)
{
	if (type == hwmon_fan && channel >= 0 && channel < 2 &&
	    (attr == hwmon_fan_input || attr == hwmon_fan_label))
		return 0444;
	return 0;
}

static int tb_hybrid_hwmon_read(struct device *dev,
				enum hwmon_sensor_types type,
				u32 attr, int channel, long *val)
{
	u8 reg, raw = 0;
	int ret;

	if (type != hwmon_fan || attr != hwmon_fan_input ||
	    channel < 0 || channel >= 2)
		return -EOPNOTSUPP;

	reg = (channel == 0) ? EC_REG_FAN1_RPM_DIV100 : EC_REG_FAN2_RPM_DIV100;
	ret = ec_read(reg, &raw);
	if (ret)
		return ret;

	*val = (long)raw * 100;
	return 0;
}

static int tb_hybrid_hwmon_read_string(struct device *dev,
				       enum hwmon_sensor_types type,
				       u32 attr, int channel, const char **str)
{
	if (type != hwmon_fan || attr != hwmon_fan_label ||
	    channel < 0 || channel >= 2)
		return -EOPNOTSUPP;

	*str = tb_hybrid_fan_labels[channel];
	return 0;
}

static const struct hwmon_channel_info * const tb_hybrid_hwmon_info[] = {
	HWMON_CHANNEL_INFO(fan,
			   HWMON_F_INPUT | HWMON_F_LABEL,
			   HWMON_F_INPUT | HWMON_F_LABEL),
	NULL
};

static const struct hwmon_ops tb_hybrid_hwmon_ops = {
	.is_visible = tb_hybrid_hwmon_is_visible,
	.read = tb_hybrid_hwmon_read,
	.read_string = tb_hybrid_hwmon_read_string,
};

static const struct hwmon_chip_info tb_hybrid_hwmon_chip_info = {
	.ops = &tb_hybrid_hwmon_ops,
	.info = tb_hybrid_hwmon_info,
};
#endif /* IS_REACHABLE(CONFIG_HWMON) */

#if IS_REACHABLE(CONFIG_POWER_SUPPLY)
static const enum power_supply_property tb_hybrid_batt_props[] = {
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_CAPACITY_LEVEL,
	POWER_SUPPLY_PROP_SCOPE,
	POWER_SUPPLY_PROP_MODEL_NAME,
	POWER_SUPPLY_PROP_MANUFACTURER,
};

static int tb_hybrid_read_tablet_battery(struct tb_hybrid_ctrl *ctrl,
					 bool *present, u8 *pct, u8 *state)
{
	u32 slate_status = 0, raw = 0;
	u8 p;
	int ret;

	ret = tb_hybrid_call(ctrl->wdev, WMI_METHOD_GET_SLATE_STATUS,
			     0, &slate_status);
	if (ret)
		return ret;

	if (slate_status == SLATE_STATUS_DETACHED) {
		*present = false;
		return 0;
	}

	ret = tb_hybrid_call(ctrl->wdev, WMI_METHOD_GET_SLATE_BATTERY_STATUS,
			     0, &raw);
	if (ret)
		return ret;

	p = raw & 0xFF;
	if (raw == 0x00FF || raw == 0xFFFF || p > 100) {
		*present = false;
		return 0;
	}

	*present = true;
	*pct = p;
	*state = (raw >> 8) & 0xFF;
	return 0;
}

static int tb_hybrid_batt_get_property(struct power_supply *psy,
				       enum power_supply_property psp,
				       union power_supply_propval *val)
{
	struct tb_hybrid_ctrl *ctrl = power_supply_get_drvdata(psy);
	bool present = false;
	u8 pct = 0, state = 0;
	int ret;

	switch (psp) {
	case POWER_SUPPLY_PROP_SCOPE:
		val->intval = POWER_SUPPLY_SCOPE_DEVICE;
		return 0;
	case POWER_SUPPLY_PROP_MODEL_NAME:
		val->strval = "ThinkBook Plus G5 Hybrid Tab";
		return 0;
	case POWER_SUPPLY_PROP_MANUFACTURER:
		val->strval = "Lenovo";
		return 0;
	case POWER_SUPPLY_PROP_PRESENT:
	case POWER_SUPPLY_PROP_STATUS:
	case POWER_SUPPLY_PROP_CAPACITY:
	case POWER_SUPPLY_PROP_CAPACITY_LEVEL:
		break;
	default:
		return -EINVAL;
	}

	ret = tb_hybrid_read_tablet_battery(ctrl, &present, &pct, &state);
	if (ret)
		return ret;

	switch (psp) {
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = present ? 1 : 0;
		return 0;
	case POWER_SUPPLY_PROP_CAPACITY:
		if (!present)
			return -ENODATA;
		val->intval = pct;
		return 0;
	case POWER_SUPPLY_PROP_CAPACITY_LEVEL:
		if (!present) {
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_UNKNOWN;
		} else if (pct >= 98) {
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_FULL;
		} else if (pct >= 70) {
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_HIGH;
		} else if (pct >= 30) {
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_NORMAL;
		} else if (pct >= 10) {
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_LOW;
		} else {
			val->intval = POWER_SUPPLY_CAPACITY_LEVEL_CRITICAL;
		}
		return 0;
	case POWER_SUPPLY_PROP_STATUS:
		if (!present) {
			val->intval = POWER_SUPPLY_STATUS_UNKNOWN;
			return 0;
		}
		switch (state) {
		case 0x01:
			val->intval = (pct >= 100) ?
				      POWER_SUPPLY_STATUS_FULL :
				      POWER_SUPPLY_STATUS_CHARGING;
			break;
		case 0x02:
			val->intval = POWER_SUPPLY_STATUS_DISCHARGING;
			break;
		case 0x03:
			val->intval = POWER_SUPPLY_STATUS_FULL;
			break;
		case 0x00:
		case 0xFF:
			/*
			 * On a cold boot on battery (before AC is connected),
			 * the EC skips updating STBS high byte when Android
			 * sends 0, leaving its 0xFF init value while the
			 * tablet is running on its own battery.
			 */
			val->intval = (pct >= 100) ?
				      POWER_SUPPLY_STATUS_FULL :
				      POWER_SUPPLY_STATUS_DISCHARGING;
			break;
		default:
			val->intval = POWER_SUPPLY_STATUS_UNKNOWN;
			break;
		}
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct power_supply_desc tb_hybrid_batt_desc = {
	.name = "thinkbook_hybrid_tablet",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = tb_hybrid_batt_props,
	.num_properties = ARRAY_SIZE(tb_hybrid_batt_props),
	.get_property = tb_hybrid_batt_get_property,
};
#endif /* IS_REACHABLE(CONFIG_POWER_SUPPLY) */

static int tb_hybrid_ctrl_probe(struct wmi_device *wdev, const void *context)
{
	struct tb_hybrid_ctrl *ctrl;
#if IS_REACHABLE(CONFIG_HWMON)
	struct device *hwmon_dev;
#endif
#if IS_REACHABLE(CONFIG_POWER_SUPPLY)
	struct power_supply_config psy_cfg = {};
#endif

	ctrl = devm_kzalloc(&wdev->dev, sizeof(*ctrl), GFP_KERNEL);
	if (!ctrl)
		return -ENOMEM;

	ctrl->wdev = wdev;
	ctrl->auto_enable = true;
	INIT_DELAYED_WORK(&ctrl->enable_work, tb_hybrid_enable_work_fn);
	ctrl->pm_nb.notifier_call = tb_hybrid_pm_notify;

	dev_set_drvdata(&wdev->dev, ctrl);

	mutex_lock(&tb_ctrl_lock);
	tb_ctrl_dev = ctrl;
	mutex_unlock(&tb_ctrl_lock);

	register_pm_notifier(&ctrl->pm_nb);

#if IS_REACHABLE(CONFIG_HWMON)
	hwmon_dev = devm_hwmon_device_register_with_info(&wdev->dev,
							 "thinkbook_hybrid",
							 ctrl,
							 &tb_hybrid_hwmon_chip_info,
							 NULL);
	if (IS_ERR(hwmon_dev))
		dev_warn(&wdev->dev, "Failed to register fan hwmon device: %ld\n",
			 PTR_ERR(hwmon_dev));
#endif

#if IS_REACHABLE(CONFIG_POWER_SUPPLY)
	psy_cfg.drv_data = ctrl;
	ctrl->tablet_psy = devm_power_supply_register(&wdev->dev,
						      &tb_hybrid_batt_desc,
						      &psy_cfg);
	if (IS_ERR(ctrl->tablet_psy)) {
		dev_warn(&wdev->dev,
			 "Failed to register tablet power_supply: %ld\n",
			 PTR_ERR(ctrl->tablet_psy));
		ctrl->tablet_psy = NULL;
	}
#endif

	dev_info(&wdev->dev, "Lenovo ThinkBook Plus Gen 5 Hybrid WMI bound\n");

	tb_hybrid_schedule_enable(ENABLE_DELAY_BOOT_MS, ENABLE_MAX_RETRIES);
	return 0;
}

static void tb_hybrid_ctrl_shutdown(struct wmi_device *wdev)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(&wdev->dev);

	mutex_lock(&tb_ctrl_lock);
	if (tb_ctrl_dev == ctrl)
		tb_ctrl_dev = NULL;
	mutex_unlock(&tb_ctrl_lock);

	if (READ_ONCE(ctrl->fan_full_speed))
		tb_hybrid_set_fan_full_speed(ctrl, false);
	tb_hybrid_release_smart_amp(ctrl);
}

static void tb_hybrid_ctrl_remove(struct wmi_device *wdev)
{
	struct tb_hybrid_ctrl *ctrl = dev_get_drvdata(&wdev->dev);

	unregister_pm_notifier(&ctrl->pm_nb);

	mutex_lock(&tb_ctrl_lock);
	if (tb_ctrl_dev == ctrl)
		tb_ctrl_dev = NULL;
	mutex_unlock(&tb_ctrl_lock);

	if (READ_ONCE(ctrl->fan_full_speed))
		tb_hybrid_set_fan_full_speed(ctrl, false);
	tb_hybrid_release_smart_amp(ctrl);
}

static const struct wmi_device_id tb_hybrid_ctrl_id_table[] = {
	{ LENOVO_TB_G5_CTRL_GUID, NULL },
	{ }
};
MODULE_DEVICE_TABLE(wmi, tb_hybrid_ctrl_id_table);

static struct wmi_driver tb_hybrid_ctrl_driver = {
	.driver = {
		.name = "thinkbook-hybrid-wmi",
		.dev_groups = tb_hybrid_groups,
	},
	.id_table = tb_hybrid_ctrl_id_table,
	.probe = tb_hybrid_ctrl_probe,
	.remove = tb_hybrid_ctrl_remove,
	.shutdown = tb_hybrid_ctrl_shutdown,
	.no_singleton = true,
};

static int tb_hybrid_event_probe(struct wmi_device *wdev, const void *context)
{
	dev_set_drvdata(&wdev->dev, (void *)context);
	dev_info(&wdev->dev, "Listening for WMI event: %s\n", (const char *)context);
	return 0;
}

static void tb_hybrid_handle_event(struct wmi_device *wdev, u64 val)
{
	const char *event_name = dev_get_drvdata(&wdev->dev);

	dev_info(&wdev->dev, "WMI event %s: 0x%llx\n",
		 event_name ? event_name : "unknown", val);

	/* Notify userspace when display switches back from Tablet to PC mode */
	if (event_name && !strcmp(event_name, "slate_execution") &&
	    val == SLATE_EXEC_PC_MODE) {
		char *envp[] = { "THINKBOOK_HYBRID_EVENT=pc_mode", NULL };

		kobject_uevent_env(&wdev->dev.kobj, KOBJ_CHANGE, envp);
	}

	/* Refresh UPower/power_supply state on dock/undock or mode change */
	if (event_name && (!strcmp(event_name, "slate_status_change") ||
			   !strcmp(event_name, "slate_execution")))
		tb_hybrid_notify_battery();

	/* 0x55 on lid_change means lid closed (0xaa = lid open) */
	if (event_name && !strcmp(event_name, "lid_change") && val == LID_STATUS_CLOSED)
		return;

	tb_hybrid_schedule_enable(ENABLE_DELAY_EVENT_MS, ENABLE_MAX_RETRIES);
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 19, 0)
static void tb_hybrid_event_notify(struct wmi_device *wdev,
				   const struct wmi_buffer *data)
{
	u64 val = 0;

	if (data && data->data && data->length)
		memcpy(&val, data->data, min(data->length, sizeof(val)));

	tb_hybrid_handle_event(wdev, val);
}
#else
static void tb_hybrid_event_notify(struct wmi_device *wdev,
				   union acpi_object *obj)
{
	u64 val = 0;

	if (obj) {
		if (obj->type == ACPI_TYPE_INTEGER)
			val = obj->integer.value;
		else if (obj->type == ACPI_TYPE_BUFFER && obj->buffer.length)
			memcpy(&val, obj->buffer.pointer,
			       min_t(size_t, obj->buffer.length, sizeof(val)));
	}

	tb_hybrid_handle_event(wdev, val);
}
#endif

static const struct wmi_device_id tb_hybrid_event_id_table[] = {
	{ LENOVO_SLATE_STATUS_EVENT_GUID, "slate_status_change" },
	{ LENOVO_LID_CHANGE_EVENT_GUID,   "lid_change" },
	{ LENOVO_SLATE_EXEC_EVENT_GUID,   "slate_execution" },
	{ }
};
MODULE_DEVICE_TABLE(wmi, tb_hybrid_event_id_table);

static struct wmi_driver tb_hybrid_event_driver = {
	.driver = {
		.name = "thinkbook-hybrid-wmi-events",
	},
	.id_table = tb_hybrid_event_id_table,
	.probe = tb_hybrid_event_probe,
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 19, 0)
	.min_event_size = 0,
	.notify_new = tb_hybrid_event_notify,
#else
	.no_notify_data = true,
	.notify = tb_hybrid_event_notify,
#endif
	.no_singleton = true,
};

static int __init tb_hybrid_init(void)
{
	int ret;

	ret = wmi_driver_register(&tb_hybrid_ctrl_driver);
	if (ret)
		return ret;

	ret = wmi_driver_register(&tb_hybrid_event_driver);
	if (ret) {
		wmi_driver_unregister(&tb_hybrid_ctrl_driver);
		return ret;
	}

	return 0;
}

static void __exit tb_hybrid_exit(void)
{
	wmi_driver_unregister(&tb_hybrid_event_driver);
	wmi_driver_unregister(&tb_hybrid_ctrl_driver);
}

module_init(tb_hybrid_init);
module_exit(tb_hybrid_exit);

MODULE_AUTHOR("Chris");
MODULE_DESCRIPTION("Lenovo ThinkBook Plus Gen 5 Hybrid WMI platform driver");
MODULE_LICENSE("GPL");
