/* Strings, versions, the log and the report of a step. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "manager.h"

bool g_cli;
bool g_json_out;   /* status: stdout holds only the JSON, the messages go to stderr */

void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p) {
		fprintf(stderr, APP_EXE ": out of memory\n");
		exit(1);
	}
	return p;
}

void *xcalloc(size_t n, size_t size)
{
	void *p = calloc(n ? n : 1, size ? size : 1);
	if (!p) {
		fprintf(stderr, APP_EXE ": out of memory\n");
		exit(1);
	}
	return p;
}

void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p) {
		fprintf(stderr, APP_EXE ": out of memory\n");
		exit(1);
	}
	return p;
}

char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *d = xmalloc(n);
	memcpy(d, s, n);
	return d;
}

size_t scopy(char *dst, size_t n, const char *src)
{
	if (!n)
		return 0;
	size_t len = strlen(src);
	if (len >= n)
		len = n - 1;
	memcpy(dst, src, len);
	dst[len] = 0;
	return len;
}

void join(char *out, size_t n, const char *a, const char *b)
{
	char buf[PATHN * 2];
	size_t la = strlen(a);
	if (la && (a[la - 1] == '\\' || a[la - 1] == '/'))
		snprintf(buf, sizeof buf, "%s%s", a, b);
	else
		snprintf(buf, sizeof buf, "%s\\%s", a, b);
	for (char *p = buf; *p; p++)
		if (*p == '/')
			*p = '\\';
	scopy(out, n, buf);
}

bool starts_with(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

bool ends_with(const char *s, const char *suffix)
{
	size_t a = strlen(s), b = strlen(suffix);
	return a >= b && !strcmp(s + a - b, suffix);
}

static bool version_parts(const char *v, long out[3])
{
	for (int i = 0; i < 3; i++) {
		if (!isdigit((unsigned char)*v))
			return false;
		char *end;
		out[i] = strtol(v, &end, 10);
		v = end;
		if (i < 2) {
			if (*v != '.')
				return false;
			v++;
		}
	}
	return *v == 0;
}

bool version_ok(const char *v)
{
	long p[3];
	return v && version_parts(v, p);
}

int version_cmp(const char *a, const char *b)
{
	long x[3] = { 0 }, y[3] = { 0 };
	version_parts(a ? a : "", x);
	version_parts(b ? b : "", y);
	for (int i = 0; i < 3; i++)
		if (x[i] != y[i])
			return x[i] < y[i] ? -1 : 1;
	return 0;
}

bool id_ok(const char *id)
{
	if (!id || !*id || strlen(id) >= IDN)
		return false;
	for (const char *p = id; *p; p++)
		if (!(islower((unsigned char)*p) || isdigit((unsigned char)*p) || *p == '-' || *p == '_'))
			return false;
	return true;
}

void stamp(char *out, size_t n, bool for_file)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_s(&tm, &t);
	strftime(out, n, for_file ? "%Y-%m-%d %H%M%S" : "%Y-%m-%d %H:%M:%S", &tm);
}

/* JSON text, with the UTF-8 BOM a Windows editor may put first. */
cJSON *json_parse(const void *text)
{
	const char *t = text;
	if (!t)
		return NULL;
	if ((unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF)
		t += 3;
	return cJSON_Parse(t);
}

const char *human_size(int64_t bytes, char *buf, size_t n)
{
	if (bytes < 1024)
		snprintf(buf, n, "%lld bytes", (long long)bytes);
	else if (bytes < 1024 * 1024)
		snprintf(buf, n, "%.0f KB", bytes / 1024.0);
	else if (bytes < 1024LL * 1024 * 1024)
		snprintf(buf, n, "%.1f MB", bytes / (1024.0 * 1024));
	else
		snprintf(buf, n, "%.2f GB", bytes / (1024.0 * 1024 * 1024));
	return buf;
}

const char *url_host(const char *url, char *buf, size_t n)
{
	const char *s = starts_with(url, "https://") ? url + 8 : starts_with(url, "http://") ? url + 7 : NULL;
	if (!s) {
		scopy(buf, n, "a file on disk");
		return buf;
	}
	size_t len = strcspn(s, "/?#");
	if (len >= n)
		len = n - 1;
	memcpy(buf, s, len);
	buf[len] = 0;
	return buf;
}

void strs_add(struct strs *s, const char *str)
{
	if (s->n == s->cap) {
		s->cap = s->cap ? s->cap * 2 : 16;
		s->v = xrealloc(s->v, sizeof(char *) * s->cap);
	}
	s->v[s->n++] = xstrdup(str);
}

bool strs_has(const struct strs *s, const char *str)
{
	for (int i = 0; i < s->n; i++)
		if (!strcmp(s->v[i], str))
			return true;
	return false;
}

void strs_free(struct strs *s)
{
	for (int i = 0; i < s->n; i++)
		free(s->v[i]);
	free(s->v);
	s->v = NULL;
	s->n = s->cap = 0;
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

void strs_sort(struct strs *s)
{
	if (s->n > 1)
		qsort(s->v, s->n, sizeof(char *), cmp_str);
}

/* ---- the lock ---- */

static CRITICAL_SECTION cs;
static bool cs_ready;

void lock(void)
{
	if (!cs_ready) {
		InitializeCriticalSection(&cs);
		cs_ready = true;
	}
	EnterCriticalSection(&cs);
}

void unlock(void)
{
	LeaveCriticalSection(&cs);
}

/* ---- the log and the report ---- */

static FILE *log_file;
static char *report;
static size_t report_len, report_cap;
static char error_text[1200];

void log_open(const char *game_dir)
{
	log_close();
	char path[PATHN];
	mgr_path(path, sizeof path, game_dir, "rq-manager.log");
	fs_mkdirs_for(path);
	wchar_t *w = wide(path);
	log_file = _wfopen(w, L"ab");
	free(w);
}

void log_close(void)
{
	if (log_file)
		fclose(log_file);
	log_file = NULL;
}

static void report_add(const char *line)
{
	size_t n = strlen(line);
	if (report_len + n + 2 > report_cap) {
		report_cap = (report_len + n + 2) * 2;
		report = xrealloc(report, report_cap);
	}
	memcpy(report + report_len, line, n);
	report_len += n;
	report[report_len++] = '\n';
	report[report_len] = 0;
}

static void vsay(bool error, const char *fmt, va_list ap)
{
	char line[2048];
	vsnprintf(line, sizeof line, fmt, ap);
	lock();
	if (error)
		scopy(error_text, sizeof error_text, line);
	report_add(line);
	if (log_file) {
		char t[32];
		stamp(t, sizeof t, false);
		fprintf(log_file, "%s %s%s\r\n", t, error ? "error: " : "", line);
		fflush(log_file);
	}
	unlock();
	if (g_cli) {
		FILE *f = error || g_json_out ? stderr : stdout;
		fprintf(f, "%s\n", line);
		fflush(f);
	}
}

void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsay(false, fmt, ap);
	va_end(ap);
}

void say_error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsay(true, fmt, ap);
	va_end(ap);
}

const char *last_error(void)
{
	return error_text;
}

void log_note(const char *fmt, ...)
{
	char line[2048];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	lock();
	if (log_file) {
		char t[32];
		stamp(t, sizeof t, false);
		fprintf(log_file, "%s %s\r\n", t, line);
		fflush(log_file);
	}
	unlock();
}

void report_clear(void)
{
	lock();
	report_len = 0;
	if (report)
		report[0] = 0;
	error_text[0] = 0;
	unlock();
}

char *report_text(void)
{
	lock();
	char *copy = xstrdup(report ? report : "");
	unlock();
	return copy;
}
