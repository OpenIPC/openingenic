// SPDX-FileCopyrightText: © 2023 Allegro DVT <github-ip@allegrodvt.com>
// SPDX-License-Identifier: MIT
/* Rate-distortion factors by QP, for the start of EP1 */
#include "enc_ctx.h"

#define LAMBDA_WORDS 52

static int hex_digit(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return 0;
}

/* one word of 8 hexadecimal digits a line */
bool LoadLambdaFromFile(const char *path, TBufferEP *ep1)
{
	uint32_t *out = (uint32_t *)ep1->tMD.pVirtualAddr;
	FILE *f = fopen(path, "r");
	char line[256] = "";
	int i, n = 0;

	if (!f)
		return false;
	while (n < LAMBDA_WORDS && fgets(line, sizeof(line), f)) {
		uint32_t v = 0;

		for (i = 0; i < 8; i++)
			v = v << 4 | hex_digit(line[i]);
		out[n++] = v;
	}
	fclose(f);		/* the original forgets it when the file is too short */
	if (n < LAMBDA_WORDS)
		return false;
	ep1->uFlags |= EP1_HAS_LAMBDAS;
	return true;
}

void LoadCustomLda(TBufferEP *ep1)
{
	static const uint32_t lambdas[ENC_T41 ? 64 : LAMBDA_WORDS] = {
		0xe554d629, 0x47c1653e, 0xe8cb457b, 0xac8b8628, 0x1132b8d1, 0xe6ad81a9, 0x733cdae1, 0xf950c2ff,
		0xf8804b50, 0x66486fb9, 0xf3c6c2fe, 0xf17196ea, 0xe19e46c7, 0x01a676fc, 0x58d4f4fc, 0x01d11f0c,
		0xc775b5cc, 0x034d3c3b, 0xfa7bfbee, 0x959a7fa7, 0xedfa39b0, 0x5983a926, 0xc7ed53f2, 0xb8961741,
		0xe78dd8d0, 0x00d518f4, 0xa97c888e, 0x81705118, 0x6b43b225, 0xcc0fff6a, 0x09f97914, 0x95414bf5,
		0x4806e2ed, 0x965b732f, 0x25fcb21d, 0x73c39e3f, 0x5b29a518, 0x34deecec, 0x26d90f8e, 0xfa52e106,
		0x062998de, 0xbdd8d02c, 0xd88d6187, 0xb22619af, 0x02348d38, 0xf3494557, 0x6b4a4d1c, 0x0099d2e8,
		0x13c2fbb3, 0x5a2c1152, 0x97cbc06c, 0x1e86ee78,
	};
	Rtos_Memcpy(ep1->tMD.pVirtualAddr, lambdas, sizeof(lambdas));
}
