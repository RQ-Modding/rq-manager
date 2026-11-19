/* Reading a zip: the central directory, then each entry stored or deflated, its CRC checked
 * (zlib). The whole file is read into memory: RQ MOD's zip is about 30 MB, a mod's a few KB.
 * ZIP64 and encryption are refused; neither the engine's nor the mods' zips use them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "manager.h"

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

void zip_close(struct zip *z)
{
	for (int i = 0; i < z->n; i++)
		free(z->e[i].name);
	free(z->e);
	free(z->data);
	memset(z, 0, sizeof *z);
}

bool zip_open(struct zip *z, const char *path)
{
	memset(z, 0, sizeof *z);
	z->data = fs_read(path, &z->size);
	if (!z->data) {
		say_error("Could not read %s", path);
		return false;
	}
	/* The end of the central directory: its signature within the last 64 KB and 22 bytes. */
	const uint8_t *d = z->data;
	size_t n = z->size;
	long eocd = -1;
	for (long i = (long)n - 22; i >= 0 && (size_t)i + 65557 >= n; i--)
		if (u32(d + i) == 0x06054b50) {
			eocd = i;
			break;
		}
	if (eocd < 0) {
		say_error("%s is not a zip", path);
		zip_close(z);
		return false;
	}
	uint16_t count = u16(d + eocd + 10);
	uint32_t cd_size = u32(d + eocd + 12), cd_off = u32(d + eocd + 16);
	if (count == 0xffff || cd_off == 0xffffffff || (size_t)cd_off + cd_size > n) {
		say_error("%s: a zip this Manager cannot read (ZIP64 or damaged)", path);
		zip_close(z);
		return false;
	}
	z->e = xcalloc(count, sizeof *z->e);
	size_t p = cd_off;
	for (int i = 0; i < count; i++) {
		if (p + 46 > n || u32(d + p) != 0x02014b50) {
			say_error("%s: damaged central directory", path);
			zip_close(z);
			return false;
		}
		uint16_t flags = u16(d + p + 8);
		uint16_t name_len = u16(d + p + 28), extra_len = u16(d + p + 30), comment_len = u16(d + p + 32);
		if (p + 46 + name_len > n) {
			say_error("%s: damaged central directory", path);
			zip_close(z);
			return false;
		}
		struct zip_entry *e = &z->e[z->n++];
		e->method = u16(d + p + 10);
		e->crc = u32(d + p + 16);
		e->csize = u32(d + p + 20);
		e->usize = u32(d + p + 24);
		e->local = u32(d + p + 42);
		e->name = xmalloc(name_len + 1);
		memcpy(e->name, d + p + 46, name_len);
		e->name[name_len] = 0;
		for (char *c = e->name; *c; c++)
			if (*c == '\\')
				*c = '/';
		e->dir = name_len && e->name[name_len - 1] == '/';
		if (flags & 1) {
			say_error("%s: %s is encrypted", path, e->name);
			zip_close(z);
			return false;
		}
		p += 46 + name_len + extra_len + comment_len;
	}
	return true;
}

int zip_find(struct zip *z, const char *name)
{
	for (int i = 0; i < z->n; i++)
		if (!strcmp(z->e[i].name, name))
			return i;
	return -1;
}

/* A name that stays inside the folder it is extracted to. */
bool zip_name_safe(const char *name)
{
	if (!name[0] || name[0] == '/' || strchr(name, ':') || strchr(name, '\\'))
		return false;
	const char *s = name;
	while (*s) {
		const char *e = strchr(s, '/');
		size_t len = e ? (size_t)(e - s) : strlen(s);
		if ((len == 2 && s[0] == '.' && s[1] == '.') || (len == 1 && s[0] == '.'))
			return false;
		if (!e)
			break;
		s = e + 1;
	}
	return true;
}

uint8_t *zip_read(struct zip *z, int i, size_t *n)
{
	struct zip_entry *e = &z->e[i];
	const uint8_t *d = z->data;
	if ((size_t)e->local + 30 > z->size || u32(d + e->local) != 0x04034b50) {
		say_error("%s: damaged entry", e->name);
		return NULL;
	}
	size_t start = e->local + 30 + u16(d + e->local + 26) + u16(d + e->local + 28);
	if (start + e->csize > z->size) {
		say_error("%s: damaged entry", e->name);
		return NULL;
	}
	uint8_t *out = xmalloc((size_t)e->usize + 1);
	if (e->method == 0) {
		if (e->csize != e->usize) {
			say_error("%s: damaged entry", e->name);
			free(out);
			return NULL;
		}
		memcpy(out, d + start, e->usize);
	} else if (e->method == 8) {
		z_stream s = { 0 };
		if (inflateInit2(&s, -15) != Z_OK) {
			free(out);
			return NULL;
		}
		s.next_in = (Bytef *)(d + start);
		s.avail_in = e->csize;
		s.next_out = out;
		s.avail_out = e->usize;
		int rc = inflate(&s, Z_FINISH);
		bool ok = rc == Z_STREAM_END && s.total_out == e->usize;
		inflateEnd(&s);
		if (!ok) {
			say_error("%s: could not unpack it", e->name);
			free(out);
			return NULL;
		}
	} else {
		say_error("%s: packed in a way this Manager cannot read (method %u)", e->name, e->method);
		free(out);
		return NULL;
	}
	if (crc32(0, out, e->usize) != e->crc) {
		say_error("%s: its check sum is wrong (damaged download)", e->name);
		free(out);
		return NULL;
	}
	out[e->usize] = 0;
	if (n)
		*n = e->usize;
	return out;
}
