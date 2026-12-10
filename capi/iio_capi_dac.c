/*
 * Copyright (c) 2026 Analog Devices, Inc.
 *
 * SPDX-License-Identifier: MIT
 */

/*
 * A DAC behind capi_dac as a table device: the table has its channels, a
 * raw write goes to capi_dac_chan_write(), and an output buffer's scans to
 * the driver's stream (capi_dac_write_samples(), encoded as
 * capi_dac_stream_get_format() says) when it has one, else to
 * capi_dac_chan_write().
 */

#include <capi_dac.h>
#include <capi_stream.h>
#include <errno.h>
#include <iio_capi_dac.h>
#include <iio_capi_table.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static unsigned int dac_chan_index(const struct iio_capi_dac *dac, const struct iio_capi_chan *chan)
{
	return (unsigned int)(chan - dac->chans);
}

static int dac_write(struct iio_capi_dac *dac, unsigned int i, int32_t val)
{
	int ret;

	ret = capi_dac_chan_write(dac->handles[i], val);
	if (ret)
		return ret;

	dac->last[i] = val;

	return 0;
}

/* raw: the code the channel outputs, read back from the driver, or as last
 * written where it has no read. */
static int dac_read_raw(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		int32_t *val, int32_t *val2)
{
	const struct iio_capi_dac *dac = dev;
	unsigned int i = dac_chan_index(dac, chan);
	int ret;

	(void)val2;

	if (info != IIO_CAPI_INFO_RAW)
		return -EINVAL;

	if (dac->handles[i]->dac_handle->dac_ops->chan_read) {
		ret = capi_dac_chan_read(dac->handles[i], val);
		return ret ? ret : IIO_CAPI_VAL_INT;
	}

	*val = dac->last[i];

	return IIO_CAPI_VAL_INT;
}

static int dac_write_raw(void *dev, const struct iio_capi_chan *chan, enum iio_capi_info info,
		const struct capi_value *value)
{
	struct iio_capi_dac *dac = dev;

	if (info != IIO_CAPI_INFO_RAW)
		return -EPERM;

	/* A code is whole: what is written as INT_PLUS_NANO, its val. */
	return dac_write(dac, dac_chan_index(dac, chan), value->val);
}

/* The driver's stream of the channels in mask, in table order: the order
 * of a scan's values; and how it stores them in its scans. */
static int dac_stream_enable(struct iio_capi_dac *dac, uint32_t mask)
{
	struct capi_dac_handle *handle = dac->handles[0]->dac_handle;
	uint32_t nb = IIO_CAPI_DAC_MAX_CHANNELS;
	unsigned int i;
	int ret;

	dac->stream_nb_chans = 0;
	for (i = 0; i < dac->table.nb_channels; i++)
		if (mask & (1u << i))
			dac->stream_chans[dac->stream_nb_chans++] = dac->handles[i];
	dac->stream_mask = mask;

	ret = capi_dac_stream_enable(handle, dac->stream_chans, dac->stream_nb_chans);
	if (ret)
		return ret;

	ret = capi_dac_stream_get_format(handle, dac->stream_fmts, &nb, &dac->stream_scan_bytes);
	if (!ret && (nb != dac->stream_nb_chans || !dac->stream_scan_bytes))
		ret = -EIO;
	else if (!ret && dac->stream_scan_bytes > sizeof(dac->stream_buf))
		ret = -ENOMEM;
	if (ret)
		capi_dac_stream_disable(handle);

	return ret;
}

static int dac_enable_buffer(void *dev, uint32_t mask, bool enable)
{
	struct iio_capi_dac *dac = dev;

	if (!dac->stream)
		return 0;

	return enable ? dac_stream_enable(dac, mask)
		      : capi_dac_stream_disable(dac->handles[0]->dac_handle);
}

/* One scan, encoded as the driver stores it, queued to its stream. */
static int dac_queue_scan(struct iio_capi_dac *dac, const int32_t *values)
{
	uint32_t k;
	int ret;

	memset(dac->stream_buf, 0, dac->stream_scan_bytes);
	for (k = 0; k < dac->stream_nb_chans; k++)
		capi_stream_encode(&dac->stream_fmts[k], dac->stream_buf, values[k]);

	ret = capi_dac_write_samples(
			dac->handles[0]->dac_handle, dac->stream_buf, 1, CAPI_STREAM_WAIT_FOREVER);
	if (ret < 0)
		return ret;

	return ret == 1 ? 0 : -EIO;
}

/* A scan: queued to the driver's stream when it has one, else a
 * capi_dac_chan_write() of each channel in mask. */
static int dac_write_scan(void *dev, uint32_t mask, const int32_t *values)
{
	struct iio_capi_dac *dac = dev;
	unsigned int i, k = 0;
	int ret;

	if (dac->stream) {
		ret = dac_queue_scan(dac, values);
		if (ret == -EPIPE) {
			/* The DAC ran out of scans, mostly while the next block
			 * was being received: a new stream starts with this one. */
			ret = dac_stream_enable(dac, dac->stream_mask);
			if (!ret)
				ret = dac_queue_scan(dac, values);
		}
		if (ret)
			return ret;

		for (i = 0; i < dac->table.nb_channels; i++)
			if (mask & (1u << i))
				dac->last[i] = values[k++];

		return 0;
	}

	for (i = 0; i < dac->table.nb_channels; i++) {
		if (!(mask & (1u << i)))
			continue;

		ret = dac_write(dac, i, values[k++]);
		if (ret)
			return ret;
	}

	return 0;
}

/* direct_reg_access: the DAC's registers, read with readval, else written */
static int dac_reg_access(void *dev, uint32_t reg, uint32_t writeval, uint32_t *readval)
{
	struct iio_capi_dac *dac = dev;
	struct capi_dac_handle *handle = dac->handles[0]->dac_handle;

	return readval ? capi_dac_reg_read(handle, reg, readval)
		       : capi_dac_reg_write(handle, reg, writeval);
}

int iio_capi_dac_init(struct iio_capi_dac *dac, struct capi_dac_chan_handle **chans,
		const struct iio_capi_chan_desc *descs, unsigned int nb_chans)
{
	const struct capi_dac_ops *ops;
	unsigned int i;

	if (!dac || !chans || !nb_chans || nb_chans > IIO_CAPI_DAC_MAX_CHANNELS || !chans[0] ||
			!chans[0]->dac_handle || !chans[0]->dac_handle->dac_ops)
		return -EINVAL;

	ops = chans[0]->dac_handle->dac_ops;

	for (i = 0; i < nb_chans; i++) {
		const struct capi_dac_chan_handle *h = chans[i];

		/* A code: up to 32 bits signed, 31 unsigned (capi_dac.h) */
		if (!h || h->dac_handle != chans[0]->dac_handle || !h->resolution ||
				h->resolution > (h->is_signed ? 32 : 31))
			return -EINVAL;

		dac->chans[i] = (struct iio_capi_chan){
			.type = IIO_CAPI_VOLTAGE,
			.channel = (int)h->chan_id,
			.output = true,
			.info = IIO_CAPI_INFO_BIT(IIO_CAPI_INFO_RAW),
			.scan_index = (int)i,
			/* the codes, as the driver states them */
			.scan = iio_capi_scan_of(h->resolution, h->is_signed, 0, false),
		};
		if (descs)
			iio_capi_chan_describe(&dac->chans[i], &descs[i]);
		dac->last[i] = 0;
	}

	dac->handles = chans;
	dac->stream = ops->stream_enable && ops->stream_disable && ops->stream_get_format &&
		      ops->write_samples;
	dac->stream_nb_chans = 0;

	dac->table.name = NULL;
	dac->table.dev = dac;
	dac->table.channels = dac->chans;
	dac->table.nb_channels = nb_chans;
	dac->ops = (struct iio_capi_table_ops){
		.read_raw = dac_read_raw,
		.write_raw = dac_write_raw,
		.enable_buffer = dac_enable_buffer,
		.write_scan = dac_write_scan,
	};
	if (ops->reg_read || ops->reg_write)
		dac->ops.reg_access = dac_reg_access;
	dac->table.ops = &dac->ops;
	dac->table.info = 0;
	dac->table.info_avail = 0;
	dac->table.ext = NULL;

	return 0;
}

int iio_capi_dac_register(struct iio_capi_dac *dac, const char *name,
		struct capi_dac_chan_handle **chans, const struct iio_capi_chan_desc *descs,
		unsigned int nb_chans, const struct iio_capi_ext *ext)
{
	int ret;

	if (!name)
		return -EINVAL;

	ret = iio_capi_dac_init(dac, chans, descs, nb_chans);
	if (ret)
		return ret;

	dac->table.name = name;
	dac->table.ext = ext;

	return iio_capi_table_register(&dac->table);
}
