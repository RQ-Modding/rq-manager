/* A PNG writer for --shot: 8-bit RGBA, no filter, zlib's deflate. */
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "manager.h"

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static size_t chunk(uint8_t *out, const char *type, const uint8_t *data, uint32_t n)
{
	put32(out, n);
	memcpy(out + 4, type, 4);
	if (n)
		memcpy(out + 8, data, n);
	uint32_t crc = (uint32_t)crc32(0, out + 4, n + 4);
	put32(out + 8 + n, crc);
	return 12 + n;
}

bool save_png(const char *path, const uint8_t *rgba, int w, int h)
{
	size_t row = (size_t)w * 4 + 1, raw_n = row * h;
	uint8_t *raw = xmalloc(raw_n);
	for (int y = 0; y < h; y++) {
		raw[y * row] = 0;
		memcpy(raw + y * row + 1, rgba + (size_t)y * w * 4, (size_t)w * 4);
	}
	uLongf z_n = compressBound((uLong)raw_n);
	uint8_t *z = xmalloc(z_n);
	if (compress2(z, &z_n, raw, (uLong)raw_n, 6) != Z_OK) {
		free(raw);
		free(z);
		return false;
	}
	free(raw);
	uint8_t *out = xmalloc(z_n + 128);
	size_t len = 0;
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
	memcpy(out, sig, 8);
	len = 8;
	uint8_t ihdr[13];
	put32(ihdr, (uint32_t)w);
	put32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8;
	ihdr[9] = 6;
	ihdr[10] = ihdr[11] = ihdr[12] = 0;
	len += chunk(out + len, "IHDR", ihdr, 13);
	len += chunk(out + len, "IDAT", z, (uint32_t)z_n);
	len += chunk(out + len, "IEND", NULL, 0);
	free(z);
	bool ok = fs_write(path, out, len);
	free(out);
	return ok;
}
