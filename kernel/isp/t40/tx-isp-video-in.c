/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Video Class definitions of Tomahawk series SoC.
 *
 * Copyright 2017, <xianghui.shen@ingenic.com>
 *
 * This program is licensed "as is" without any
 * warranty of any kind, whether express or implied.
 */

#include <linux/init.h>
#include <linux/delay.h>

#include "tx-isp-video-in.h"
/*
 * Sensor subdevice helper functions
 */

/* Load an i2c sub-device. */
struct tx_isp_subdev *isp_i2c_new_subdev_board(struct i2c_adapter *adapter, struct i2c_board_info *info,
		const unsigned short *probe_addrs)
{
	struct tx_isp_subdev *sd = NULL;
	struct i2c_client *client;

	private_request_module(true, I2C_MODULE_PREFIX "%s", info->type);

	/* Create the i2c client */
	if (info->addr == 0) {
		ISP_WARNING("[ %s:%d ]\n", __func__, __LINE__);
		return NULL;
	}
	client = private_i2c_new_device(adapter, info);

	/* Note: by loading the module first we are certain that
	   c->dev.driver
	   will be set if the driver was found. If the module was not loaded
	   first, then the i2c core tries to delay-load the module for us,
	   and then c->dev.driver is still NULL until the module is finally
	   loaded. This delay-load mechanism doesn't work if other drivers
	   want to use the i2c device, so explicitly loading the module
	   is the best alternative. */
	if (client == NULL || client->dev.driver == NULL)
		goto error;

	/* Lock the module so we can safely get the tx_isp_subdev pointer */
	if (!private_try_module_get(client->dev.driver->owner))
		goto error;
	sd = private_i2c_get_clientdata(client);

	/* Decrease the module use count to match the first try_module_get. */
	private_module_put(client->dev.driver->owner);

error:
	/* If we have a client but no subdev, then something went wrong and
	   we must unregister the client. */
	if (client && sd == NULL)
		private_i2c_unregister_device(client);
	return sd;
}


/* the sensor in use on an input; the number may be the user's */
static struct tx_isp_sensor *vin_active(struct tx_isp_vin_device *vi, unsigned int vinum)
{
	return vinum < VIN_SENSOR_NUM ? vi->active[vinum] : NULL;
}

static void vin_release_i2c(struct tx_isp_subdev *sensor_sd)
{
	struct i2c_client *client = tx_isp_get_subdevdata(sensor_sd);

	if (client->adapter)
		private_i2c_put_adapter(client->adapter);
	private_i2c_unregister_device(client);
}

static long subdev_sensor_ops_register_sensor(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_vin_device *vi = !sd ? NULL : sd_to_vin_device(sd);
	struct tx_isp_sensor_register_info *info = arg;
	struct tx_isp_subdev *sensor_sd = NULL;
	struct tx_isp_sensor *sensor = NULL;
	int chan_flag, ret = ISP_SUCCESS;

	if (!vi || !info)
		return -EINVAL;
	if (info->sensor_id >= VIN_SENSOR_NUM)
		return -EINVAL;
	if(vi->state[info->sensor_id] == TX_ISP_MODULE_SLAKE){
		ISP_ERROR("[ %s:%d ] sensor id is %d,state is %d, the devnode does't have been opened.\n",
			  __func__, __LINE__, info->sensor_id, vi->state[info->sensor_id]);
		return -EPERM;
	}

	if(info->cbus_type == TX_SENSOR_CONTROL_INTERFACE_I2C){
		struct i2c_adapter *adapter;
		struct i2c_board_info board_info;
		adapter = private_i2c_get_adapter(info->i2c.i2c_adapter_id);
		if (!adapter) {
			ISP_ERROR("Failed to get I2C adapter %d, deferring probe\n",
					info->i2c.i2c_adapter_id);
			return -EINVAL;
		}
		memset(&board_info, 0 , sizeof(board_info));
		memcpy(&board_info.type, &info->i2c.type, I2C_NAME_SIZE);
		board_info.addr = info->i2c.addr;
		ISP_INFO("[ %s:%d ] sensor id is %d, i2c name size is %d, type is %s, addr is %d, adapter id is %d\n",
			 __func__, __LINE__, info->sensor_id, I2C_NAME_SIZE, board_info.type,
			 info->i2c.addr, info->i2c.i2c_adapter_id);
		sensor_sd = isp_i2c_new_subdev_board(adapter, &board_info, NULL);
		if (IS_ERR_OR_NULL(sensor_sd)) {
			private_i2c_put_adapter(adapter);
			ISP_ERROR("Failed to acquire subdev %s, deferring probe\n",
					info->i2c.type);
			return -EINVAL;
		}
	}else{
		/* nor is there a subdev for a sensor on SPI */
		ISP_WARNING("[ %s:%d ] the type of sensor SBUS hasn't been defined.\n",__func__,__LINE__);
		return -EINVAL;
	}
	/* add private data of sensor */
	sensor = tx_isp_get_subdev_hostdata(sensor_sd);
	sensor->info = *info;
	sensor->video.info = &sensor->info;

	ret = tx_isp_subdev_call(sensor_sd, core, g_chip_ident, &sensor_sd->chip);
	if(ret != ISP_SUCCESS){
		/* the sensor's remove() frees sensor_sd: was released once more after it */
		vin_release_i2c(sensor_sd);
		return -EINVAL;
	}

	private_mutex_lock(&vi->mlock);
	list_add_tail(&sensor->list, &vi->sensors);
	private_mutex_unlock(&vi->mlock);

	/* set the parent of sensor subdev */
	sensor_sd->module.parent = sd->module.parent;

	/* the sensor's frame channels, see fs_core_ops_ioctl() */
	chan_flag = info->sensor_id + 1;
	ret = tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_CREATE_FRAME_CHAN_INODE, &chan_flag);
	if (ret != ISP_SUCCESS) {
		ISP_ERROR("[ %s:%d ] Failed to create frame chan ,chan_flag = %d\n",
			  __func__, __LINE__, chan_flag);
		return -EPERM;
	}
	return ISP_SUCCESS;
}

static long subdev_sensor_ops_release_sensor(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_vin_device *vi = !sd ? NULL : sd_to_vin_device(sd);
	struct tx_isp_sensor_register_info *info = arg;
	struct tx_isp_sensor *sensor = NULL;
	struct tx_isp_subdev *sensor_sd = NULL;

	if (!vi || !info)
		return -EINVAL;
	if (info->sensor_id >= VIN_SENSOR_NUM)
		return -EINVAL;
	if(vi->state[info->sensor_id] == TX_ISP_MODULE_SLAKE){
		ISP_ERROR("[ %s:%d ] the devnode does't have been opened.\n", __func__, __LINE__);
		return -EPERM;
	}

	private_mutex_lock(&vi->mlock);
	list_for_each_entry(sensor, &vi->sensors, list) {
		if(!strcmp(sensor->info.name, info->name)){
			sensor_sd = &sensor->sd;
			break;
		}
	}
	/* when can't find the matching sensor, do nothing!*/
	if(!sensor_sd){
		private_mutex_unlock(&vi->mlock);
		return ISP_SUCCESS;
	}
	/* when the sensor is active, please stop it firstly.*/
	if(sensor == vi->active[info->sensor_id]){
		private_mutex_unlock(&vi->mlock);
		ISP_WARNING("[ %s:%d ] the sensor is active, please stop it firstly.\n", __func__, __LINE__);
		return -EINVAL;
	}

	list_del(&sensor->list);
	private_mutex_unlock(&vi->mlock);

	if(sensor->info.cbus_type == TX_SENSOR_CONTROL_INTERFACE_I2C){
		vin_release_i2c(sensor_sd);
	}else if (sensor->info.cbus_type == TX_SENSOR_CONTROL_INTERFACE_SPI){
	}else{
		ISP_WARNING("[ %s:%d ] the type of sensor SBUS hasn't been defined.\n",__func__,__LINE__);
		return -EINVAL;
	}
	return ISP_SUCCESS;
}

static int subdev_sensor_ops_release_all_sensor(struct tx_isp_subdev *sd)
{
	struct tx_isp_vin_device *vi = !sd ? NULL : sd_to_vin_device(sd);
	struct tx_isp_sensor *sensor = NULL;

	if (!vi)
		return -EINVAL;
	if(vi->state[0] == TX_ISP_MODULE_SLAKE){
		ISP_ERROR("[ %s:%d ] the devnode does't have been opened.\n", __func__, __LINE__);
		return -EPERM;
	}

	while(!list_empty(&vi->sensors)){
		sensor = list_first_entry(&vi->sensors, struct tx_isp_sensor, list);
		list_del(&sensor->list);
		if(sensor->info.cbus_type == TX_SENSOR_CONTROL_INTERFACE_I2C){
			vin_release_i2c(&sensor->sd);
		}else if (sensor->info.cbus_type == TX_SENSOR_CONTROL_INTERFACE_SPI){
		}else{
			ISP_ERROR("[ %s:%d ] the type of sensor SBUS hasn't been defined.\n",__func__,__LINE__);
			return -EINVAL;
		}
	}
	return 0;
}

/* number the sensors: by their inputs, or in the list's order if several work together */
long subdev_sensor_ops_enum_input(struct tx_isp_subdev *sd, void *arg)
{
	struct tx_isp_vin_device *vi = !sd ? NULL : sd_to_vin_device(sd);
	struct tisp_input *input = arg;
	struct tx_isp_sensor *sensor;
	int i = 0, ret = -EINVAL;

	if (!vi || !input)
		return -EINVAL;

	private_mutex_lock(&vi->mlock);
	list_for_each_entry(sensor, &vi->sensors, list) {
		if (vi->dual.sensor_num == 1)
			sensor->index = sensor->info.sensor_id;
		else
			sensor->index = i++;
		if (sensor->index == input->index) {
			input->type = sensor->type;
			strncpy(input->name, sensor->info.name, sizeof(sensor->info.name));
			ret = 0;
			break;
		}
	}
	private_mutex_unlock(&vi->mlock);
	return ret;
}

/* input->vinum becomes the active sensor's number, -1 for none */
static long subdev_sensor_ops_get_input(struct tx_isp_subdev *sd, struct tx_isp_initarg *input)
{
	struct tx_isp_vin_device *vi = !sd ? NULL : sd_to_vin_device(sd);
	struct tx_isp_sensor *sensor;

	if (!vi || !input)
		return -EINVAL;
	sensor = vin_active(vi, input->vinum);
	input->vinum = IS_ERR_OR_NULL(sensor) ? -1 : sensor->index;
	return 0;
}

/*
 * Inputs whose sensor is active, but was not set up to the end.  To select it
 * again was a success without doing anything; it stops it first, and tries again.
 */
static bool vin_incomplete[VIN_SENSOR_NUM];

/*
 * Start or stop using the sensor of an input.  At the start input->vinum
 * becomes the sensor's width << 16 | height.
 */
static int subdev_sensor_ops_set_input(struct tx_isp_subdev *sd, struct tx_isp_initarg *input)
{
	struct tx_isp_vin_device *vi = !sd ? NULL : sd_to_vin_device(sd);
	struct tx_isp_sensor *sensor = NULL, *pos;
	struct tx_isp_initarg stop = { .enable = 0 };
	int ret = ISP_SUCCESS;
	bool again;

	if (!vi || !input || (unsigned int)input->vinum >= VIN_SENSOR_NUM)
		return -EINVAL;
	stop.vinum = input->vinum;

	/* firstly, is it the same sensor? */
	sensor = vi->active[input->vinum];
	again = input->enable && sensor && sensor->index == input->vinum;
	if (again && !vin_incomplete[input->vinum])
		return ISP_SUCCESS;

	/* secondly, deinit the previous sensor */
	if (sensor) {
		if (vi->state[input->vinum] == TX_ISP_MODULE_RUNNING) {
			ISP_WARNING("Please, streamoff sensor firstly!\n");
			return -EPERM;
		}

		ret = tx_isp_call_subdev_notify(sd, TX_ISP_EVENT_SUBDEV_INIT, again ? &stop : input);
		if (ret != ISP_SUCCESS) {
			ISP_WARNING("[ %s:%d ] Failed to deinit the pipeline of %s.\n",
				    __func__, __LINE__, sensor->attr.name);
			return ret;
		}
		private_mutex_lock(&vi->mlock);		/* after that it may be released */
		vi->active[input->vinum] = NULL;
		private_mutex_unlock(&vi->mlock);

		ret = tx_isp_call_subdev_notify(&sensor->sd, TX_ISP_EVENT_SYNC_SENSOR_ATTR, NULL);
		if (ret != ISP_SUCCESS)
			return ret;
	}
	if (!input->enable)
		return ISP_SUCCESS;

	/* third, find the input's sensor */
	sensor = NULL;
	private_mutex_lock(&vi->mlock);
	list_for_each_entry(pos, &vi->sensors, list) {
		if (pos->index == input->vinum) {
			sensor = pos;
			break;
		}
	}
	private_mutex_unlock(&vi->mlock);
	if (!sensor) {
		ISP_ERROR("[ %s:%d  ] Failed to the set input sensor(%d) that .\n",
			  __func__, __LINE__, input->vinum);
		return -EINVAL;
	}

	/* lastly, init the pipeline */
	vi->active[sensor->info.sensor_id] = sensor;
	ret = tx_isp_call_subdev_notify(&sensor->sd, TX_ISP_EVENT_SYNC_SENSOR_ATTR, &sensor->video);
	vin_incomplete[sensor->info.sensor_id] = ret && ret != -ENOIOCTLCMD;	/* no error to the user */
	if (ret != ISP_SUCCESS)
		return ret;
	ret = tx_isp_call_subdev_notify(&sensor->sd, TX_ISP_EVENT_SUBDEV_INIT, input);
	vin_incomplete[sensor->info.sensor_id] = ret && ret != -ENOIOCTLCMD;
	if (ret != ISP_SUCCESS) {
		ISP_WARNING("[ %s:%d ] Failed to init the pipeline of %s.\n",
			    __func__, __LINE__, sensor->attr.name);
		return ret;
	}
	input->vinum = ((sensor->video.vi_max_width & 0x7fff) << 16) | (sensor->video.vi_max_height & 0xffff);
	return ISP_SUCCESS;
}

static int tx_isp_vin_init(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_vin_device *vi = sd_to_vin_device(sd);
	struct tx_isp_sensor *sensor = vin_active(vi, init->vinum);
	int ret = 0;

	if ((unsigned int)init->vinum >= VIN_SENSOR_NUM)
		return -EINVAL;
	if (sensor) {
		ret = tx_isp_subdev_call(&sensor->sd, core, init, init);
	} else {
		ISP_WARNING("[ %s:%d ] Don't have active sensor!\n", __func__, __LINE__);
		ret = -EPERM;
	}
	vi->state[init->vinum] = init->enable ? TX_ISP_MODULE_INIT : TX_ISP_MODULE_DEINIT;
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static int tx_isp_vin_reset(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_sensor *sensor = vin_active(sd_to_vin_device(sd), init->vinum);
	int ret;

	if (sensor) {
		ret = tx_isp_subdev_call(&sensor->sd, core, reset, init);
	} else {
		ISP_WARNING("[ %s:%d ] Don't have active sensor!\n", __func__, __LINE__);
		ret = -EPERM;
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

static int vic_core_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_sensor *sensor;
	int ret = 0;

	if (cmd == TX_ISP_EVENT_SUBDEV_INIT) {
		sensor = vin_active(sd_to_vin_device(sd), ((struct tx_isp_initarg *)arg)->vinum);
		if (sensor)
			ret = tx_isp_subdev_call(&sensor->sd, core, init, arg);
	}
	return ret == -ENOIOCTLCMD ? 0 : ret;
}

/* The mlock is held, so that the sensor isn't released meanwhile on another CPU. */
static int tx_isp_vin_g_register(struct tx_isp_subdev *sd, struct tx_isp_dbg_register *reg)
{
	struct tx_isp_vin_device *vi = sd_to_vin_device(sd);
	struct tx_isp_sensor *sensor;
	int ret = -EPERM;

	private_mutex_lock(&vi->mlock);
	sensor = vin_active(vi, reg->sensor_id);
	if (!sensor)
		ISP_WARNING("[ %s:%d ] Don't have active sensor!\n", __func__, __LINE__);
	else
		ret = tx_isp_subdev_call(&sensor->sd, core, g_register, reg);
	private_mutex_unlock(&vi->mlock);
	return ret;
}

static int tx_isp_vin_s_register(struct tx_isp_subdev *sd, const struct tx_isp_dbg_register *reg)
{
	struct tx_isp_vin_device *vi = sd_to_vin_device(sd);
	struct tx_isp_sensor *sensor;
	int ret = -EPERM;

	private_mutex_lock(&vi->mlock);
	sensor = vin_active(vi, reg->sensor_id);
	if (!sensor)
		ISP_WARNING("[ %s:%d ] Don't have active sensor!\n", __func__, __LINE__);
	else
		ret = tx_isp_subdev_call(&sensor->sd, core, s_register, reg);
	private_mutex_unlock(&vi->mlock);
	return ret;
}

/* sensors that are masters or slaves of each other start together, with the last one */
static int vin_s_stream_together(struct tx_isp_vin_device *vi, struct tx_isp_initarg *init)
{
	struct tx_isp_frame_sync sync = { .enable = init->enable, .vinum = init->vinum };
	int i, ret = 0, num = min(vi->dual.sensor_num, VIN_SENSOR_NUM);

	for (i = 0; i < num; i++)
		ret = tx_isp_subdev_call(&vi->active[i]->sd, video, s_stream, init);
	for (i = 0; i < num; i++) {
		if (!vi->active[i])
			ret = -ENODEV;
		else if (vi->active[i]->video.attr->sensor_fsync_mode)
			ret = tx_isp_subdev_call(&vi->active[i]->sd, core, fsync, &sync);
	}
	return ret;
}

static int vin_s_stream(struct tx_isp_subdev *sd, struct tx_isp_initarg *init)
{
	struct tx_isp_vin_device *vi = sd_to_vin_device(sd);
	struct tx_isp_sensor *sensor = vin_active(vi, init->vinum);
	struct tx_isp_frame_sync sync = { .enable = init->enable, .vinum = init->vinum };
	int ret = 0;

	if ((unsigned int)init->vinum >= VIN_SENSOR_NUM)
		return -EINVAL;
	/* already as wanted */
	if (!init->enable == (vi->state[init->vinum] != TX_ISP_MODULE_RUNNING))
		return ISP_SUCCESS;

	if (sensor) {
		switch (sensor->video.attr->sensor_fsync_mode) {
		case 1:
			tx_isp_subdev_call(&sensor->sd, video, s_stream, init);
			ret = tx_isp_subdev_call(&sensor->sd, core, fsync, &sync);
			break;
		case 2:
			if (vi->dual.sensor_num == init->vinum + 1)
				ret = vin_s_stream_together(vi, init);
			break;
		default:
			ret = tx_isp_subdev_call(&sensor->sd, video, s_stream, init);
			break;
		}
	}
	if (!ret)
		vi->state[init->vinum] = init->enable ? TX_ISP_MODULE_RUNNING : TX_ISP_MODULE_INIT;
	return ret;
}

static int tx_isp_vin_activate_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_vin_device *vi = sd_to_vin_device(sd);
	int i;

	private_mutex_lock(&vi->mlock);
	for (i = 0; i < VIN_SENSOR_NUM; i++)
		if (vi->state[i] == TX_ISP_MODULE_SLAKE)
			vi->state[i] = TX_ISP_MODULE_ACTIVATE;
	private_mutex_unlock(&vi->mlock);
	vi->refcnt++;
	return 0;
}

static int tx_isp_vin_slake_subdev(struct tx_isp_subdev *sd)
{
	struct tx_isp_vin_device *vi = sd_to_vin_device(sd);
	struct tx_isp_initarg init;
	int i;

	if (vi->refcnt > 0)
		vi->refcnt--;

	if (!vi->refcnt) {
		for (i = 0; i < VIN_SENSOR_NUM; i++) {
			init.enable = 0;
			init.vinum = i;
			if (vi->state[i] == TX_ISP_MODULE_RUNNING)
				vin_s_stream(sd, &init);
			if (vi->state[i] == TX_ISP_MODULE_INIT)
				tx_isp_vin_init(sd, &init);
			if (vi->active[i])
				subdev_sensor_ops_set_input(sd, &init);
		}
		private_mutex_lock(&vi->mlock);
		if (!list_empty(&vi->sensors))
			subdev_sensor_ops_release_all_sensor(sd);
		for (i = 0; i < VIN_SENSOR_NUM; i++)
			if (vi->state[i] == TX_ISP_MODULE_ACTIVATE)
				vi->state[i] = TX_ISP_MODULE_SLAKE;
		private_mutex_unlock(&vi->mlock);
	}
	vi->dual.sensor_num = 1;
	return 0;
}

static struct tx_isp_subdev_internal_ops vin_subdev_internal_ops ={
	.activate_module = tx_isp_vin_activate_subdev,
	.slake_module = tx_isp_vin_slake_subdev,
};

static struct tx_isp_subdev_core_ops vin_subdev_core_ops ={
	.init = tx_isp_vin_init,
	.reset = tx_isp_vin_reset,
	.ioctl = vic_core_ops_ioctl,
};

static struct tx_isp_subdev_video_ops vin_subdev_video_ops = {
	.s_stream = vin_s_stream,
};

static const char *vin_sensor_name(struct tx_isp_sensor *sensor)
{
	return sensor ? sensor->video.attr->name : "none";
}

/*
 * The last of several streaming sensors in frame sync mode 1: connect the pin
 * that carries the signal to them.
 */
static int tx_isp_frame_sync_mode_start(struct tx_isp_vin_device *vi, int vinum)
{
	struct tx_isp_sensor *sensor = vin_active(vi, vinum);
	bool ready[VIN_SENSOR_NUM] = { false };
	int i, ret, num = 0;

	if (!sensor || sensor->video.attr->sensor_fsync_mode != 1 || vinum + 1 != vi->dual.sensor_num)
		return 0;

	for (i = 0; i < VIN_SENSOR_NUM; i++) {
		sensor = vi->active[i];
		ready[i] = sensor && sensor->video.state && sensor->video.attr->sensor_fsync_mode == 1;
		num += ready[i];
	}
	if (num >= 2) {
		ret = private_jzgpio_set_func(GPIO_PORT_A, GPIO_FUNC_1, 0x180000);
		if (ret)
			ISP_ERROR("[%s:%d] The GPIO function switchover fails!\n", __func__, __LINE__);
		return ret;
	}
	if (num == 1) {
		if (ready[0])
			ISP_ERROR("[%s:%d] Frame sync cannot be enabled for a single camera.\n",
				  __func__, __LINE__);
		else if (ready[1])
			ISP_ERROR("[%s:%d] %s does not enable frame sync, and fails to enable frame sync.",
				  __func__, __LINE__, vin_sensor_name(vi->active[0]));
		else
			ISP_ERROR("[%s:%d] %s or %s does not enable frame sync, and fails to enable frame sync.",
				  __func__, __LINE__, vin_sensor_name(vi->active[0]),
				  vin_sensor_name(vi->active[1]));
	}
	return 0;
}

static int subdev_sensor_ops_ioctl(struct tx_isp_subdev *sd, unsigned int cmd, void *arg)
{
	struct tx_isp_vin_device *vi = sd_to_vin_device(sd);
	struct tx_isp_sensor *sensor;
	int vinum, ret = 0;
	bool lock;

	switch(cmd){
		case TX_ISP_EVENT_SENSOR_ENUM_INPUT:
			ret = subdev_sensor_ops_enum_input(sd, arg);
			break;
		case TX_ISP_EVENT_SENSOR_GET_INPUT:
			ret = subdev_sensor_ops_get_input(sd, arg);
			break;
		case TX_ISP_EVENT_SENSOR_SET_INPUT:
			ret = subdev_sensor_ops_set_input(sd, arg);
			break;
		case TX_ISP_EVENT_SENSOR_REGISTER:
			ret = subdev_sensor_ops_register_sensor(sd, arg);
			break;
		case TX_ISP_EVENT_SENSOR_RELEASE:
			ret = subdev_sensor_ops_release_sensor(sd, arg);
			break;
		case TX_ISP_EVENT_SENSOR_S_REGISTER:
			ret = tx_isp_vin_s_register(sd, arg);
			break;
		case TX_ISP_EVENT_SENSOR_G_REGISTER:
			ret = tx_isp_vin_g_register(sd, arg);
			break;
		case TX_ISP_EVENT_DUAL_MODE:
			memcpy(&vi->dual, arg, sizeof(vi->dual));
			break;
		case TX_ISP_EVENT_BYPASS_MODE:
		case TX_ISP_EVENT_GET_RAW:
			break;
		case TX_ISP_EVENT_FRAME_SYNC_MODE:
			ret = tx_isp_frame_sync_mode_start(vi, *(int *)arg);
			break;
		default:
			/* these two have a tx_isp_initarg, the others begin with the number */
			if (cmd == TX_ISP_EVENT_SENSOR_WDR || cmd == TX_ISP_EVENT_SENSOR_WDR_STOP)
				vinum = ((struct tx_isp_initarg *)arg)->vinum;
			else
				vinum = *(int *)arg;
			/*
			 * These come from the user, see tx_isp_vin_g_register().  The
			 * sensor's driver answers with SYNC_SENSOR_ATTR, which is not
			 * for this device.  The others come from the core's works, for
			 * each picture: they don't wait for another sensor's.
			 */
			lock = cmd == TX_ISP_EVENT_SENSOR_FPS || cmd == TX_ISP_EVENT_SENSOR_WDR ||
			       cmd == TX_ISP_EVENT_SENSOR_WDR_STOP;
			if (lock)
				private_mutex_lock(&vi->mlock);
			sensor = vin_active(vi, vinum);
			if(sensor){
				ret = tx_isp_subdev_call(&sensor->sd, sensor, ioctl, cmd, arg);
			}else{
				ISP_WARNING("[ %s:%d ] Don't have active sensor!\n", __func__, __LINE__);
				ret = -EPERM;
			}
			if (lock)
				private_mutex_unlock(&vi->mlock);
		break;
	}
	ret = ret == -ENOIOCTLCMD ? 0 : ret;
	return ret;
}

static struct tx_isp_subdev_sensor_ops	vin_subdev_sensor_ops = {
	.release_all_sensor = subdev_sensor_ops_release_all_sensor,
	.ioctl	= subdev_sensor_ops_ioctl,
};

static struct tx_isp_subdev_ops vin_subdev_ops = {
	.core = &vin_subdev_core_ops,
	.video = &vin_subdev_video_ops,
	.sensor = &vin_subdev_sensor_ops,
	.internal = &vin_subdev_internal_ops,
};


/* debug sensor registers */
#define VIDEOIN_CMD_BUF_SIZE 128
static char video_input_cmd_buf[VIN_SENSOR_NUM][VIDEOIN_CMD_BUF_SIZE];

static int video_input_cmd_show(struct seq_file *m, void *v)
{
	struct tx_isp_module *module = (void *)(m->private);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_vin_device *vi = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdev_hostdata(sd);
	int i;

	if (!vi || vi->state[0] < TX_ISP_MODULE_RUNNING) {
		private_seq_printf(m ,"sensor doesn't work, please enable sensor\n");
		return 0;
	}

	for (i = 0; i < VIN_SENSOR_NUM; i++) {
		private_seq_printf(m ,"------------>> sensor id: %d <<------------\n", i);
		if (!strlen(video_input_cmd_buf[i]))
			sprintf(video_input_cmd_buf[i], "%s", "null");
		private_seq_printf(m ,"%s\n", video_input_cmd_buf[i]);
	}
	return 0;
}

/*
 * What follows a command's name: the sensor's number if it isn't 0, and after
 * spaces the register, "r sen_reg1 0x3000".
 */
static char *video_input_cmd_args(char *p, unsigned int *vinum)
{
	*vinum = *p == '1' ? 1 : 0;
	if (*p)
		p++;
	while (*p == ' ')
		p++;
	return p;
}

static ssize_t video_input_cmd_set(struct file *file, const char __user *buffer, size_t count, loff_t *f_pos)
{
	struct seq_file *m = file->private_data;
	struct tx_isp_module *module = (void *)(m->private);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_vin_device *vi = IS_ERR_OR_NULL(sd) ? NULL : tx_isp_get_subdev_hostdata(sd);
	struct tx_isp_dbg_register dbg;
	struct tx_isp_sensor *sensor;
	unsigned int reg, val, vinum;
	ssize_t ret = count;
	char *buf, *p;

	if (IS_ERR_OR_NULL(vi) || IS_ERR_OR_NULL(vi->active[0])) {
		private_seq_printf(m ,"don't have active sensor, please set sensor firstly!\n");
		return 0;
	}

	buf = private_kmalloc(count + 1, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	memset(buf, 0, count + 1);
	if (private_copy_from_user(buf, buffer, count)) {
		ret = -EFAULT;
		goto out;
	}

	memset(&dbg, 0, sizeof(dbg));
	private_mutex_lock(&vi->mlock);		/* see tx_isp_vin_g_register() */
	if (!strncmp(buf, "r sen_reg", sizeof("r sen_reg") - 1)) {
		p = video_input_cmd_args(buf + strlen("r sen_reg"), &vinum);
		reg = private_simple_strtoull(p, NULL, 0);
		sensor = vi->active[vinum];
		dbg.sensor_id = vinum;
		dbg.reg = reg;
		if (sensor)
			memcpy(dbg.name, sensor->sd.chip.name, sizeof(dbg.name));
		if (!sensor || tx_isp_subdev_call(&sensor->sd, core, g_register, &dbg))
			ISP_ERROR("Error: [ %s:%d ]\n", __func__, __LINE__);
		val = (unsigned int)dbg.val;
		private_seq_printf(m ,"isp: sensor reg read 0x%x(0x%x)\n", reg, val);
		sprintf(video_input_cmd_buf[vinum], "reg:0x%x, value:0x%x, state:read ok", reg, val);
	} else if (!strncmp(buf, "w sen_reg", sizeof("w sen_reg") - 1)) {
		p = video_input_cmd_args(buf + strlen("w sen_reg"), &vinum);
		reg = private_simple_strtoull(p, &p, 0);
		val = *p ? private_simple_strtoull(p + 1, NULL, 0) : 0;
		private_seq_printf(m ,"isp: sensor reg write 0x%x(0x%x)\n", reg, val);
		sensor = vi->active[vinum];
		dbg.sensor_id = vinum;
		dbg.reg = reg;
		dbg.val = val;
		if (sensor)
			memcpy(dbg.name, sensor->sd.chip.name, sizeof(dbg.name));
		if (sensor && !tx_isp_subdev_call(&sensor->sd, core, s_register, &dbg))
			sprintf(video_input_cmd_buf[vinum], "reg:0x%x, value:0x%x, state:%s %s", reg, val, "write", "ok");
		else
			sprintf(video_input_cmd_buf[vinum], "reg:0x%x, value:null, state:%s %s", reg, "write", "failed");
	}
	private_mutex_unlock(&vi->mlock);
out:
	private_kfree(buf);
	return ret;
}

static int video_input_cmd_open(struct inode *inode, struct file *file)
{
	return private_single_open_size(file, video_input_cmd_show, PDE_DATA(inode), 512);
}

static struct file_operations video_input_cmd_fops ={
	.read = private_seq_read,
	.open = video_input_cmd_open,
	.llseek = private_seq_lseek,
	.release = private_single_release,
	.write = video_input_cmd_set,
};

static int tx_isp_vin_probe(struct platform_device *pdev)
{
	struct tx_isp_vin_device *vin = NULL;
	struct tx_isp_subdev *sd = NULL;
	struct tx_isp_device_descriptor *desc = NULL;
	int i, ret = 0;

	BUILD_BUG_ON_LAYOUT(sizeof(*vin) != 0x160);
	vin = (struct tx_isp_vin_device *)private_kmalloc(sizeof(*vin), GFP_KERNEL);
	if(!vin){
		ISP_ERROR("Failed to allocate sensor subdev\n");
		ret = -ENOMEM;
		goto exit;
	}

	memset(vin, 0, sizeof(*vin));
	private_mutex_init(&vin->mlock);
	INIT_LIST_HEAD(&vin->sensors);
	vin->dual.sensor_num = 1;

	desc = pdev->dev.platform_data;
	sd = &vin->sd;
	ret = tx_isp_subdev_init(pdev, sd, &vin_subdev_ops);
	if(ret){
		ISP_ERROR("Failed to init isp module(%d.%d)\n", desc->parentid, desc->unitid);
		ret = -ENOMEM;
		goto failed_to_ispmodule;
	}
	tx_isp_set_subdev_hostdata(sd, vin);
	private_platform_set_drvdata(pdev, &sd->module);
	tx_isp_set_subdev_debugops(sd, &video_input_cmd_fops);

	/* set state of the subdev */
	for (i = 0; i < VIN_SENSOR_NUM; i++)
		vin->state[i] = TX_ISP_MODULE_SLAKE;
	return ISP_SUCCESS;

failed_to_ispmodule:
	private_kfree(vin);
exit:
	return ret;
}

static int __exit tx_isp_vin_remove(struct platform_device *pdev)
{
	struct tx_isp_module *module = private_platform_get_drvdata(pdev);
	struct tx_isp_subdev *sd = IS_ERR_OR_NULL(module) ? NULL : module_to_subdev(module);
	struct tx_isp_vin_device *vi = IS_ERR_OR_NULL(sd) ? NULL : sd_to_vin_device(sd);
	private_platform_set_drvdata(pdev, NULL);
	tx_isp_subdev_deinit(sd);
	private_kfree(vi);
	return 0;
}

struct platform_driver tx_isp_vin_driver = {
	.probe = tx_isp_vin_probe,
	.remove = __exit_p(tx_isp_vin_remove),
	.driver = {
		.name = TX_ISP_VIN_NAME,
		.owner = THIS_MODULE,
	},
};
