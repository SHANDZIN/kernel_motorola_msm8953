/*
 * Copyright (C) 2012 Motorola Mobility LLC.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA
 * 02111-1307, USA
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/platform_device.h>
#include <linux/device.h>
#include <linux/workqueue.h>
#include <linux/gpio.h>
#include <linux/slab.h>


#define H2W_HS_NO_DEVICE	0
#define H2W_HS_HEADSET		1
#define H2W_HS_HEADPHONE	2
#define H2W_HS_LINEOUT		0x20


struct alsa_to_h2w_data {
	struct class *class;
	struct device *dev;
	int switch_state;
	struct work_struct work;
	int state;
};

static char *name_headsets_with_mic = "Headset with a mic";
static char *name_headsets_no_mic = "Headphone";
static char *name_headsets_pull_out = "No Device";
static char *name_headsets_line_out = "Line out";

#define NAME_SIZE  20

static struct alsa_to_h2w_data *headset_switch_data;

static void alsa_to_h2w_headset_report(int state)
{
	if (headset_switch_data) {
		headset_switch_data->state = state;
		schedule_work(&headset_switch_data->work);
	}

}

static const char *headset_name(int state)
{
	switch (state) {
	case H2W_HS_NO_DEVICE:
		return name_headsets_pull_out;
	case H2W_HS_HEADSET:
		return name_headsets_with_mic;
	case H2W_HS_HEADPHONE:
		return name_headsets_no_mic;
	case H2W_HS_LINEOUT:
		return name_headsets_line_out;
	default:
		return NULL;
	}
}

/*
 * The Android switch class is gone in 4.19, so /sys/class/switch/h2w and its
 * uevent are provided here to keep the userspace interface.
 */
static ssize_t state_show(struct device *dev, struct device_attribute *attr,
		char *buf)
{
	struct alsa_to_h2w_data *data = dev_get_drvdata(dev);

	return snprintf(buf, PAGE_SIZE, "%d\n", data->switch_state);
}
static DEVICE_ATTR_RO(state);

static ssize_t name_show(struct device *dev, struct device_attribute *attr,
		char *buf)
{
	struct alsa_to_h2w_data *data = dev_get_drvdata(dev);
	const char *name = headset_name(data->switch_state);

	if (!name)
		return -EINVAL;
	return snprintf(buf, NAME_SIZE, "%s\n", name);
}
static DEVICE_ATTR_RO(name);

static struct attribute *h2w_attrs[] = {
	&dev_attr_state.attr,
	&dev_attr_name.attr,
	NULL,
};
ATTRIBUTE_GROUPS(h2w);

static void alsa_to_h2w_set_state(struct alsa_to_h2w_data *data, int state)
{
	const char *name;
	char name_env[sizeof("SWITCH_NAME=") + NAME_SIZE];
	char state_env[sizeof("SWITCH_STATE=") + 12];
	char *envp[3];
	int i = 0;

	if (data->switch_state == state)
		return;
	data->switch_state = state;

	name = headset_name(state);
	if (name) {
		snprintf(name_env, sizeof(name_env), "SWITCH_NAME=%s", name);
		envp[i++] = name_env;
	}
	snprintf(state_env, sizeof(state_env), "SWITCH_STATE=%d", state);
	envp[i++] = state_env;
	envp[i] = NULL;

	kobject_uevent_env(&data->dev->kobj, KOBJ_CHANGE, envp);
}

static void alsa_to_h2w_work(struct work_struct *work)
{
	struct alsa_to_h2w_data *data =
		container_of(work, struct alsa_to_h2w_data, work);
	alsa_to_h2w_set_state(data, data->state);
}

static int switch_to_h2w(unsigned long switch_state)
{
	if (switch_state & (1 << SW_HEADPHONE_INSERT)) {
		if (switch_state & (1 << SW_MICROPHONE_INSERT))
			return H2W_HS_HEADSET;
		else
			return H2W_HS_HEADPHONE;
	} else
		if (switch_state & (1 << SW_LINEOUT_INSERT))
			return H2W_HS_LINEOUT;
	return H2W_HS_NO_DEVICE;
}


static int alsa_to_h2w_connect(struct input_handler *handler,
		struct input_dev *dev, const struct input_device_id *id)
{
	int ret;
	struct input_handle *handle;

	handle = kzalloc(sizeof(*handle), GFP_KERNEL);
	if (!handle)
		return -ENOMEM;
	handle->dev = dev;
	handle->handler = handler;
	handle->name = "alsa_to_h2w";

	ret = input_register_handle(handle);
	if (ret)
		goto err_input_register_handle;

	ret = input_open_device(handle);
	if (ret)
		goto err_input_open_device;

	alsa_to_h2w_headset_report(switch_to_h2w(dev->sw[0]));

	return 0;

err_input_open_device:
	input_unregister_handle(handle);
err_input_register_handle:
	kfree(handle);
	return ret;
}

static void alsa_to_h2w_disconnect(struct input_handle *handle)
{
	input_close_device(handle);
	input_unregister_handle(handle);
	kfree(handle);
}

static bool alsa_to_h2w_filter(struct input_handle *handle, unsigned int type,
						unsigned int code, int value)
{
	if ((code == SW_HEADPHONE_INSERT) || (code == SW_MICROPHONE_INSERT) ||
		(code == SW_LINEOUT_INSERT))
		alsa_to_h2w_headset_report(switch_to_h2w(handle->dev->sw[0]));
	return false;
}


static const struct input_device_id alsa_to_h2w_ids[] = {
	{
		.flags = INPUT_DEVICE_ID_MATCH_EVBIT,
		.evbit = { BIT_MASK(EV_SW) },
	},
	{ },
};

MODULE_DEVICE_TABLE(input, alsa_to_h2w_ids);

static struct input_handler alsa_to_h2w_handler = {
	.filter     = alsa_to_h2w_filter,
	.connect    = alsa_to_h2w_connect,
	.disconnect = alsa_to_h2w_disconnect,
	.name       = "alsa_to_h2w",
	.id_table   = alsa_to_h2w_ids,
};



static int alsa_to_h2w_probe(struct platform_device *pdev)
{
	struct alsa_to_h2w_data *switch_data;
	int rc = 0;

	switch_data = kzalloc(sizeof(struct alsa_to_h2w_data), GFP_KERNEL);
	if (!switch_data)
		return -ENOMEM;
	headset_switch_data = switch_data;

	switch_data->class = class_create(THIS_MODULE, "switch");
	if (IS_ERR(switch_data->class)) {
		rc = PTR_ERR(switch_data->class);
		dev_err(&pdev->dev, "class_create error [%d]\n", rc);
		goto err_class_create;
	}

	switch_data->dev = device_create_with_groups(switch_data->class,
			&pdev->dev, MKDEV(0, 0), switch_data, h2w_groups,
			"h2w");
	if (IS_ERR(switch_data->dev)) {
		rc = PTR_ERR(switch_data->dev);
		dev_err(&pdev->dev, "device_create error [%d]\n", rc);
		goto err_device_create;
	}

	platform_set_drvdata(pdev, switch_data);

	INIT_WORK(&switch_data->work, alsa_to_h2w_work);

	rc = input_register_handler(&alsa_to_h2w_handler);
	if (rc) {
		dev_err(&pdev->dev, "input_register_handler error [%d]\n", rc);
		goto err_input_handler_register;
	}

	dev_info(&pdev->dev, "%s success\n", __func__);
	return 0;

err_input_handler_register:
	device_unregister(switch_data->dev);
err_device_create:
	class_destroy(switch_data->class);
err_class_create:
	headset_switch_data = NULL;
	kfree(switch_data);
	return rc;
}

static int alsa_to_h2w_remove(struct platform_device *pdev)
{
	struct alsa_to_h2w_data *switch_data = platform_get_drvdata(pdev);

	input_unregister_handler(&alsa_to_h2w_handler);
	headset_switch_data = NULL;
	cancel_work_sync(&switch_data->work);
	device_unregister(switch_data->dev);
	class_destroy(switch_data->class);
	kfree(switch_data);

	return 0;
}

#ifdef CONFIG_OF
static struct of_device_id alsa_to_h2w_match_table[] = {
	{	.compatible = "mmi,alsa-to-h2w",
	},
	{}
};
#endif

static struct platform_driver alsa_to_h2w_driver = {
	.probe		= alsa_to_h2w_probe,
	.remove		= alsa_to_h2w_remove,
	.driver		= {
		.name	= "alsa-to-h2w",
		.of_match_table = of_match_ptr(alsa_to_h2w_match_table),
		.owner	= THIS_MODULE,
	},
};

static int __init alsa_to_h2w_init(void)
{
	return platform_driver_register(&alsa_to_h2w_driver);
}

static void __exit alsa_to_h2w_exit(void)
{
	platform_driver_unregister(&alsa_to_h2w_driver);
}

module_init(alsa_to_h2w_init);
module_exit(alsa_to_h2w_exit);

MODULE_DESCRIPTION("Headset ALSA to H2w driver");
MODULE_LICENSE("GPL");
