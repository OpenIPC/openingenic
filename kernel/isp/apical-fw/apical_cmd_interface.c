/*
 * The ISP firmware of T10, T20 and T30: the command interface over
 * registers.  A tuning tool, e.g. over JTAG, writes a request; the firmware
 * polls it and puts the status in its place.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */
#include <linux/string.h>

#include <apical-isp/apical_isp_io.h>
#include "apical_command_api.h"
#include "apical_cmd_interface.h"

/*
 * CMD:  7:0 request or status, 15:8 a small argument.
 * DATA: 7:0 see below, 15:8 and 23:16 arguments.
 * A 32-bit value is spread over CMD 15:8 (its highest byte), CMD 23:16,
 * CMD 31:24 and DATA 7:0.  The registers are the unused flash timer's.
 */
#define CMD_REG				0x2048
#define DATA_REG			0x204c

enum cmd_request {
	CMD_RESET			= 0,
	CMD_SET_TYPE			= 1,
	CMD_SET_ID			= 2,
	CMD_SET_DIRECTION		= 3,
	CMD_SET_VALUE			= 4,
	CMD_API_COMMAND			= 5,
	CMD_STATUS_DONE			= 6,
	CMD_SET_DATA_SIZE		= 7,
	CMD_STATUS_ERROR		= 8,
	CMD_WRITE_BUFFER		= 9,
	CMD_READ_BUFFER			= 10,
	CMD_API_CALIBRATION		= 11,
	CMD_API_GET			= 12,	/* a whole command at once */
	CMD_API_SET			= 13,
};

#define API_CMD_BUFFER_SIZE		4096	/* bytes */

static apical_api_control_t api;
static uint32_t api_cmd_buffer[API_CMD_BUFFER_SIZE / 4];

static uint32_t read_data(void)
{
	uint32_t data;

	data = (APICAL_READ_32(CMD_REG) >> 8 & 0xff) << 24;
	data |= (APICAL_READ_32(CMD_REG) >> 16 & 0xff) << 16;
	data |= (APICAL_READ_32(CMD_REG) >> 24) << 8;
	data |= APICAL_READ_32(DATA_REG) & 0xff;
	return data;
}

static void update_reg(uint32_t reg, uint32_t mask, uint32_t bits)
{
	APICAL_WRITE_32(reg, (APICAL_READ_32(reg) & ~mask) | bits);
}

static void write_data(uint32_t data)
{
	update_reg(CMD_REG, 0xff << 8, (data >> 24) << 8);
	update_reg(CMD_REG, 0xff << 16, data & 0xff << 16);
	update_reg(CMD_REG, 0xffU << 24, (data >> 8) << 24);
	update_reg(DATA_REG, 0xff, data & 0xff);
}

static uint8_t read_argument(void)
{
	return APICAL_READ_32(CMD_REG) >> 8;
}

static void write_status(uint8_t status)
{
	update_reg(CMD_REG, 0xff, status);
}

/* the word of the buffer to access; NULL if there is no such word */
static uint32_t *buffer_word(void)
{
	uint32_t index = APICAL_READ_32(DATA_REG) & 0xff00;

	index |= APICAL_READ_32(DATA_REG) >> 16 & 0xff;
	return index < (api.data_size + 3) / 4 ? &api_cmd_buffer[index] : NULL;
}

static void write_result(uint8_t result, uint32_t ret_value)
{
	write_data(ret_value);
	update_reg(DATA_REG, 0xff << 8, result << 8);
	write_status(CMD_STATUS_DONE);
}

void apical_cmd_process(void)
{
	/* the original showed the stack here when a command returned no value */
	uint32_t ret_value = 0;
	uint8_t request = APICAL_READ_32(CMD_REG);
	uint8_t result;
	uint32_t *word;

	switch (request) {
	case CMD_RESET:
		memset(&api, 0, sizeof(api));
		memset(api_cmd_buffer, 0, sizeof(api_cmd_buffer));
		update_reg(CMD_REG, 0, 0xff00);
		write_status(CMD_STATUS_DONE);
		break;
	case CMD_SET_TYPE:
		api.type = read_argument();
		write_status(CMD_STATUS_DONE);
		break;
	case CMD_SET_ID:
		api.id = read_argument();
		write_status(CMD_STATUS_DONE);
		break;
	case CMD_SET_DIRECTION:
		api.dir = read_argument();
		write_status(CMD_STATUS_DONE);
		break;
	case CMD_SET_VALUE:
		api.value = read_data();
		write_status(CMD_STATUS_DONE);
		break;
	case CMD_SET_DATA_SIZE:
		api.data_size = read_data();
		if (api.data_size <= API_CMD_BUFFER_SIZE) {
			write_status(CMD_STATUS_DONE);
		} else {
			api.data_size = 0;
			write_status(CMD_STATUS_ERROR);
		}
		break;
	case CMD_WRITE_BUFFER:
		word = buffer_word();
		if (word)
			*word = read_data();
		write_status(word ? CMD_STATUS_DONE : CMD_STATUS_ERROR);
		break;
	case CMD_READ_BUFFER:
		word = buffer_word();
		if (word)
			write_data(*word);
		write_status(word ? CMD_STATUS_DONE : CMD_STATUS_ERROR);
		break;
	case CMD_API_GET:
	case CMD_API_SET:
		api.type = APICAL_READ_32(DATA_REG) >> 8;
		api.id = APICAL_READ_32(DATA_REG) >> 16;
		api.value = read_data();
		api.dir = request == CMD_API_GET ? COMMAND_GET : COMMAND_SET;
		/* fall through */
	case CMD_API_COMMAND:
		result = apical_command(api.type, api.id, api.value, api.dir, &ret_value);
		write_result(result, ret_value);
		break;
	case CMD_API_CALIBRATION:
		result = apical_api_calibration(api.type, api.dir, api_cmd_buffer,
						api.data_size, &ret_value);
		write_result(result, ret_value);
		break;
	}

	/* data that an API command left, e.g. the histogram */
	if (apical_api_read_buffer((uint8_t *)api_cmd_buffer))
		apical_api_buffer_data_size = 0;
}
