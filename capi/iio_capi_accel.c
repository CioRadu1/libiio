/*
 * Copyright (c) 2026 Analog Devices, Inc.
 *
 * SPDX-License-Identifier: MIT
 */

/*
 * An accelerometer behind capi_accel as a table device: the table has its
 * axes, the values come from capi_accel_read_raw() and the other capi_accel
 * calls, and a capture from the driver's stream (capi_accel_read_samples(),
 * decoded as capi_accel_stream_get_format() says) when it has one.
 */

#include <capi_accel.h>
#include <capi_stream.h>
#include <errno.h>
#include <iio_capi_accel.h>
#include <iio_capi_table.h>
#include <stdbool.h>
#include <stdint.h>

#define ACCEL_NB_AXES IIO_CAPI_ACCEL_NB_CHANNELS

static unsigned int accel_chan_index(const struct iio_capi_accel *accel,
		const struct iio_capi_chan *chan)
{
	return (unsigned int)(chan - accel->chans);
}

static int accel_read_axes(const struct iio_capi_accel *accel, int32_t *axes)
{
	return capi_accel_read_raw(accel->handle, &axes[0], &axes[1], &axes[2]);
}

static int accel_read_raw(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		int32_t *val, int32_t *val2)
{
	const struct iio_capi_accel *accel = dev;
	unsigned int i;
	int32_t axes[ACCEL_NB_AXES];
	struct capi_value scale, hz;
	int ret;

	if (!chan)
		return -EINVAL;

	i = accel_chan_index(accel, chan);

	switch (info) {
	case IIO_CAPI_INFO_RAW:
		ret = accel_read_axes(accel, axes);
		if (ret)
			return ret;
		*val = axes[i];
		return IIO_CAPI_VAL_INT;
	case IIO_CAPI_INFO_SCALE:
		/* m/s² per code, as the driver states it */
		ret = capi_accel_get_scale(accel->handle, &scale);
		return ret ? ret : iio_capi_value(&scale, val, val2);
	case IIO_CAPI_INFO_SAMP_FREQ:
		/* Hz, as the driver states it */
		ret = capi_accel_get_samples_hz(accel->handle, &hz);
		return ret ? ret : iio_capi_value(&hz, val, val2);
	case IIO_CAPI_INFO_CALIBBIAS:
		ret = capi_accel_get_calibbias(accel->handle, (enum capi_accel_axis)i, val);
		return ret ? ret : IIO_CAPI_VAL_INT;
	case IIO_CAPI_INFO_HPF_3DB:
		/* Hz, as the driver states it */
		ret = capi_accel_get_hpf(accel->handle, &hz);
		return ret ? ret : iio_capi_value(&hz, val, val2);
	default:
		return -EINVAL;
	}
}

/* Ranges a driver lists at most. */
#define ACCEL_MAX_RANGES 16

/* The range whose scale is the one written: among the driver's ranges, the
 * one it gives that scale at. */
static int accel_write_scale(const struct iio_capi_accel *accel, const struct capi_value *scale)
{
	struct capi_value ranges[ACCEL_MAX_RANGES], s;
	uint32_t nb = ACCEL_MAX_RANGES, i;
	int ret;

	ret = capi_accel_get_range_available(accel->handle, ranges, &nb);
	if (ret)
		return ret;

	for (i = 0; i < nb; i++) {
		ret = capi_accel_get_range_scale(accel->handle, &ranges[i], &s);
		if (ret)
			return ret;
		if (capi_value_nano(&s) == capi_value_nano(scale))
			return capi_accel_set_range(accel->handle, &ranges[i]);
	}

	return -EINVAL;
}

/* A value the driver has no setter for is read-only. */
static int accel_write_raw(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		const struct capi_value *value)
{
	const struct iio_capi_accel *accel = dev;
	const struct capi_accel_ops *ops = accel->handle->accel_ops;
	unsigned int i;

	if (!chan)
		return -EPERM;

	i = accel_chan_index(accel, chan);

	switch (info) {
	case IIO_CAPI_INFO_SAMP_FREQ:
		if (!ops->set_samples_hz)
			return -EPERM;
		return capi_accel_set_samples_hz(accel->handle, value);
	case IIO_CAPI_INFO_CALIBBIAS:
		if (!ops->set_calibbias)
			return -EPERM;
		/* A whole number: the fraction is ignored */
		return capi_accel_set_calibbias(accel->handle, (enum capi_accel_axis)i, value->val);
	case IIO_CAPI_INFO_HPF_3DB:
		if (!ops->set_hpf)
			return -EPERM;
		return capi_accel_set_hpf(accel->handle, value);
	case IIO_CAPI_INFO_SCALE:
		if (!ops->set_range || !ops->get_range_available || !ops->get_range_scale)
			return -EPERM;
		return accel_write_scale(accel, value);
	default:
		return -EPERM;
	}
}

/* The scale at each of the driver's ranges: what writing scale picks among. */
static int accel_scales(const struct iio_capi_accel *accel, struct capi_value *values,
		uint32_t *nb)
{
	struct capi_value ranges[ACCEL_MAX_RANGES];
	uint32_t n = ACCEL_MAX_RANGES, i;
	int ret;

	ret = capi_accel_get_range_available(accel->handle, ranges, &n);
	if (ret)
		return ret;

	if (*nb < n) {
		*nb = n;
		return -ENOSPC;
	}

	for (i = 0; i < n; i++) {
		ret = capi_accel_get_range_scale(accel->handle, &ranges[i], &values[i]);
		if (ret)
			return ret;
	}
	*nb = n;

	return 0;
}

static int accel_read_avail(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		struct capi_value *values, uint32_t *nb)
{
	const struct iio_capi_accel *accel = dev;

	(void)chan;

	switch (info) {
	case IIO_CAPI_INFO_SCALE:
		return accel_scales(accel, values, nb);
	case IIO_CAPI_INFO_SAMP_FREQ:
		return capi_accel_get_samples_hz_available(accel->handle, values, nb);
	case IIO_CAPI_INFO_HPF_3DB:
		return capi_accel_get_hpf_available(accel->handle, values, nb);
	default:
		return -EINVAL;
	}
}

static int accel_read_scan(void *dev, uint32_t mask, int32_t *values)
{
	const struct iio_capi_accel *accel = dev;
	int32_t axes[ACCEL_NB_AXES];
	unsigned int i, k = 0;
	int ret;

	/* One sample of every axis; the scan has those in mask. */
	ret = accel_read_axes(accel, axes);
	if (ret)
		return ret;

	for (i = 0; i < ACCEL_NB_AXES; i++)
		if (mask & (1u << i))
			values[k++] = axes[i];

	return 0;
}

/* The capi_accel axes of a table mask: the axes are channels 0, 1, 2. */
static uint32_t accel_axes_of(uint32_t mask)
{
	return (mask & (1u << 0) ? CAPI_ACCEL_AXIS_X : 0) |
	       (mask & (1u << 1) ? CAPI_ACCEL_AXIS_Y : 0) |
	       (mask & (1u << 2) ? CAPI_ACCEL_AXIS_Z : 0);
}

/* The stream of the axes in mask, and how the driver stores them in its
 * scans: in x, y, z order, the order of a scan's values. */
static int accel_stream_enable(struct iio_capi_accel *accel, uint32_t mask)
{
	uint32_t axes = accel_axes_of(mask), nb = ACCEL_NB_AXES, want;
	int ret;

	if (!axes)
		return -EINVAL;
	want = !!(axes & CAPI_ACCEL_AXIS_X) + !!(axes & CAPI_ACCEL_AXIS_Y) +
	       !!(axes & CAPI_ACCEL_AXIS_Z);

	ret = capi_accel_stream_enable(accel->handle, axes);
	if (ret)
		return ret;

	ret = capi_accel_stream_get_format(accel->handle, accel->stream_fmts, &nb,
			&accel->stream_scan_bytes);
	if (!ret && (nb != want || !accel->stream_scan_bytes))
		ret = -EIO;
	else if (!ret && accel->stream_scan_bytes > sizeof(accel->stream_buf))
		ret = -ENOMEM;
	if (ret) {
		capi_accel_stream_disable(accel->handle);
		return ret;
	}
	accel->stream_nb_axes = nb;

	return 0;
}

static int accel_enable_buffer(void *dev, uint32_t mask, bool enable)
{
	struct iio_capi_accel *accel = dev;

	return enable ? accel_stream_enable(accel, mask) : capi_accel_stream_disable(accel->handle);
}

/* nb_scans scans of the stream: read as the driver stores them, as many as
 * stream_buf holds at a time, then decoded into the codes of a scan. */
static int accel_read_stream(struct iio_capi_accel *accel, int32_t *values, uint32_t nb_scans)
{
	uint32_t room = sizeof(accel->stream_buf) / accel->stream_scan_bytes;
	uint32_t n, s, k;
	int ret;

	while (nb_scans) {
		n = nb_scans < room ? nb_scans : room;
		ret = capi_accel_read_samples(
				accel->handle, accel->stream_buf, n, CAPI_STREAM_WAIT_FOREVER);
		if (ret < 0)
			return ret;
		if ((uint32_t)ret != n)
			return -EIO;

		for (s = 0; s < n; s++)
			for (k = 0; k < accel->stream_nb_axes; k++)
				*values++ = capi_stream_decode(&accel->stream_fmts[k],
						&accel->stream_buf[s * accel->stream_scan_bytes]);

		nb_scans -= n;
	}

	return 0;
}

static int accel_read_scans(void *dev, uint32_t mask, int32_t *values, uint32_t nb_scans)
{
	struct iio_capi_accel *accel = dev;
	int ret;

	ret = accel_read_stream(accel, values, nb_scans);
	if (ret != -EOVERFLOW)
		return ret;

	/* Samples were lost, mostly while the previous block was being sent:
	 * these scans start a new stream. Lost again, the part is faster than
	 * it can be read. */
	ret = accel_stream_enable(accel, mask);
	if (ret)
		return ret;

	return accel_read_stream(accel, values, nb_scans);
}

/* direct_reg_access: the part's registers, read with readval, else written */
static int accel_reg_access(void *dev, uint32_t reg, uint32_t writeval, uint32_t *readval)
{
	struct iio_capi_accel *accel = dev;

	return readval ? capi_accel_reg_read(accel->handle, reg, readval)
		       : capi_accel_reg_write(accel->handle, reg, writeval);
}

int iio_capi_accel_init(struct iio_capi_accel *accel, struct capi_accel_handle *handle)
{
	static const enum iio_capi_chan_modifier axes[ACCEL_NB_AXES] = {
		IIO_CAPI_MOD_X,
		IIO_CAPI_MOD_Y,
		IIO_CAPI_MOD_Z,
	};
	const struct capi_accel_ops *ops;
	uint32_t info = IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_RAW), avail = 0;
	unsigned int i;
	uint8_t bits;

	if (!accel || !handle || !handle->accel_ops || !handle->accel_ops->read_raw)
		return -EINVAL;

	ops = handle->accel_ops;
	bits = handle->resolution;
	/* A code: up to 32 bits, two's complement (capi_accel.h) */
	if (!bits || bits > 32)
		return -EINVAL;

	if (ops->get_scale)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SCALE);
	if (ops->get_samples_hz)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SAMP_FREQ);
	if (ops->get_calibbias)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_CALIBBIAS);
	if (ops->get_hpf)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_HPF_3DB);

	/* A list of the values a writable one takes; the scale is written
	 * to choose a range */
	if (ops->get_scale && ops->set_range && ops->get_range_available && ops->get_range_scale)
		avail |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SCALE);
	if (ops->get_samples_hz && ops->set_samples_hz && ops->get_samples_hz_available)
		avail |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SAMP_FREQ);
	if (ops->get_hpf && ops->set_hpf && ops->get_hpf_available)
		avail |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_HPF_3DB);

	for (i = 0; i < ACCEL_NB_AXES; i++) {
		accel->chans[i] = (struct iio_capi_chan){
			.type = IIO_CAPI_ACCEL,
			/* accel_x ...: not indexed */
			.channel = -1,
			.modifier = axes[i],
			.info = info,
			.info_avail = avail,
			.scan_index = (int)i,
			/* the codes, as the driver states them */
			.scan = iio_capi_scan_of(bits, true, 0, false),
		};
	}

	accel->handle = handle;
	accel->stream_nb_axes = 0;

	accel->table.name = NULL;
	accel->table.dev = accel;
	accel->table.channels = accel->chans;
	accel->table.nb_channels = ACCEL_NB_AXES;
	accel->table.info = 0;
	accel->table.info_avail = 0;
	accel->ops = (struct iio_capi_table_ops){
		.read_raw = accel_read_raw,
		.write_raw = accel_write_raw,
		.read_avail = accel_read_avail,
		.read_scan = accel_read_scan,
	};
	if (ops->stream_enable && ops->stream_disable && ops->stream_get_format &&
			ops->read_samples) {
		accel->ops.read_scans = accel_read_scans;
		accel->ops.enable_buffer = accel_enable_buffer;
	}
	if (ops->reg_read || ops->reg_write)
		accel->ops.reg_access = accel_reg_access;

	accel->table.ops = &accel->ops;
	accel->table.ext = NULL;

	return 0;
}

int iio_capi_accel_register(struct iio_capi_accel *accel, const char *name,
		struct capi_accel_handle *handle, const struct iio_capi_ext *ext)
{
	int ret;

	if (!name)
		return -EINVAL;

	ret = iio_capi_accel_init(accel, handle);
	if (ret)
		return ret;

	accel->table.name = name;
	accel->table.ext = ext;

	return iio_capi_table_register(&accel->table);
}
