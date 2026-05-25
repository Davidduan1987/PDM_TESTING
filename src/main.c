/*
 * Copyright (c) 2012-2014 Wind River Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>
#include <zephyr/audio/dmic.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(pdm_flash, LOG_LEVEL_INF);

#define SAMPLE_RATE_HZ 16000
#define SAMPLE_BIT_WIDTH 16
#define CHANNEL_COUNT 2
#define BYTES_PER_SAMPLE sizeof(int16_t)
#define READ_TIMEOUT_MS 1000
#define PCM_STORAGE_OFFSET 0x000b6000U
#define PCM_STORAGE_SIZE (500U * 1024U)
#define PCM_STORAGE_END (PCM_STORAGE_OFFSET + PCM_STORAGE_SIZE)

#define BLOCK_SIZE(_sample_rate, _channel_count) \
	(BYTES_PER_SAMPLE * ((_sample_rate) / 100) * (_channel_count))

#define MAX_BLOCK_SIZE BLOCK_SIZE(SAMPLE_RATE_HZ, CHANNEL_COUNT)
#define BLOCK_COUNT 8

BUILD_ASSERT((PCM_STORAGE_SIZE % 16U) == 0U);
BUILD_ASSERT((MAX_BLOCK_SIZE % 16U) == 0U);

K_MEM_SLAB_DEFINE_STATIC(pdm_mem_slab, MAX_BLOCK_SIZE, BLOCK_COUNT, 4);

static const struct device *const dmic_dev = DEVICE_DT_GET(DT_NODELABEL(dmic_dev));
static const struct device *const flash_dev = DEVICE_DT_GET(DT_NODELABEL(rram_controller));
static const struct gpio_dt_spec start_button = GPIO_DT_SPEC_GET(DT_ALIAS(sw1), gpios);

static struct gpio_callback start_button_cb;
static atomic_t start_requested;

static int pdm_configure(void)
{
	struct pcm_stream_cfg stream = {
		.pcm_rate = SAMPLE_RATE_HZ,
		.pcm_width = SAMPLE_BIT_WIDTH,
		.block_size = MAX_BLOCK_SIZE,
		.mem_slab = &pdm_mem_slab,
	};
	struct dmic_cfg cfg = {
		.io = {
			.min_pdm_clk_freq = 1000000,
			.max_pdm_clk_freq = 3500000,
			.min_pdm_clk_dc = 40,
			.max_pdm_clk_dc = 60,
		},
		.streams = &stream,
		.channel = {
			.req_num_streams = 1,
			.req_num_chan = CHANNEL_COUNT,
			.req_chan_map_lo = dmic_build_channel_map(0, 0, PDM_CHAN_LEFT) |
					   dmic_build_channel_map(1, 0, PDM_CHAN_RIGHT),
		},
	};

	return dmic_configure(dmic_dev, &cfg);
}

static void start_button_handler(const struct device *dev,
				 struct gpio_callback *cb,
				 uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);

	if ((pins & BIT(start_button.pin)) != 0) {
		atomic_set(&start_requested, 1);
	}
}

static int button_configure(const struct gpio_dt_spec *button,
			    struct gpio_callback *cb,
			    gpio_callback_handler_t handler)
{
	int ret;

	if (!device_is_ready(button->port)) {
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(button, GPIO_INPUT);
	if (ret < 0) {
		return ret;
	}

	ret = gpio_pin_interrupt_configure_dt(button, GPIO_INT_EDGE_TO_ACTIVE);
	if (ret < 0) {
		return ret;
	}

	gpio_init_callback(cb, handler, BIT(button->pin));
	return gpio_add_callback(button->port, cb);
}

static int pcm_record_to_flash(void)
{
	size_t written = 0;
	int ret;

	if (!device_is_ready(flash_dev)) {
		LOG_ERR("flash device is not ready");
		return -ENODEV;
	}

	LOG_INF("PCM storage start: addr=0x%08x size=%u bytes",
		(uint32_t)PCM_STORAGE_OFFSET, PCM_STORAGE_SIZE);
	LOG_INF("Erasing PCM storage...");

	ret = flash_erase(flash_dev, PCM_STORAGE_OFFSET, PCM_STORAGE_SIZE);
	if (ret < 0) {
		LOG_ERR("flash_erase failed: %d", ret);
		return ret;
	}

	ret = dmic_trigger(dmic_dev, DMIC_TRIGGER_START);
	if (ret < 0) {
		LOG_ERR("PDM start failed: %d", ret);
		return ret;
	}

	LOG_INF("PDM recording started");

	while (written < PCM_STORAGE_SIZE) {
		void *buffer;
		size_t size;
		size_t write_size;

		ret = dmic_read(dmic_dev, 0, &buffer, &size, READ_TIMEOUT_MS);
		if (ret < 0) {
			LOG_ERR("PDM read failed: %d", ret);
			(void)dmic_trigger(dmic_dev, DMIC_TRIGGER_STOP);
			return ret;
		}

		write_size = MIN(size, PCM_STORAGE_SIZE - written);
		ret = flash_write(flash_dev, PCM_STORAGE_OFFSET + written, buffer, write_size);
		k_mem_slab_free(&pdm_mem_slab, buffer);

		if (ret < 0) {
			LOG_ERR("flash_write failed at %u: %d", written, ret);
			(void)dmic_trigger(dmic_dev, DMIC_TRIGGER_STOP);
			return ret;
		}

		written += write_size;
	}

	(void)dmic_trigger(dmic_dev, DMIC_TRIGGER_STOP);

	LOG_INF("PCM recording done: %u bytes", written);
	LOG_INF("Read with J-Flash: start=0x%08x length=0x%08x end=0x%08x",
		(uint32_t)PCM_STORAGE_OFFSET,
		(uint32_t)PCM_STORAGE_SIZE,
		(uint32_t)PCM_STORAGE_END);

	return 0;
}

int main(void)
{
	int ret;

	if (!device_is_ready(dmic_dev) || !device_is_ready(flash_dev)) {
		return 0;
	}

	ret = button_configure(&start_button, &start_button_cb, start_button_handler);
	if (ret < 0) {
		return 0;
	}

	ret = pdm_configure();
	if (ret < 0) {
		LOG_ERR("PDM configure failed: %d", ret);
		return 0;
	}

	LOG_INF("Ready. Press button1 to record %u bytes PCM to flash", PCM_STORAGE_SIZE);

	while (1) {
		if (atomic_cas(&start_requested, 1, 0)) {
			(void)pcm_record_to_flash();
			LOG_INF("Ready. Press button1 to record again");
		}

		k_sleep(K_MSEC(10));
	}
}
