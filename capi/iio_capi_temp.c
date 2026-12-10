/*
 * Copyright (c) 2026 Analog Devices, Inc.
 *
 * SPDX-License-Identifier: MIT
 */

/*
 * Temperature sensors behind capi_temp as table channels: the values come
 * from capi_temp_read_raw(), _get_scale() and _get_offset(); a scan is the
 * raw codes.
 */

#include <capi_temp.h>
#include <errno.h>
#include <iio_capi_table.h>
#include <iio_capi_temp.h>
#include <stdint.h>

/* The thermocouple types' letters, in enum capi_temp_tc_type's order. */
static const char temp_tc_letters[CAPI_TEMP_TC_TYPE_COUNT + 1] = "BEJKNRST";

/* Whether a driver gives what puts its sensor in scans: its raw code and
 * the code's bits. */
static bool temp_scannable(const struct capi_temp_handle *handle)
{
	return handle && handle->ops && handle->ops->read_raw && handle->resolution &&
	       handle->resolution <= 32;
}

/* Fill chan for handle, temp<channel> or plain temp (-1), in scans at
 * scan_index (the raw code) or not (-1); 0, or -EINVAL for a driver
 * without read_raw and get_scale. */
static int temp_chan(struct capi_temp_handle *handle, struct iio_capi_chan *chan, int channel,
		int scan_index)
{
	uint32_t info;

	if (!handle || !handle->ops || !chan)
		return -EINVAL;
	if (!handle->ops->read_raw || !handle->ops->get_scale)
		return -EINVAL;

	/* without get_offset, capi_temp_get_offset() gives 0 */
	info = IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_RAW) | IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SCALE) |
	       IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_OFFSET);

	if (handle->ops->get_tc_type)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_THERMOCOUPLE_TYPE);
	if (handle->ops->get_oversampling)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_OVERSAMPLING_RATIO);

	*chan = (struct iio_capi_chan){
		.type = IIO_CAPI_TEMP,
		.channel = channel,
		.modifier = IIO_CAPI_MOD_NONE,
		.info = info,
		/* a list of the ratios a writable one takes */
		.info_avail = handle->ops->get_oversampling && handle->ops->set_oversampling &&
					      handle->ops->get_oversampling_available ?
				      IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_OVERSAMPLING_RATIO) :
				      0,
		.scan_index = -1,
	};

	if (scan_index < 0)
		return 0;

	/* In scans: the raw code, right-aligned in CPU byte order */
	if (!temp_scannable(handle))
		return -EINVAL;

	chan->scan_index = scan_index;
	chan->scan = iio_capi_scan_of(handle->resolution, handle->is_signed, 0, false);

	return 0;
}

/* One of its values, as a table's read_raw does. */
static int temp_read(struct capi_temp_handle *handle, enum iio_capi_info info, int32_t *val,
		int32_t *val2)
{
	struct capi_value v;
	int ret;

	switch (info) {
	case IIO_CAPI_INFO_RAW:
		ret = capi_temp_read_raw(handle, val);
		return ret ? ret : IIO_CAPI_VAL_INT;
	case IIO_CAPI_INFO_SCALE:
		/* m°C per code, as the driver states it */
		ret = capi_temp_get_scale(handle, &v);
		return ret ? ret : iio_capi_value(&v, val, val2);
	case IIO_CAPI_INFO_OFFSET:
		/* codes, as the driver states it */
		ret = capi_temp_get_offset(handle, &v);
		return ret ? ret : iio_capi_value(&v, val, val2);
	case IIO_CAPI_INFO_THERMOCOUPLE_TYPE: {
		enum capi_temp_tc_type type;

		ret = capi_temp_get_tc_type(handle, &type);
		if (ret)
			return ret;
		if ((unsigned int)type >= CAPI_TEMP_TC_TYPE_COUNT)
			return -EIO;
		*val = (unsigned char)temp_tc_letters[type];
		return IIO_CAPI_VAL_CHAR;
	}
	case IIO_CAPI_INFO_OVERSAMPLING_RATIO: {
		uint32_t ratio;

		ret = capi_temp_get_oversampling(handle, &ratio);
		if (ret)
			return ret;
		*val = (int32_t)ratio;
		return IIO_CAPI_VAL_INT;
	}
	default:
		return -EINVAL;
	}
}

/* Set one, as write_raw does: -EPERM for a value the driver does not set. */
static int temp_write(struct capi_temp_handle *handle, enum iio_capi_info info,
		const struct capi_value *value)
{
	const struct capi_temp_ops *ops = handle->ops;
	unsigned int type;

	switch (info) {
	case IIO_CAPI_INFO_THERMOCOUPLE_TYPE:
		if (!ops->set_tc_type)
			return -EPERM;
		/* the letter, as the table takes a character */
		for (type = 0; type < CAPI_TEMP_TC_TYPE_COUNT; type++)
			if (value->val == temp_tc_letters[type])
				return capi_temp_set_tc_type(handle, (enum capi_temp_tc_type)type);
		return -EINVAL;
	case IIO_CAPI_INFO_OVERSAMPLING_RATIO:
		if (!ops->set_oversampling)
			return -EPERM;
		/* a whole number: the fraction is ignored */
		if (value->val < 0)
			return -EINVAL;
		return capi_temp_set_oversampling(handle, (uint32_t)value->val);
	default:
		return -EPERM;
	}
}

/* Ratios a driver lists at most. */
#define TEMP_MAX_RATIOS 16

/* The values one takes, as read_avail lists them. */
static int temp_list(struct capi_temp_handle *handle, enum iio_capi_info info,
		struct capi_value *values, uint32_t *nb)
{
	uint32_t ratios[TEMP_MAX_RATIOS], n = TEMP_MAX_RATIOS, i;
	int ret;

	if (info != IIO_CAPI_INFO_OVERSAMPLING_RATIO)
		return -EINVAL;

	ret = capi_temp_get_oversampling_available(handle, ratios, &n);
	if (ret)
		return ret;
	if (n > *nb)
		return -ENOSPC;

	for (i = 0; i < n; i++)
		values[i] = (struct capi_value){CAPI_VALUE_INT, (int32_t)ratios[i], 0};
	*nb = n;

	return 0;
}

static struct capi_temp_handle *temp_handle_of(const struct iio_capi_temp *temp,
		const struct iio_capi_chan *chan)
{
	return temp->handles[chan - temp->chans];
}

static int temp_read_raw(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		int32_t *val, int32_t *val2)
{
	const struct iio_capi_temp *temp = dev;

	/* no values of the device's own */
	if (!chan)
		return -EINVAL;

	return temp_read(temp_handle_of(temp, chan), info, val, val2);
}

static int temp_write_raw(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		const struct capi_value *value)
{
	const struct iio_capi_temp *temp = dev;

	if (!chan)
		return -EPERM;

	return temp_write(temp_handle_of(temp, chan), info, value);
}

static int temp_read_avail(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		struct capi_value *values, uint32_t *nb)
{
	const struct iio_capi_temp *temp = dev;

	if (!chan)
		return -EINVAL;

	return temp_list(temp_handle_of(temp, chan), info, values, nb);
}

/* One scan: the code of each sensor in mask, in table order. */
static int temp_read_scan(void *dev, uint32_t mask, int32_t *values)
{
	const struct iio_capi_temp *temp = dev;
	unsigned int i, k = 0;
	int ret;

	for (i = 0; i < temp->table.nb_channels; i++) {
		if (!(mask & (1u << i)))
			continue;

		ret = capi_temp_read_raw(temp->handles[i], &values[k++]);
		if (ret)
			return ret;
	}

	return 0;
}

/* direct_reg_access: the registers of the one sensor */
static int temp_reg_access(void *dev, uint32_t reg, uint32_t writeval, uint32_t *readval)
{
	struct iio_capi_temp *temp = dev;

	return readval ? capi_temp_reg_read(temp->handles[0], reg, readval)
		       : capi_temp_reg_write(temp->handles[0], reg, writeval);
}

int iio_capi_temp_init(struct iio_capi_temp *temp, struct capi_temp_handle *const *handles,
		unsigned int nb_handles)
{
	unsigned int i;
	int ret, scan = 0;

	if (!temp || !handles || !nb_handles || nb_handles > IIO_CAPI_TEMP_MAX_CHANNELS)
		return -EINVAL;

	for (i = 0; i < nb_handles; i++) {
		/* temp for one sensor, temp<i> for several; in scans, in order,
		 * when its driver gives the raw code */
		ret = temp_chan(handles[i], &temp->chans[i], nb_handles > 1 ? (int)i : -1,
				temp_scannable(handles[i]) ? scan : -1);
		if (ret)
			return ret;
		if (temp->chans[i].scan_index >= 0)
			scan++;

		temp->handles[i] = handles[i];
	}

	temp->ops = (struct iio_capi_table_ops){
		.read_raw = temp_read_raw,
		.write_raw = temp_write_raw,
		.read_avail = temp_read_avail,
		.read_scan = scan ? temp_read_scan : NULL,
	};
	/* One part's registers: with several sensors, whose would they be? */
	if (nb_handles == 1 && (handles[0]->ops->reg_read || handles[0]->ops->reg_write))
		temp->ops.reg_access = temp_reg_access;

	temp->table.name = NULL;
	temp->table.dev = temp;
	temp->table.channels = temp->chans;
	temp->table.nb_channels = nb_handles;
	temp->table.ops = &temp->ops;
	temp->table.info = 0;
	temp->table.info_avail = 0;
	temp->table.ext = NULL;

	return 0;
}

int iio_capi_temp_register(struct iio_capi_temp *temp, const char *name,
		struct capi_temp_handle *const *handles, unsigned int nb_handles,
		const struct iio_capi_ext *ext)
{
	int ret;

	if (!name)
		return -EINVAL;

	ret = iio_capi_temp_init(temp, handles, nb_handles);
	if (ret)
		return ret;

	temp->table.name = name;
	temp->table.ext = ext;

	return iio_capi_table_register(&temp->table);
}
