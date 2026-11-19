/* The shell: the Manager's own settings (%LOCALAPPDATA%\RQ Manager\settings.json: the game folders
 * it was used on, the last one, when the catalog was read), the folder picker, a message box, a
 * console for the command line, opening a folder or a page, starting the game, a desktop shortcut,
 * and the programs of a game folder that run. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>
#include <SDL_syswm.h>

#include "cJSON.h"
#include "manager.h"

extern SDL_Window *g_window;

static cJSON *settings;
static char settings_file[PATHN];

static HWND owner(void)
{
	SDL_SysWMinfo info;
	SDL_VERSION(&info.version);
	if (g_window && SDL_GetWindowWMInfo(g_window, &info))
		return info.info.win.window;
	return NULL;
}

bool win_exe_path(char *out, size_t n)
{
	wchar_t w[PATHN];
	DWORD len = GetModuleFileNameW(NULL, w, PATHN);
	if (!len || len >= PATHN)
		return false;
	char *s = narrow(w);
	scopy(out, n, s);
	free(s);
	return out[0] != 0;
}

bool win_exe_dir(char *out, size_t n)
{
	if (!win_exe_path(out, n))
		return false;
	char *s = strrchr(out, '\\');
	if (s)
		*s = 0;
	return true;
}

bool app_data_path(char *out, size_t n, const char *name)
{
	PWSTR base = NULL;
	if (FAILED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &base)) || !base)
		return false;
	char *b = narrow(base);
	CoTaskMemFree(base);
	char dir[PATHN];
	join(dir, sizeof dir, b, "RQ Manager");
	free(b);
	if (name && name[0])
		join(out, n, dir, name);
	else
		scopy(out, n, dir);
	return true;
}

void win_init(void)
{
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	if (app_data_path(settings_file, sizeof settings_file, "settings.json")) {
		uint8_t *text = fs_read(settings_file, NULL);
		if (text)
			settings = json_parse(text);
		free(text);
	}
	if (!cJSON_IsObject(settings)) {
		cJSON_Delete(settings);
		settings = cJSON_CreateObject();
	}
}

static void settings_save(void)
{
	if (!settings_file[0])
		return;
	char *text = cJSON_Print(settings);
	if (text)
		fs_write(settings_file, text, strlen(text));
	free(text);
}

const char *settings_get(const char *key)
{
	cJSON *v = cJSON_GetObjectItemCaseSensitive(settings, key);
	return cJSON_IsString(v) ? v->valuestring : NULL;
}

void settings_set(const char *key, const char *value)
{
	if (!settings)
		return;
	cJSON_DeleteItemFromObjectCaseSensitive(settings, key);
	cJSON_AddStringToObject(settings, key, value);
	settings_save();
}

void settings_remember_game(const char *dir)
{
	if (!settings)
		return;
	cJSON *games = cJSON_GetObjectItemCaseSensitive(settings, "games");
	if (!cJSON_IsArray(games)) {
		cJSON_DeleteItemFromObjectCaseSensitive(settings, "games");
		games = cJSON_AddArrayToObject(settings, "games");
	}
	int i = 0;
	cJSON *v;
	cJSON_ArrayForEach(v, games) {
		if (cJSON_IsString(v) && !_stricmp(v->valuestring, dir)) {
			cJSON_DeleteItemFromArray(games, i);
			break;
		}
		i++;
	}
	cJSON_InsertItemInArray(games, 0, cJSON_CreateString(dir));
	cJSON_DeleteItemFromObjectCaseSensitive(settings, "last");
	cJSON_AddStringToObject(settings, "last", dir);
	settings_save();
}

void settings_forget_game(const char *dir)
{
	cJSON *games = cJSON_GetObjectItemCaseSensitive(settings, "games");
	int i = 0;
	cJSON *v;
	cJSON_ArrayForEach(v, games) {
		if (cJSON_IsString(v) && !_stricmp(v->valuestring, dir)) {
			cJSON_DeleteItemFromArray(games, i);
			settings_save();
			return;
		}
		i++;
	}
}

int settings_games(char out[][PATHN], int max)
{
	int n = 0;
	cJSON *v, *games = cJSON_GetObjectItemCaseSensitive(settings, "games");
	cJSON_ArrayForEach(v, games) {
		if (n < max && cJSON_IsString(v))
			scopy(out[n++], PATHN, v->valuestring);
	}
	return n;
}

static int CALLBACK folder_cb(HWND hwnd, UINT msg, LPARAM lp, LPARAM data)
{
	(void)lp;
	if (msg == BFFM_INITIALIZED && data)
		SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
	return 0;
}

bool win_pick_folder(const char *title, char *out, size_t n)
{
	wchar_t *wt = wide(title);
	const char *last = settings_get("last");
	wchar_t *wl = last ? wide(last) : NULL;
	BROWSEINFOW bi = { 0 };
	bi.hwndOwner = owner();
	bi.lpszTitle = wt;
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	bi.lpfn = folder_cb;
	bi.lParam = (LPARAM)wl;
	PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
	bool ok = false;
	if (pidl) {
		wchar_t path[PATHN];
		if (SHGetPathFromIDListW(pidl, path)) {
			char *s = narrow(path);
			scopy(out, n, s);
			free(s);
			ok = out[0] != 0;
		}
		CoTaskMemFree(pidl);
	}
	free(wt);
	free(wl);
	return ok;
}

void win_message(const char *title, const char *text)
{
	wchar_t *wt = wide(title), *wx = wide(text);
	MessageBoxW(owner(), wx, wt, MB_OK | MB_ICONINFORMATION);
	free(wt);
	free(wx);
}

void win_attach_console(void)
{
	HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
	if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN)
		return;
	if (AttachConsole(ATTACH_PARENT_PROCESS)) {
		freopen("CONOUT$", "w", stdout);
		freopen("CONOUT$", "w", stderr);
	}
}

/* A folder that exists, or an https page (the catalog's links). */
bool win_open(const char *what)
{
	if (!starts_with(what, "https://") && !fs_is_dir(what))
		return false;
	wchar_t *w = wide(what);
	HINSTANCE r = ShellExecuteW(owner(), L"open", w, NULL, NULL, SW_SHOWNORMAL);
	free(w);
	return (INT_PTR)r > 32;
}

bool win_start(const char *exe, const char *dir, const char *args)
{
	wchar_t *we = wide(exe), *wd = dir ? wide(dir) : NULL, *wa = args ? wide(args) : NULL;
	HINSTANCE r = ShellExecuteW(owner(), L"open", we, wa, wd, SW_SHOWNORMAL);
	free(we);
	free(wd);
	free(wa);
	return (INT_PTR)r > 32;
}

bool win_shortcut(const char *target, const char *dir, const char *name, char *made, size_t n)
{
	PWSTR desk = NULL;
	if (FAILED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &desk)) || !desk)
		return false;
	char *d = narrow(desk);
	CoTaskMemFree(desk);
	char lnk[PATHN], file[300];
	snprintf(file, sizeof file, "%s.lnk", name);
	join(lnk, sizeof lnk, d, file);
	free(d);
	IShellLinkW *sl = NULL;
	bool ok = false;
	if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl))) {
		wchar_t *wt = wide(target), *wd = wide(dir), *wn = wide(name), *wl = wide(lnk);
		IShellLinkW_SetPath(sl, wt);
		IShellLinkW_SetWorkingDirectory(sl, wd);
		IShellLinkW_SetDescription(sl, wn);
		IShellLinkW_SetIconLocation(sl, wt, 0);
		IPersistFile *pf = NULL;
		if (SUCCEEDED(IShellLinkW_QueryInterface(sl, &IID_IPersistFile, (void **)&pf))) {
			ok = SUCCEEDED(IPersistFile_Save(pf, wl, TRUE));
			IPersistFile_Release(pf);
		}
		IShellLinkW_Release(sl);
		free(wt);
		free(wd);
		free(wn);
		free(wl);
	}
	if (ok && made)
		scopy(made, n, lnk);
	return ok;
}

/* xsystem4.exe, rance-browser.exe or rqmod-ctl.exe of this game folder, found by the processes'
 * own paths (the loader's rqmod-running.flag stays behind after a crash). */
bool win_running_in(const char *game, char *what, size_t n)
{
	static const char *const names[] = { "xsystem4.exe", "rance-browser.exe", "rqmod-ctl.exe", "rq-browser.exe" };
	what[0] = 0;
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE)
		return false;
	PROCESSENTRY32W pe = { .dwSize = sizeof pe };
	for (BOOL more = Process32FirstW(snap, &pe); more && !what[0]; more = Process32NextW(snap, &pe)) {
		char *exe = narrow(pe.szExeFile);
		bool watch = false;
		for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
			if (!_stricmp(exe, names[i]))
				watch = true;
		if (watch) {
			HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
			if (h) {
				wchar_t full[PATHN];
				DWORD len = PATHN;
				if (QueryFullProcessImageNameW(h, 0, full, &len)) {
					char *f = narrow(full), want[PATHN];
					join(want, sizeof want, game, "xsystem4");
					join(want, sizeof want, want, exe);
					if (!_stricmp(f, want))
						snprintf(what, n, "%s", exe);
					free(f);
				}
				CloseHandle(h);
			}
		}
		free(exe);
	}
	CloseHandle(snap);
	return what[0] != 0;
}

bool win_relaunch(const char *args)
{
	wchar_t exe[PATHN];
	DWORD len = GetModuleFileNameW(NULL, exe, PATHN);
	if (!len || len >= PATHN)
		return false;
	wchar_t *wa = wide(args ? args : "");
	size_t n = wcslen(exe) + wcslen(wa) + 8;
	wchar_t *cmd = xmalloc(n * sizeof(wchar_t));
	_snwprintf(cmd, n, L"\"%ls\" %ls", exe, wa);
	STARTUPINFOW si = { .cb = sizeof si };
	PROCESS_INFORMATION pi;
	bool ok = CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
	if (ok) {
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
	}
	free(cmd);
	free(wa);
	return ok;
}
