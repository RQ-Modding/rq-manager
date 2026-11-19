/* Files and folders by UTF-8 paths, through Windows' wide calls, so a game under
 * C:\Users\José\... works. A path longer than Windows' old limit gets the \\?\ prefix. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "manager.h"

wchar_t *wide(const char *s)
{
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	wchar_t *w = xmalloc((n > 0 ? n : 1) * sizeof(wchar_t));
	if (n <= 0 || !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n))
		w[0] = 0;
	return w;
}

char *narrow(const wchar_t *w)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	char *s = xmalloc(n > 0 ? n : 1);
	if (n <= 0 || !WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL))
		s[0] = 0;
	return s;
}

/* The wide path, with \\?\ when it is absolute and long. */
static wchar_t *wpath(const char *p)
{
	wchar_t *w = wide(p);
	for (wchar_t *c = w; *c; c++)
		if (*c == L'/')
			*c = L'\\';
	size_t n = wcslen(w);
	if (n > 240 && n > 2 && w[1] == L':' && w[2] == L'\\') {
		wchar_t *l = xmalloc((n + 5) * sizeof(wchar_t));
		wcscpy(l, L"\\\\?\\");
		wcscat(l, w);
		free(w);
		return l;
	}
	return w;
}

static DWORD attrs(const char *p)
{
	wchar_t *w = wpath(p);
	DWORD a = GetFileAttributesW(w);
	free(w);
	return a;
}

bool fs_exists(const char *p)
{
	return attrs(p) != INVALID_FILE_ATTRIBUTES;
}

bool fs_is_dir(const char *p)
{
	DWORD a = attrs(p);
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool fs_is_file(const char *p)
{
	DWORD a = attrs(p);
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

int64_t fs_size(const char *p)
{
	wchar_t *w = wpath(p);
	WIN32_FILE_ATTRIBUTE_DATA d;
	BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &d);
	free(w);
	if (!ok)
		return -1;
	return ((int64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

uint8_t *fs_read(const char *p, size_t *size)
{
	wchar_t *w = wpath(p);
	HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
	                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	free(w);
	if (h == INVALID_HANDLE_VALUE)
		return NULL;
	LARGE_INTEGER li;
	if (!GetFileSizeEx(h, &li) || li.QuadPart > (int64_t)1 << 31) {
		CloseHandle(h);
		return NULL;
	}
	size_t n = (size_t)li.QuadPart;
	uint8_t *buf = xmalloc(n + 1);
	size_t got = 0;
	while (got < n) {
		DWORD r = 0;
		if (!ReadFile(h, buf + got, (DWORD)(n - got > (1u << 30) ? (1u << 30) : n - got), &r, NULL) || !r)
			break;
		got += r;
	}
	CloseHandle(h);
	if (got != n) {
		free(buf);
		return NULL;
	}
	buf[n] = 0;
	if (size)
		*size = n;
	return buf;
}

/* Some programs (an antivirus reading a new file) hold a file for a moment: try again a few times. */
static bool retry(BOOL (*fn)(const wchar_t *, const wchar_t *, void *), const wchar_t *a, const wchar_t *b, void *ud)
{
	for (int i = 0; i < 20; i++) {
		if (fn(a, b, ud))
			return true;
		DWORD e = GetLastError();
		if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION)
			return false;
		Sleep(100);
	}
	return false;
}

static BOOL do_move(const wchar_t *a, const wchar_t *b, void *ud)
{
	(void)ud;
	return MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

static BOOL do_copy(const wchar_t *a, const wchar_t *b, void *ud)
{
	(void)ud;
	return CopyFileW(a, b, FALSE);
}

bool fs_write(const char *p, const void *data, size_t n)
{
	if (!fs_mkdirs_for(p))
		return false;
	char tmp[PATHN + 8];
	snprintf(tmp, sizeof tmp, "%s.tmp", p);
	wchar_t *wt = wpath(tmp);
	HANDLE h = CreateFileW(wt, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (h == INVALID_HANDLE_VALUE) {
		free(wt);
		return false;
	}
	size_t put = 0;
	bool ok = true;
	while (put < n) {
		DWORD w = 0;
		DWORD chunk = (DWORD)(n - put > (1u << 30) ? (1u << 30) : n - put);
		if (!WriteFile(h, (const uint8_t *)data + put, chunk, &w, NULL) || !w) {
			ok = false;
			break;
		}
		put += w;
	}
	if (!FlushFileBuffers(h))
		ok = false;
	CloseHandle(h);
	wchar_t *wp = wpath(p);
	if (ok)
		ok = retry(do_move, wt, wp, NULL);
	if (!ok)
		DeleteFileW(wt);
	free(wt);
	free(wp);
	return ok;
}

bool fs_mkdirs(const char *dir)
{
	char buf[PATHN * 2];
	scopy(buf, sizeof buf, dir);
	for (char *c = buf; *c; c++)
		if (*c == '/')
			*c = '\\';
	size_t n = strlen(buf);
	while (n > 3 && buf[n - 1] == '\\')
		buf[--n] = 0;
	if (fs_is_dir(buf))
		return true;
	/* Each folder from the drive down. */
	for (char *c = buf + 3; ; c++) {
		if (*c == '\\' || *c == 0) {
			char save = *c;
			*c = 0;
			if (!fs_is_dir(buf)) {
				wchar_t *w = wpath(buf);
				BOOL ok = CreateDirectoryW(w, NULL);
				DWORD e = GetLastError();
				free(w);
				if (!ok && e != ERROR_ALREADY_EXISTS)
					return false;
			}
			*c = save;
			if (!save)
				break;
		}
	}
	return fs_is_dir(buf);
}

bool fs_mkdirs_for(const char *file)
{
	char dir[PATHN * 2];
	scopy(dir, sizeof dir, file);
	char *a = strrchr(dir, '\\'), *b = strrchr(dir, '/');
	char *s = a > b ? a : b;
	if (!s)
		return true;
	*s = 0;
	return fs_mkdirs(dir);
}

bool fs_remove_file(const char *p)
{
	wchar_t *w = wpath(p);
	SetFileAttributesW(w, FILE_ATTRIBUTE_NORMAL);
	bool ok = false;
	for (int i = 0; i < 20 && !ok; i++) {
		ok = DeleteFileW(w) || GetLastError() == ERROR_FILE_NOT_FOUND;
		if (!ok)
			Sleep(100);
	}
	free(w);
	return ok;
}

void fs_list(const char *dir, void (*fn)(const char *name, bool is_dir, void *ud), void *ud)
{
	char pattern[PATHN * 2];
	join(pattern, sizeof pattern, dir, "*");
	wchar_t *w = wpath(pattern);
	WIN32_FIND_DATAW fd;
	HANDLE h = FindFirstFileW(w, &fd);
	free(w);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
			continue;
		char *name = narrow(fd.cFileName);
		/* A junction or link is never followed: it counts as a file, so a tree's removal or copy stops there. */
		bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
		fn(name, is_dir, ud);
		free(name);
	} while (FindNextFileW(h, &fd));
	FindClose(h);
}

struct walk {
	const char *root;
	char rel[PATHN];
	struct strs *out;
};

static void walk_one(const char *name, bool is_dir, void *ud)
{
	struct walk *w = ud;
	char rel[PATHN];
	if (w->rel[0])
		snprintf(rel, sizeof rel, "%s/%s", w->rel, name);
	else
		scopy(rel, sizeof rel, name);
	if (is_dir) {
		struct walk sub = { w->root, "", w->out };
		scopy(sub.rel, sizeof sub.rel, rel);
		char dir[PATHN * 2];
		join(dir, sizeof dir, w->root, rel);
		fs_list(dir, walk_one, &sub);
	} else {
		strs_add(w->out, rel);
	}
}

void fs_walk(const char *dir, struct strs *files)
{
	struct walk w = { dir, "", files };
	fs_list(dir, walk_one, &w);
}

struct tree_rm {
	const char *dir;
	bool ok;
};

static void rm_one(const char *name, bool is_dir, void *ud)
{
	struct tree_rm *t = ud;
	char p[PATHN * 2];
	join(p, sizeof p, t->dir, name);
	if (is_dir) {
		if (!fs_remove_tree(p))
			t->ok = false;
	} else if (!fs_remove_file(p)) {
		/* A junction to a folder is removed as a folder, without going into it. */
		wchar_t *w = wpath(p);
		if (!RemoveDirectoryW(w))
			t->ok = false;
		free(w);
	}
}

bool fs_remove_tree(const char *p)
{
	DWORD a = attrs(p);
	if (a == INVALID_FILE_ATTRIBUTES)
		return true;
	if (!(a & FILE_ATTRIBUTE_DIRECTORY))
		return fs_remove_file(p);
	if (!(a & FILE_ATTRIBUTE_REPARSE_POINT)) {
		struct tree_rm t = { p, true };
		fs_list(p, rm_one, &t);
	}
	wchar_t *w = wpath(p);
	SetFileAttributesW(w, FILE_ATTRIBUTE_NORMAL);
	bool ok = false;
	for (int i = 0; i < 20 && !ok; i++) {
		ok = RemoveDirectoryW(w) || GetLastError() == ERROR_FILE_NOT_FOUND;
		if (!ok)
			Sleep(100);
	}
	free(w);
	return ok;
}

bool fs_move(const char *from, const char *to)
{
	if (!fs_mkdirs_for(to))
		return false;
	wchar_t *a = wpath(from), *b = wpath(to);
	bool ok = retry(do_move, a, b, NULL);
	free(a);
	free(b);
	return ok;
}

bool fs_copy_file(const char *from, const char *to)
{
	if (!fs_mkdirs_for(to))
		return false;
	wchar_t *a = wpath(from), *b = wpath(to);
	bool ok = retry(do_copy, a, b, NULL);
	free(a);
	free(b);
	return ok;
}

bool fs_copy_tree(const char *from, const char *to)
{
	struct strs files = { 0 };
	fs_walk(from, &files);
	bool ok = fs_mkdirs(to);
	for (int i = 0; ok && i < files.n; i++) {
		char a[PATHN * 2], b[PATHN * 2];
		join(a, sizeof a, from, files.v[i]);
		join(b, sizeof b, to, files.v[i]);
		ok = fs_copy_file(a, b);
	}
	strs_free(&files);
	return ok;
}

static void count_one(const char *name, bool is_dir, void *ud)
{
	(void)name;
	(void)is_dir;
	(*(int *)ud)++;
}

bool fs_dir_empty(const char *dir)
{
	int n = 0;
	fs_list(dir, count_one, &n);
	return n == 0;
}

int64_t fs_tree_size(const char *dir)
{
	struct strs files = { 0 };
	fs_walk(dir, &files);
	int64_t total = 0;
	for (int i = 0; i < files.n; i++) {
		char p[PATHN * 2];
		join(p, sizeof p, dir, files.v[i]);
		int64_t s = fs_size(p);
		if (s > 0)
			total += s;
	}
	strs_free(&files);
	return total;
}

/* ---- SHA-256, by Windows' own BCrypt ---- */

struct sha {
	BCRYPT_ALG_HANDLE alg;
	BCRYPT_HASH_HANDLE h;
};

static bool sha_begin(struct sha *s)
{
	s->alg = NULL;
	s->h = NULL;
	if (BCryptOpenAlgorithmProvider(&s->alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0)
		return false;
	if (BCryptCreateHash(s->alg, &s->h, NULL, 0, NULL, 0, 0) != 0) {
		BCryptCloseAlgorithmProvider(s->alg, 0);
		return false;
	}
	return true;
}

static bool sha_end(struct sha *s, char out[65])
{
	uint8_t d[32];
	bool ok = BCryptFinishHash(s->h, d, sizeof d, 0) == 0;
	BCryptDestroyHash(s->h);
	BCryptCloseAlgorithmProvider(s->alg, 0);
	for (int i = 0; i < 32; i++)
		sprintf(out + i * 2, "%02x", d[i]);
	out[64] = 0;
	return ok;
}

bool sha256_hex(const void *data, size_t n, char out[65])
{
	struct sha s;
	if (!sha_begin(&s))
		return false;
	const uint8_t *p = data;
	while (n) {
		ULONG chunk = (ULONG)(n > (1u << 30) ? (1u << 30) : n);
		BCryptHashData(s.h, (PUCHAR)p, chunk, 0);
		p += chunk;
		n -= chunk;
	}
	return sha_end(&s, out);
}

bool sha256_file(const char *p, char out[65])
{
	wchar_t *w = wpath(p);
	HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
	free(w);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	struct sha s;
	if (!sha_begin(&s)) {
		CloseHandle(h);
		return false;
	}
	uint8_t *buf = xmalloc(1 << 20);
	DWORD r;
	bool ok = true;
	while ((ok = ReadFile(h, buf, 1 << 20, &r, NULL)) && r)
		BCryptHashData(s.h, buf, r, 0);
	free(buf);
	CloseHandle(h);
	return sha_end(&s, out) && ok;
}
