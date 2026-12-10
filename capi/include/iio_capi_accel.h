/*
 * Copyright (c) 2026 Analog Devices, Inc.
 *
 * SPDX-License-Identifier: MIT
 */

/*
 * Serves an accelerometer behind capi_accel (any driver's capi_accel_ops)
 * as an IIO device: input channels
 * accel_x, accel_y and accel_z, with raw, scale (m/s^2 per code; writable
 * with a scale_available list when the driver lists its ranges, writing a
 * listed scale setting its range),
 * sampling_frequency (Hz), calibbias (the part's calibration offset of the
 * axis) and filter_high_pass_3db_frequency (Hz), each there when the driver has its getter and writable when it has
 * its setter, plus <attribute>_available lists for the writable ones the
 * driver lists (sampling_frequency, the high-pass filter); sampling_frequency
 * in a buffer of whole scans of the codes (the handle's resolution, two's
 * complement: le:s20/32>>0 for the ADXL355).
 *
 * With a driver that streams (stream_enable, stream_disable,
 * stream_get_format, read_samples), decoded from the driver's scans as
 * stream_get_format says they are stored (a scan larger than
 * IIO_CAPI_ACCEL_STREAM_BUF bytes: -ENOMEM when the buffer is enabled),
 * the buffer's scans are the part's samples, one per sampling_frequency
 * period, each following the previous one; where samples were lost (the
 * part's FIFO filled up while a block was being sent), the stream is
 * restarted, so a capture has a gap there. Without, a scan is the latest
 * sample (capi_accel_read_raw()), read as fast as the buffer asks.
 *
 * A device of its own (iio_capi_accel_register()), or the accelerometer of
 * a part that is more classes (an ADXL355's temperature sensor, a
 * capi_temp: iio_capi_accel_init(), then iio_capi_part.h).
 */

#ifndef CAPI_INCLUDE_IIO_CAPI_ACCEL_H_
#define CAPI_INCLUDE_IIO_CAPI_ACCEL_H_

#include <capi_accel.h>
#include <iio_capi_table.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The channels: the three axes. */
#define IIO_CAPI_ACCEL_NB_CHANNELS 3

/* One accelerometer served. Filled by iio_capi_accel_init() or
 * iio_capi_accel_register(); keep it and the handle for as long as the
 * context exists. */
/* Room for the scans of a capture as the driver stores them, before they
 * are decoded: a scan must fit. */
#ifndef IIO_CAPI_ACCEL_STREAM_BUF
#define IIO_CAPI_ACCEL_STREAM_BUF 96
#endif

struct iio_capi_accel {
	struct iio_capi_table_device table;
	struct iio_capi_chan chans[IIO_CAPI_ACCEL_NB_CHANNELS];
	struct iio_capi_table_ops ops;
	struct capi_accel_handle *handle;
	/* How the driver stores the streamed axes in a scan */
	struct capi_stream_chan_format stream_fmts[IIO_CAPI_ACCEL_NB_CHANNELS];
	uint32_t stream_nb_axes;
	uint32_t stream_scan_bytes;
	uint8_t stream_buf[IIO_CAPI_ACCEL_STREAM_BUF];
};

/*
 * Fill accel's table for an accelerometer, not registered: for
 * iio_capi_part_register(). handle is what capi_accel_init() gave; its
 * resolution is the bits of a sample. scale and sampling_frequency are
 * there when the driver has get_scale and get_samples_hz; sampling_frequency
 * is writable when it has set_samples_hz. The driver's reg_read and
 * reg_write ops, if it has either, are the debug attribute
 * direct_reg_access. Returns 0, or -EINVAL for
 * missing arguments, a driver without read_raw, or a resolution of 0 or
 * over 32.
 */
int iio_capi_accel_init(struct iio_capi_accel *accel, struct capi_accel_handle *handle);

/*
 * iio_capi_accel_init(), and the accelerometer added to the context as the
 * IIO device name. ext is the part's own attributes (on the channels, the
 * device, its buffer, or debug ones), iio_capi_table.h; NULL for none
 * (ext's reg_access, given, is served instead of the driver's). Returns
 * what iio_capi_accel_init() does, -EINVAL for no name, or what
 * iio_capi_table_register() returns.
 */
int iio_capi_accel_register(struct iio_capi_accel *accel, const char *name,
		struct capi_accel_handle *handle, const struct iio_capi_ext *ext);

#ifdef __cplusplus
}
#endif

#endif /* CAPI_INCLUDE_IIO_CAPI_ACCEL_H_ */
