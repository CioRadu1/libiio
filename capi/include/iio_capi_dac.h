/*
 * Copyright (c) 2026 Analog Devices, Inc.
 * SPDX-License-Identifier: MIT
 */

/*
 * A DAC behind capi_dac as an IIO device: one output voltage channel per
 * channel handle (or as the part describes it, descs), with raw (written
 * to the channel; read back from it, or as last written where the driver
 * cannot read it) and an output buffer, its scans queued to the driver's
 * stream when it has one, else written channel by channel.
 */

#ifndef CAPI_INCLUDE_IIO_CAPI_DAC_H_
#define CAPI_INCLUDE_IIO_CAPI_DAC_H_

#include <capi_dac.h>
#include <iio_capi_desc.h>
#include <iio_capi_table.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef IIO_CAPI_DAC_MAX_CHANNELS
#define IIO_CAPI_DAC_MAX_CHANNELS 16
#endif

/* Room for one scan as the driver stores it, encoded before it is queued:
 * a scan must fit. */
#ifndef IIO_CAPI_DAC_STREAM_BUF
#define IIO_CAPI_DAC_STREAM_BUF 64
#endif

struct iio_capi_dac {
	struct iio_capi_table_device table;
	struct iio_capi_chan chans[IIO_CAPI_DAC_MAX_CHANNELS];
	struct iio_capi_table_ops ops;
	struct capi_dac_chan_handle **handles;
	/* What each channel was last written, for a driver without a read */
	int32_t last[IIO_CAPI_DAC_MAX_CHANNELS];
	/* The driver streams; the stream's channels, in table order, and how
	 * it stores their codes in a scan */
	bool stream;
	uint32_t stream_mask;
	struct capi_dac_chan_handle *stream_chans[IIO_CAPI_DAC_MAX_CHANNELS];
	struct capi_stream_chan_format stream_fmts[IIO_CAPI_DAC_MAX_CHANNELS];
	uint32_t stream_nb_chans;
	uint32_t stream_scan_bytes;
	uint8_t stream_buf[IIO_CAPI_DAC_STREAM_BUF];
};

/* Serve the channels (one DAC's) as the IIO device name. Each channel's
 * codes are as its driver set resolution and is_signed on its handle.
 * descs says what each output is (iio_capi_desc.h), descs[i] for chans[i];
 * NULL for voltage<chan_id>. ext is the part's own attributes (on the
 * channels, the device, its buffer, or debug ones), iio_capi_table.h; NULL
 * for none. The driver's reg_read and reg_write ops, if it has either, are
 * the debug attribute direct_reg_access (ext's reg_access, given, is served
 * instead). With a driver that streams (stream_enable, stream_disable,
 * stream_get_format, write_samples), enabling the buffer starts its stream
 * of the buffer's channels, and fails with -ENOMEM for a scan larger than
 * IIO_CAPI_DAC_STREAM_BUF bytes; where the DAC ran out of scans (-EPIPE),
 * the stream is restarted. Returns -EINVAL for missing arguments, channels
 * of different DACs, a resolution of 0 or more than a code holds (32 bits,
 * 31 unsigned), and descriptions iio_capi_table_register() refuses. */
int iio_capi_dac_register(struct iio_capi_dac *dac, const char *name,
		struct capi_dac_chan_handle **chans, const struct iio_capi_chan_desc *descs,
		unsigned int nb_chans, const struct iio_capi_ext *ext);

/* What iio_capi_dac_register() does but the registering: dac's table
 * filled, for the DAC of a part that is more classes (iio_capi_part.h). */
int iio_capi_dac_init(struct iio_capi_dac *dac, struct capi_dac_chan_handle **chans,
		const struct iio_capi_chan_desc *descs, unsigned int nb_chans);

#ifdef __cplusplus
}
#endif

#endif /* CAPI_INCLUDE_IIO_CAPI_DAC_H_ */
