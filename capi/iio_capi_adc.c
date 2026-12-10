/*
 * Copyright (c) 2026 Analog Devices, Inc.
 *
 * SPDX-License-Identifier: MIT
 */

/*
 * An ADC behind capi_adc as a table device: the table has its channels, the
 * values come from capi_adc_chan_read() and the other capi_adc calls, and a
 * capture from the driver's stream (capi_adc_read_samples(), decoded as
 * capi_adc_stream_get_format() says) when it has one.
 */

#include <capi_adc.h>
#include <capi_stream.h>
#include <errno.h>
#include <iio_capi_adc.h>
#include <iio_capi_table.h>
#include <stdbool.h>
#include <stdint.h>

static unsigned int adc_chan_index(const struct iio_capi_adc *adc, const struct iio_capi_chan *chan)
{
	return (unsigned int)(chan - adc->chans);
}

static int adc_read(const struct iio_capi_adc *adc, unsigned int i, int32_t *val)
{
	return capi_adc_chan_read(adc->handles[i], val);
}

static int adc_read_raw(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		int32_t *val, int32_t *val2)
{
	const struct iio_capi_adc *adc = dev;
	struct capi_adc_chan_handle *h;
	struct capi_value v;
	int ret;

	/* The device's own: the ADC's sample rate, on a part with one */
	if (!chan) {
		if (info != IIO_CAPI_INFO_SAMP_FREQ)
			return -EINVAL;
		ret = capi_adc_get_samples_hz(adc->handles[0]->adc_handle, &v);
		return ret ? ret : iio_capi_value(&v, val, val2);
	}

	h = adc->handles[adc_chan_index(adc, chan)];

	switch (info) {
	case IIO_CAPI_INFO_RAW:
		ret = adc_read(adc, adc_chan_index(adc, chan), val);
		return ret ? ret : IIO_CAPI_VAL_INT;
	case IIO_CAPI_INFO_SCALE:
		/* mV per code, as the driver states it */
		ret = capi_adc_chan_get_scale(h, &v);
		break;
	case IIO_CAPI_INFO_OFFSET:
		ret = capi_adc_chan_get_offset(h, &v);
		break;
	case IIO_CAPI_INFO_SAMP_FREQ:
		/* Hz, as the driver states it */
		ret = capi_adc_chan_get_samples_hz(h, &v);
		break;
	default:
		return -EINVAL;
	}

	return ret ? ret : iio_capi_value(&v, val, val2);
}

/* A value the driver has no setter for is read-only. */
static int adc_write_raw(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		const struct capi_value *value)
{
	const struct iio_capi_adc *adc = dev;
	const struct capi_adc_ops *ops = adc->handles[0]->adc_handle->adc_ops;
	struct capi_adc_chan_handle *h;

	if (!chan) {
		if (info != IIO_CAPI_INFO_SAMP_FREQ || !ops->set_samples_hz)
			return -EPERM;
		return capi_adc_set_samples_hz(adc->handles[0]->adc_handle, value);
	}

	h = adc->handles[adc_chan_index(adc, chan)];

	switch (info) {
	case IIO_CAPI_INFO_SAMP_FREQ:
		return ops->chan_set_samples_hz ? capi_adc_chan_set_samples_hz(h, value) : -EPERM;
	case IIO_CAPI_INFO_SCALE:
		return ops->chan_set_scale ? capi_adc_chan_set_scale(h, value) : -EPERM;
	default:
		return -EPERM;
	}
}

static int adc_read_avail(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		struct capi_value *values, uint32_t *nb)
{
	const struct iio_capi_adc *adc = dev;
	struct capi_adc_chan_handle *h;

	if (!chan)
		return info == IIO_CAPI_INFO_SAMP_FREQ ?
			       capi_adc_get_samples_hz_available(adc->handles[0]->adc_handle, values, nb) :
			       -EINVAL;

	h = adc->handles[adc_chan_index(adc, chan)];

	switch (info) {
	case IIO_CAPI_INFO_SCALE:
		return capi_adc_chan_get_scale_available(h, values, nb);
	case IIO_CAPI_INFO_SAMP_FREQ:
		return capi_adc_chan_get_samples_hz_available(h, values, nb);
	default:
		return -EINVAL;
	}
}

/* A scan without a stream: a capi_adc_chan_read() of each channel in mask,
 * as fast as the buffer asks. */
static int adc_read_scan(void *dev, uint32_t mask, int32_t *values)
{
	struct iio_capi_adc *adc = dev;
	unsigned int i, k = 0;
	int ret;

	for (i = 0; i < adc->table.nb_channels; i++) {
		if (!(mask & (1u << i)))
			continue;

		ret = adc_read(adc, i, &values[k++]);
		if (ret)
			return ret;
	}

	return 0;
}

/* The stream of the channels in mask, in table order: the order of a
 * scan's values; and how the driver stores them in its scans. */
static int adc_stream_enable(struct iio_capi_adc *adc, uint32_t mask)
{
	struct capi_adc_handle *handle = adc->handles[0]->adc_handle;
	uint32_t nb = IIO_CAPI_ADC_MAX_CHANNELS;
	unsigned int i;
	int ret;

	adc->stream_nb_chans = 0;
	for (i = 0; i < adc->table.nb_channels; i++)
		if (mask & (1u << i))
			adc->stream_chans[adc->stream_nb_chans++] = adc->handles[i];

	ret = capi_adc_stream_enable(handle, adc->stream_chans, adc->stream_nb_chans);
	if (ret)
		return ret;

	ret = capi_adc_stream_get_format(handle, adc->stream_fmts, &nb, &adc->stream_scan_bytes);
	if (!ret && (nb != adc->stream_nb_chans || !adc->stream_scan_bytes))
		ret = -EIO;
	else if (!ret && adc->stream_scan_bytes > sizeof(adc->stream_buf))
		ret = -ENOMEM;
	if (ret)
		capi_adc_stream_disable(handle);

	return ret;
}

static int adc_enable_buffer(void *dev, uint32_t mask, bool enable)
{
	struct iio_capi_adc *adc = dev;

	return enable ? adc_stream_enable(adc, mask)
		      : capi_adc_stream_disable(adc->handles[0]->adc_handle);
}

/* nb_scans scans of the stream: read as the driver stores them, as many as
 * stream_buf holds at a time, then decoded into the codes of a scan. */
static int adc_read_stream(struct iio_capi_adc *adc, int32_t *values, uint32_t nb_scans)
{
	uint32_t room = sizeof(adc->stream_buf) / adc->stream_scan_bytes;
	uint32_t n, s, k;
	int ret;

	while (nb_scans) {
		n = nb_scans < room ? nb_scans : room;
		ret = capi_adc_read_samples(adc->handles[0]->adc_handle, adc->stream_buf, n,
				CAPI_STREAM_WAIT_FOREVER);
		if (ret < 0)
			return ret;
		if ((uint32_t)ret != n)
			return -EIO;

		for (s = 0; s < n; s++)
			for (k = 0; k < adc->stream_nb_chans; k++)
				*values++ = capi_stream_decode(&adc->stream_fmts[k],
						&adc->stream_buf[s * adc->stream_scan_bytes]);

		nb_scans -= n;
	}

	return 0;
}

static int adc_read_scans(void *dev, uint32_t mask, int32_t *values, uint32_t nb_scans)
{
	struct iio_capi_adc *adc = dev;
	int ret;

	ret = adc_read_stream(adc, values, nb_scans);
	if (ret != -EOVERFLOW)
		return ret;

	/* Scans were lost, mostly while the previous block was being sent:
	 * these start a new stream. Lost again, the ADC is faster than it can
	 * be read. */
	ret = adc_stream_enable(adc, mask);
	if (ret)
		return ret;

	return adc_read_stream(adc, values, nb_scans);
}

/* direct_reg_access: the ADC's registers, read with readval, else written */
static int adc_reg_access(void *dev, uint32_t reg, uint32_t writeval, uint32_t *readval)
{
	struct iio_capi_adc *adc = dev;
	struct capi_adc_handle *handle = adc->handles[0]->adc_handle;

	return readval ? capi_adc_reg_read(handle, reg, readval)
		       : capi_adc_reg_write(handle, reg, writeval);
}

int iio_capi_adc_init(struct iio_capi_adc *adc, struct capi_adc_chan_handle **chans,
		const struct iio_capi_chan_desc *descs, unsigned int nb_chans)
{
	uint32_t info = IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_RAW), avail = 0;
	const struct capi_adc_ops *ops;
	unsigned int i;

	if (!adc || !chans || !nb_chans || nb_chans > IIO_CAPI_ADC_MAX_CHANNELS ||
			!chans[0] || !chans[0]->adc_handle || !chans[0]->adc_handle->adc_ops)
		return -EINVAL;

	/* What the driver has, from its ops: the channels are one ADC's. */
	ops = chans[0]->adc_handle->adc_ops;
	if (ops->chan_get_scale)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SCALE);
	if (ops->chan_get_offset)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_OFFSET);
	if (ops->chan_get_samples_hz)
		info |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SAMP_FREQ);

	/* A list of the values a writable one takes */
	if (ops->chan_get_scale && ops->chan_set_scale && ops->chan_get_scale_available)
		avail |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SCALE);
	if (ops->chan_get_samples_hz && ops->chan_set_samples_hz &&
			ops->chan_get_samples_hz_available)
		avail |= IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SAMP_FREQ);

	for (i = 0; i < nb_chans; i++) {
		const struct capi_adc_chan_handle *h = chans[i];

		/* A code: up to 32 bits signed, 31 unsigned (capi_adc.h) */
		if (!h || h->adc_handle != chans[0]->adc_handle || !h->resolution ||
				h->resolution > (h->is_signed ? 32 : 31))
			return -EINVAL;

		adc->chans[i] = (struct iio_capi_chan){
			.type = IIO_CAPI_VOLTAGE,
			.channel = (int)h->chan_id,
			.info = info,
			.info_avail = avail,
			.scan_index = (int)i,
			/* the codes, as the driver states them */
			.scan = iio_capi_scan_of(h->resolution, h->is_signed, 0, false),
		};
		if (descs)
			iio_capi_chan_describe(&adc->chans[i], &descs[i]);
	}

	adc->handles = chans;
	adc->stream_nb_chans = 0;

	adc->table.name = NULL;
	adc->table.dev = adc;
	adc->table.channels = adc->chans;
	adc->table.nb_channels = nb_chans;
	adc->ops = (struct iio_capi_table_ops){
		.read_raw = adc_read_raw,
		.write_raw = adc_write_raw,
		.read_avail = adc_read_avail,
		.read_scan = adc_read_scan,
	};
	if (ops->stream_enable && ops->stream_disable && ops->stream_get_format &&
			ops->read_samples) {
		adc->ops.read_scans = adc_read_scans;
		adc->ops.enable_buffer = adc_enable_buffer;
	}
	if (ops->reg_read || ops->reg_write)
		adc->ops.reg_access = adc_reg_access;
	adc->table.ops = &adc->ops;
	/* A part with a rate of the ADC, not per channel (capi_adc.h): the
	 * device's sampling_frequency */
	adc->table.info = 0;
	adc->table.info_avail = 0;
	if (ops->get_samples_hz && !ops->chan_get_samples_hz) {
		adc->table.info = IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SAMP_FREQ);
		if (ops->set_samples_hz && ops->get_samples_hz_available)
			adc->table.info_avail = IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_SAMP_FREQ);
	}
	adc->table.ext = NULL;

	return 0;
}

int iio_capi_adc_register(struct iio_capi_adc *adc, const char *name,
		struct capi_adc_chan_handle **chans, const struct iio_capi_chan_desc *descs,
		unsigned int nb_chans, const struct iio_capi_ext *ext)
{
	int ret;

	if (!name)
		return -EINVAL;

	ret = iio_capi_adc_init(adc, chans, descs, nb_chans);
	if (ret)
		return ret;

	adc->table.name = name;
	adc->table.ext = ext;

	return iio_capi_table_register(&adc->table);
}
