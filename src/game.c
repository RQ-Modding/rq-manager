/* The game folder: is it Rance Quest Magnum's, can the Manager write there, does a program of it
 * run; what RQ MOD and the mods are there (in mods, and turned off in rq-manager\off); and the
 * Manager's own record of what it installed, rq-manager\state.json. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "manager.h"

void mgr_path(char *out, size_t n, const char *game, const char *rel)
{
	char tmp[PATHN];
	join(tmp, sizeof tmp, game, "rq-manager");
	if (rel && rel[0])
		join(out, n, tmp, rel);
	else
		scopy(out, n, tmp);
}

bool safe_name(const char *s)
{
	if (!s || !s[0] || s[0] == '.' || strlen(s) >= 200)
		return false;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		      c == '.' || c == ' ' || c >= 0x80))
			return false;
	}
	return true;
}

/* ---- state.json ---- */

cJSON *state_load(const char *game)
{
	char path[PATHN];
	mgr_path(path, sizeof path, game, "state.json");
	uint8_t *text = fs_read(path, NULL);
	cJSON *st = text ? json_parse(text) : NULL;
	free(text);
	if (!cJSON_IsObject(st)) {
		cJSON_Delete(st);
		st = cJSON_CreateObject();
	}
	if (!cJSON_GetObjectItemCaseSensitive(st, "format"))
		cJSON_AddNumberToObject(st, "format", STATE_FORMAT);
	if (!cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(st, "mods"))) {
		cJSON_DeleteItemFromObjectCaseSensitive(st, "mods");
		cJSON_AddObjectToObject(st, "mods");
	}
	return st;
}

bool state_save(const char *game, cJSON *st)
{
	char path[PATHN];
	mgr_path(path, sizeof path, game, "state.json");
	char *text = cJSON_Print(st);
	bool ok = text && fs_write(path, text, strlen(text));
	free(text);
	return ok;
}

cJSON *state_mod(cJSON *st, const char *id)
{
	cJSON *mods = cJSON_GetObjectItemCaseSensitive(st, "mods");
	cJSON *m = cJSON_GetObjectItemCaseSensitive(mods, id);
	return cJSON_IsObject(m) ? m : NULL;
}

/* ---- the folder ---- */

bool game_dir_check(const char *dir, char *why, size_t n)
{
	char a[PATHN], b[PATHN];
	if (!fs_is_dir(dir)) {
		snprintf(why, n, "The folder %s does not exist.", dir);
		return false;
	}
	join(a, sizeof a, dir, "RanceQuest.ain");
	join(b, sizeof b, dir, "AliceStart.ini");
	if (!fs_is_file(a) || !fs_is_file(b)) {
		snprintf(why, n, "%s is not Rance Quest Magnum's folder: it has no RanceQuest.ain and AliceStart.ini. "
		         "Pick the folder that holds RanceQuest.exe.", dir);
		return false;
	}
	why[0] = 0;
	return true;
}

static bool writable(const char *dir)
{
	char p[PATHN];
	join(p, sizeof p, dir, "rq-manager-write-test.tmp");
	wchar_t *w = wide(p);
	HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
	free(w);
	if (h == INVALID_HANDLE_VALUE)
		return false;
	DWORD put = 0;
	BOOL ok = WriteFile(h, "rq", 2, &put, NULL);
	CloseHandle(h);
	return ok && put == 2;
}

/* ---- one Manager at a time in a folder ---- */

/* rq-manager\busy, held with no sharing by the Manager that changes the folder: a step, or the
 * journal of one that was stopped. Windows deletes it as its handle closes, and closes that as the
 * process ends however it ends, so none is left behind. Another Manager neither runs a step in the
 * folder nor finishes the journal that step is writing, which it would take for a stopped one. */
static struct {
	HANDLE h;
	DWORD thread;
	int depth;
	char dir[PATHN];
} held = { INVALID_HANDLE_VALUE, 0, 0, "" };

enum folder_lock folder_try(const char *game, void **h)
{
	*h = INVALID_HANDLE_VALUE;
	lock();
	bool here = held.h != INVALID_HANDLE_VALUE && !_stricmp(held.dir, game);
	bool mine = here && held.thread == GetCurrentThreadId();
	unlock();
	if (here)
		return mine ? LOCK_MINE : LOCK_OTHER;
	char p[PATHN];
	mgr_path(p, sizeof p, game, "busy");
	wchar_t *w = wide(p);
	HANDLE f = CreateFileW(w, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
	DWORD e = GetLastError();
	free(w);
	if (f != INVALID_HANDLE_VALUE) {
		*h = f;
		return LOCK_TAKEN;
	}
	SetLastError(e);
	return e == ERROR_SHARING_VIOLATION ? LOCK_OTHER : LOCK_FAILED;
}

void folder_release(void *h)
{
	if (h != INVALID_HANDLE_VALUE)
		CloseHandle(h);
}

bool folder_hold(const char *game)
{
	void *h = INVALID_HANDLE_VALUE;
	enum folder_lock l = LOCK_FAILED;
	DWORD e = 0;
	/* Another Manager's scan holds it for a moment, which is waited out; its step is not. */
	for (int i = 0; i < 40; i++) {
		l = folder_try(game, &h);
		if (l == LOCK_TAKEN || l == LOCK_MINE)
			break;
		e = GetLastError();
		Sleep(50);
	}
	lock();
	if (l == LOCK_MINE) {
		held.depth++;
	} else if (l == LOCK_TAKEN) {
		held.h = h;
		held.thread = GetCurrentThreadId();
		held.depth = 1;
		scopy(held.dir, sizeof held.dir, game);
	}
	unlock();
	if (l == LOCK_OTHER)
		say_error("Another RQ Manager is changing this folder: wait for it to finish, then try again.");
	else if (l == LOCK_FAILED)
		say_error("Could not write rq-manager\\busy in this folder: error %lu.", (unsigned long)e);
	return l == LOCK_TAKEN || l == LOCK_MINE;
}

void folder_let_go(void)
{
	lock();
	if (held.h != INVALID_HANDLE_VALUE && held.thread == GetCurrentThreadId() && --held.depth <= 0) {
		CloseHandle(held.h);
		held.h = INVALID_HANDLE_VALUE;
		held.depth = 0;
		held.dir[0] = 0;
	}
	unlock();
}

/* The line rq.version = "x.y.z" of lua\rq.lua. */
bool rqmod_version_from_lua(const char *game, char *out, size_t n)
{
	char p[PATHN];
	join(p, sizeof p, game, "lua\\rq.lua");
	char *text = (char *)fs_read(p, NULL);
	if (!text)
		return false;
	bool ok = false;
	const char *key = "\nrq.version = \"";
	char *at = strstr(text, key);
	if (at) {
		at += strlen(key);
		char *end = strchr(at, '"');
		if (end && end - at < VERN) {
			*end = 0;
			scopy(out, n, at);
			ok = version_ok(out);
		}
	}
	free(text);
	return ok;
}

/* The engine's rule (xsystem4's get_xsystem4_home): XSYSTEM4_HOME, else XDG_DATA_HOME\xsystem4,
 * else HOME\.xsystem4, else the folder it starts in (xsystem4); then the game's name from
 * AliceStart.ini ("Rance Quest"). The saves are in its SaveData, Save Profiles' in Profiles. */
void save_home(const char *game, char *out, size_t n)
{
	char home[PATHN] = "";
	const wchar_t *v;
	if ((v = _wgetenv(L"XSYSTEM4_HOME")) && *v) {
		char *s = narrow(v);
		scopy(home, sizeof home, s);
		free(s);
	} else if ((v = _wgetenv(L"XDG_DATA_HOME")) && *v) {
		char *s = narrow(v);
		join(home, sizeof home, s, "xsystem4");
		free(s);
	} else if ((v = _wgetenv(L"HOME")) && *v) {
		char *s = narrow(v);
		join(home, sizeof home, s, ".xsystem4");
		free(s);
	} else {
		join(home, sizeof home, game, "xsystem4");
	}
	char name[128] = "Rance Quest";
	char ini[PATHN];
	join(ini, sizeof ini, game, "AliceStart.ini");
	char *text = (char *)fs_read(ini, NULL);
	if (text) {
		char *at = strstr(text, "\nGameName");
		if (at) {
			char *q = strchr(at, '"');
			char *e = q ? strchr(q + 1, '"') : NULL;
			char *nl = strchr(at + 1, '\n');
			if (q && e && (!nl || e < nl) && e - q - 1 > 0 && e - q - 1 < (long)sizeof name) {
				memcpy(name, q + 1, e - q - 1);
				name[e - q - 1] = 0;
			}
		}
		free(text);
	}
	join(out, n, home, name);
}

/* ---- the mods ---- */

static int read_id_list(const cJSON *o, const char *key, char out[][IDN])
{
	int n = 0;
	const cJSON *a = cJSON_GetObjectItemCaseSensitive(o, key), *v;
	cJSON_ArrayForEach(v, a) {
		if (n < MAX_LIST && cJSON_IsString(v) && v->valuestring[0] && strlen(v->valuestring) < IDN)
			scopy(out[n++], IDN, v->valuestring);
	}
	return n;
}

static bool read_mod_json(const char *dir, struct inst_mod *m)
{
	char p[PATHN];
	join(p, sizeof p, dir, "mod.json");
	uint8_t *text = fs_read(p, NULL);
	if (!text)
		return false;
	cJSON *o = json_parse(text);
	free(text);
	if (!cJSON_IsObject(o)) {
		cJSON_Delete(o);
		return false;
	}
	const cJSON *id = cJSON_GetObjectItemCaseSensitive(o, "id");
	bool ok = cJSON_IsString(id) && safe_name(id->valuestring) && strlen(id->valuestring) < IDN;
	if (ok) {
		scopy(m->id, sizeof m->id, id->valuestring);
		const cJSON *v;
		v = cJSON_GetObjectItemCaseSensitive(o, "name");
		scopy(m->name, sizeof m->name, cJSON_IsString(v) ? v->valuestring : m->id);
		v = cJSON_GetObjectItemCaseSensitive(o, "version");
		scopy(m->version, sizeof m->version, cJSON_IsString(v) ? v->valuestring : "");
		v = cJSON_GetObjectItemCaseSensitive(o, "loader");
		scopy(m->loader, sizeof m->loader, cJSON_IsString(v) ? v->valuestring : "");
		m->ndeps = read_id_list(o, "dependencies", m->deps);
		m->nconflicts = read_id_list(o, "conflicts", m->conflicts);
	}
	cJSON_Delete(o);
	return ok;
}

struct scan {
	struct game *g;
	const char *base;   /* mods, or rq-manager\off */
	bool off;
};

struct find_inner {
	const char *outer;
	char inner[260];
	int entries;
};

static void inner_one(const char *name, bool is_dir, void *ud)
{
	struct find_inner *f = ud;
	f->entries++;
	if (!is_dir || f->inner[0])
		return;
	char p[PATHN], j[PATHN];
	join(p, sizeof p, f->outer, name);
	join(j, sizeof j, p, "mod.json");
	if (fs_is_file(j))
		scopy(f->inner, sizeof f->inner, name);
}

static void scan_one(const char *name, bool is_dir, void *ud)
{
	struct scan *s = ud;
	struct game *g = s->g;
	if (!is_dir || name[0] == '.' || !safe_name(name) || g->nmods >= MAX_MODS)
		return;
	char dir[PATHN], json[PATHN];
	join(dir, sizeof dir, s->base, name);
	join(json, sizeof json, dir, "mod.json");
	if (!fs_is_file(json)) {
		/* A zip extracted one folder too deep: mods\x\x\mod.json. */
		if (s->off || g->nnested >= (int)(sizeof g->nested / sizeof g->nested[0]))
			return;
		struct find_inner f = { dir, "", 0 };
		fs_list(dir, inner_one, &f);
		if (!f.inner[0])
			return;
		struct nested *n = &g->nested[g->nnested++];
		memset(n, 0, sizeof *n);
		scopy(n->folder, sizeof n->folder, name);
		struct inst_mod tmp = { 0 };
		char inner[PATHN];
		join(inner, sizeof inner, dir, f.inner);
		if (read_mod_json(inner, &tmp))
			scopy(n->id, sizeof n->id, tmp.id);
		/* Only the inner folder, and its name the folder's or the mod's id. */
		n->fixable = f.entries == 1 && (!strcmp(f.inner, name) || !strcmp(f.inner, n->id) || !strcmp(name, n->id));
		return;
	}
	struct inst_mod *m = &g->mods[g->nmods];
	memset(m, 0, sizeof *m);
	if (!read_mod_json(dir, m))
		return;
	scopy(m->folder, sizeof m->folder, name);
	m->off = s->off;
	g->nmods++;
}

static void backup_one(const char *name, bool is_dir, void *ud)
{
	struct game *g = ud;
	if (is_dir || !ends_with(name, ".json") || g->nbackups >= MAX_MODS)
		return;
	char p[PATHN], bdir[PATHN];
	mgr_path(bdir, sizeof bdir, g->dir, "backup");
	join(p, sizeof p, bdir, name);
	uint8_t *t = fs_read(p, NULL);
	if (!t)
		return;
	cJSON *b = json_parse(t);
	free(t);
	cJSON *id = cJSON_GetObjectItemCaseSensitive(b, "id"), *v = cJSON_GetObjectItemCaseSensitive(b, "version"),
	      *nm = cJSON_GetObjectItemCaseSensitive(b, "name");
	if (cJSON_IsString(id) && cJSON_IsString(v) && safe_name(id->valuestring) && strlen(id->valuestring) < IDN) {
		struct backup *k = &g->backups[g->nbackups++];
		scopy(k->id, sizeof k->id, id->valuestring);
		scopy(k->version, sizeof k->version, v->valuestring);
		scopy(k->name, sizeof k->name, cJSON_IsString(nm) ? nm->valuestring : k->id);
	}
	cJSON_Delete(b);
}

const struct inst_mod *game_mod(const struct game *g, const char *id)
{
	/* The one that is on first: two folders with one id are both listed. */
	const struct inst_mod *off = NULL;
	for (int i = 0; i < g->nmods; i++)
		if (!strcmp(g->mods[i].id, id)) {
			if (!g->mods[i].off)
				return &g->mods[i];
			if (!off)
				off = &g->mods[i];
		}
	return off;
}

void game_scan(struct game *g, const char *dir_in)
{
	/* dir_in may be g->dir itself (a scan again after a step): copied before g is cleared. */
	char dir[PATHN];
	scopy(dir, sizeof dir, dir_in);
	memset(g, 0, sizeof *g);
	wchar_t *w = wide(dir), full[PATHN];
	DWORD n = GetFullPathNameW(w, PATHN, full, NULL);
	free(w);
	if (n && n < PATHN) {
		char *s = narrow(full);
		scopy(g->dir, sizeof g->dir, s);
		free(s);
	} else {
		scopy(g->dir, sizeof g->dir, dir);
	}
	size_t len = strlen(g->dir);
	while (len > 3 && (g->dir[len - 1] == '\\' || g->dir[len - 1] == '/'))
		g->dir[--len] = 0;

	g->ok = game_dir_check(g->dir, g->why, sizeof g->why);
	if (!g->ok)
		return;
	g->writable = writable(g->dir);
	win_running_in(g->dir, g->running, sizeof g->running);
	save_home(g->dir, g->save_home, sizeof g->save_home);

	char pending[PATHN];
	mgr_path(pending, sizeof pending, g->dir, "pending.json");
	if (g->writable && !g->running[0]) {
		/* Another Manager's step: the journal it is writing is not a stopped one to finish. */
		void *h;
		g->busy = folder_try(g->dir, &h) == LOCK_OTHER;
		if (!g->busy && fs_is_file(pending)) {
			log_open(g->dir);
			char what[200] = "";
			if (finish_interrupted(g->dir, what, sizeof what)) {
				snprintf(g->interrupted, sizeof g->interrupted, "A step that was stopped halfway was finished: %s.", what[0] ? what : "?");
			} else {
				g->stuck = true;
				snprintf(g->interrupted, sizeof g->interrupted, "A step that was stopped halfway (%s) could not be finished: %s "
				         "Nothing else runs until it is: start the Manager again, or delete rq-manager\\pending.json if that "
				         "step is not needed any more.", what[0] ? what : "?", last_error());
			}
		}
		folder_release(h);
	}

	cJSON *st = state_load(g->dir);
	char exe[PATHN], lua[PATHN];
	join(exe, sizeof exe, g->dir, "xsystem4\\xsystem4.exe");
	join(lua, sizeof lua, g->dir, "lua\\rq.lua");
	cJSON *eng = cJSON_GetObjectItemCaseSensitive(st, "engine");
	if (fs_is_file(exe) && fs_is_file(lua)) {
		g->rqmod = true;
		if (!rqmod_version_from_lua(g->dir, g->rqmod_version, sizeof g->rqmod_version)) {
			cJSON *v = cJSON_GetObjectItemCaseSensitive(eng, "version");
			scopy(g->rqmod_version, sizeof g->rqmod_version, cJSON_IsString(v) ? v->valuestring : "?");
		}
		g->rqmod_managed = cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(eng, "files"));
	}
	char bj[PATHN];
	mgr_path(bj, sizeof bj, g->dir, "backup\\engine\\backup.json");
	uint8_t *text = fs_read(bj, NULL);
	if (text) {
		cJSON *b = json_parse(text);
		cJSON *v = cJSON_GetObjectItemCaseSensitive(b, "version");
		if (cJSON_IsString(v) && version_ok(v->valuestring)) {
			g->engine_backup = true;
			scopy(g->engine_backup_version, sizeof g->engine_backup_version, v->valuestring);
		}
		cJSON_Delete(b);
		free(text);
	}

	char mods[PATHN], off[PATHN];
	join(mods, sizeof mods, g->dir, "mods");
	mgr_path(off, sizeof off, g->dir, "off");
	struct scan s1 = { g, mods, false }, s2 = { g, off, true };
	fs_list(mods, scan_one, &s1);
	fs_list(off, scan_one, &s2);
	for (int i = 0; i < g->nmods; i++) {
		struct inst_mod *m = &g->mods[i];
		for (int j = 0; j < g->nmods; j++)
			if (j != i && !strcmp(g->mods[j].id, m->id) && !g->mods[j].off && !m->off)
				m->dup = true;
		cJSON *sm = state_mod(st, m->id);
		if (sm) {
			cJSON *f = cJSON_GetObjectItemCaseSensitive(sm, "folder");
			if (cJSON_IsString(f) && !strcmp(f->valuestring, m->folder)) {
				m->known = true;
				m->managed = cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(sm, "files"));
			}
		}
	}
	cJSON_Delete(st);
	/* The mods' backups, also of mods that are gone (removed). */
	char bdir[PATHN];
	mgr_path(bdir, sizeof bdir, g->dir, "backup");
	fs_list(bdir, backup_one, g);
}

const struct backup *game_backup(const struct game *g, const char *id)
{
	for (int i = 0; i < g->nbackups; i++)
		if (!strcmp(g->backups[i].id, id))
			return &g->backups[i];
	return NULL;
}
