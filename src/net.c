/* Downloads over HTTPS through Windows' own WinHTTP (the system's proxy settings, its certificates).
 * GitHub's release links redirect to GitHub's storage; WinHTTP follows them, never from https to
 * http. A test catalog given on the command line may name files on disk (file: or a path). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "manager.h"

bool g_allow_local;
static wchar_t agent[64] = L"RQ-Manager/" MANAGER_VERSION_W;

void net_set_agent(const char *a)
{
	wchar_t *w = wide(a);
	wcsncpy(agent, w, 63);
	agent[63] = 0;
	free(w);
}

static bool is_local(const char *url)
{
	return starts_with(url, "file:") || (url[0] && url[1] == ':') || starts_with(url, "\\\\") || url[0] == '.';
}

static const char *local_path(const char *url)
{
	if (starts_with(url, "file:///"))
		return url + 8;
	if (starts_with(url, "file:"))
		return url + 5;
	return url;
}

bool url_allowed(const char *url, bool catalog_itself)
{
	if (is_local(url))
		return g_allow_local;
	if (!starts_with(url, "https://"))
		return false;
	if (g_allow_local || catalog_itself)
		return true;
	/* The site's catalog points only at GitHub's release files. */
	return starts_with(url, "https://github.com/");
}

static bool get_local(const char *url, uint8_t **out, size_t *out_n, const char *to, struct progress *p)
{
	char path[PATHN];
	scopy(path, sizeof path, local_path(url));
	for (char *c = path; *c; c++)
		if (*c == '/')
			*c = '\\';
	int64_t size = fs_size(path);
	if (size < 0) {
		say_error("Not found: %s", path);
		return false;
	}
	if (p)
		p->total = size;
	bool ok;
	if (to) {
		ok = fs_copy_file(path, to);
	} else {
		*out = fs_read(path, out_n);
		ok = *out != NULL;
	}
	if (p)
		p->got = ok ? size : 0;
	if (!ok)
		say_error("Could not read %s", path);
	return ok;
}

static void win_error(const char *what, const char *url)
{
	DWORD e = GetLastError();
	const char *why = "";
	switch (e) {
	case ERROR_WINHTTP_NAME_NOT_RESOLVED: why = " (no network, or the name is unknown)"; break;
	case ERROR_WINHTTP_CANNOT_CONNECT: why = " (could not connect)"; break;
	case ERROR_WINHTTP_TIMEOUT: why = " (no answer in time)"; break;
	case ERROR_WINHTTP_SECURE_FAILURE: why = " (the secure connection failed)"; break;
	case ERROR_WINHTTP_OPERATION_CANCELLED: why = " (stopped)"; break;
	}
	say_error("%s %s: error %lu%s", what, url, (unsigned long)e, why);
}

bool net_get(const char *url, uint8_t **out, size_t *out_n, const char *to, struct progress *p)
{
	if (out)
		*out = NULL;
	if (p) {
		p->got = 0;
		p->total = 0;
	}
	if (is_local(url))
		return get_local(url, out, out_n, to, p);
	if (!starts_with(url, "https://")) {
		say_error("Not an https address: %s", url);
		return false;
	}

	wchar_t *wurl = wide(url);
	URL_COMPONENTS uc = { .dwStructSize = sizeof uc };
	wchar_t host[256], path[2048];
	uc.lpszHostName = host;
	uc.dwHostNameLength = 256;
	uc.lpszUrlPath = path;
	uc.dwUrlPathLength = 2048;
	uc.dwSchemeLength = (DWORD)-1;
	uc.dwExtraInfoLength = (DWORD)-1;
	if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) {
		free(wurl);
		say_error("Not an address: %s", url);
		return false;
	}
	/* The query, if any, stays on the path. */
	if (uc.lpszExtraInfo && uc.dwExtraInfoLength)
		wcsncat(path, uc.lpszExtraInfo, 2047 - wcslen(path));
	free(wurl);

	HINTERNET s = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!s)
		s = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!s) {
		win_error("Could not start a download of", url);
		return false;
	}
	WinHttpSetTimeouts(s, 15000, 15000, 30000, 30000);
	DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
	protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
	if (!WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols)) {
		protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
		WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols);
	}

	bool ok = false;
	HINTERNET c = NULL, r = NULL;
	HANDLE file = INVALID_HANDLE_VALUE;
	uint8_t *buf = NULL;
	size_t len = 0, cap = 0;

	c = WinHttpConnect(s, host, uc.nPort, 0);
	if (!c) {
		win_error("Could not connect to", url);
		goto done;
	}
	r = WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
	if (!r) {
		win_error("Could not ask for", url);
		goto done;
	}
	if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
	    !WinHttpReceiveResponse(r, NULL)) {
		win_error("Could not download", url);
		goto done;
	}
	DWORD status = 0, sz = sizeof status;
	WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
	if (status != 200) {
		say_error("Could not download %s: the server answered %lu", url, (unsigned long)status);
		goto done;
	}
	wchar_t lenbuf[32];
	sz = sizeof lenbuf;
	if (p && WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenbuf, &sz, WINHTTP_NO_HEADER_INDEX))
		p->total = _wtoi64(lenbuf);

	if (to) {
		if (!fs_mkdirs_for(to))
			goto done;
		wchar_t *wt = wide(to);
		file = CreateFileW(wt, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		free(wt);
		if (file == INVALID_HANDLE_VALUE) {
			say_error("Could not write %s", to);
			goto done;
		}
	}
	uint8_t chunk[64 * 1024];
	for (;;) {
		if (p && p->cancel) {
			say_error("Stopped.");
			goto done;
		}
		DWORD got = 0;
		if (!WinHttpReadData(r, chunk, sizeof chunk, &got)) {
			win_error("The download stopped:", url);
			goto done;
		}
		if (!got)
			break;
		if (to) {
			DWORD w = 0;
			if (!WriteFile(file, chunk, got, &w, NULL) || w != got) {
				say_error("Could not write %s (is the disk full?)", to);
				goto done;
			}
		} else {
			if (len + got > cap) {
				cap = (len + got) * 2;
				buf = xrealloc(buf, cap + 1);
			}
			memcpy(buf + len, chunk, got);
			len += got;
		}
		if (p)
			p->got += got;
	}
	ok = true;
done:
	if (file != INVALID_HANDLE_VALUE) {
		CloseHandle(file);
		if (!ok)
			fs_remove_file(to);
	}
	if (r)
		WinHttpCloseHandle(r);
	if (c)
		WinHttpCloseHandle(c);
	WinHttpCloseHandle(s);
	if (ok && out) {
		if (!buf)
			buf = xmalloc(1);
		buf[len] = 0;
		*out = buf;
		if (out_n)
			*out_n = len;
	} else {
		free(buf);
	}
	return ok;
}
