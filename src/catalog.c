/* mods.json, the catalog the docs site publishes (format 1, its schema at
 * https://rq-modding.github.io/rq-modding-docs/schemas/catalog.schema.json): RQ MOD's latest
 * release, RQ Manager's (an optional "manager" entry) and the checked mods. Read from the site and
 * kept in %LOCALAPPDATA%\RQ Manager\mods.json, which is shown when the site does not answer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "manager.h"

bool g_offline;

const char *const all_tags[] = { "characters", "skills", "items", "battle", "dungeons", "quests",
                                 "shops", "interface", "modes", "saves", "fixes", NULL };

static const char *str(const cJSON *o, const char *key)
{
	const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
	return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

static bool hex64(const char *s)
{
	if (strlen(s) != 64)
		return false;
	for (; *s; s++)
		if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f')))
			return false;
	return true;
}

static bool read_download(const cJSON *o, struct download *d, char *why, size_t n)
{
	if (!cJSON_IsObject(o)) {
		snprintf(why, n, "no zip");
		return false;
	}
	scopy(d->name, sizeof d->name, str(o, "name"));
	scopy(d->url, sizeof d->url, str(o, "url"));
	scopy(d->sha256, sizeof d->sha256, str(o, "sha256"));
	const cJSON *size = cJSON_GetObjectItemCaseSensitive(o, "size");
	d->size = cJSON_IsNumber(size) ? (int64_t)size->valuedouble : 0;
	if (!d->name[0] || strchr(d->name, '/') || strchr(d->name, '\\') || strstr(d->name, "..")) {
		snprintf(why, n, "a zip with no name, or a bad one");
		return false;
	}
	if (!url_allowed(d->url, false)) {
		snprintf(why, n, "a zip at an address the Manager does not download from (%s)", d->url);
		return false;
	}
	if (d->size <= 0 || !hex64(d->sha256)) {
		snprintf(why, n, "a zip with no size or SHA-256");
		return false;
	}
	return true;
}

static bool read_release(const cJSON *o, struct release *r, char *why, size_t n)
{
	memset(r, 0, sizeof *r);
	if (!cJSON_IsObject(o))
		return false;
	scopy(r->version, sizeof r->version, str(o, "version"));
	scopy(r->stage, sizeof r->stage, str(o, "stage"));
	scopy(r->tag, sizeof r->tag, str(o, "tag"));
	scopy(r->published, sizeof r->published, str(o, "published"));
	scopy(r->notes, sizeof r->notes, str(o, "notes"));
	if (!version_ok(r->version)) {
		snprintf(why, n, "a release with no version");
		return false;
	}
	if (!read_download(cJSON_GetObjectItemCaseSensitive(o, "zip"), &r->zip, why, n))
		return false;
	r->present = true;
	return true;
}

static int read_ids(const cJSON *o, const char *key, char out[][IDN], int max)
{
	int n = 0;
	const cJSON *a = cJSON_GetObjectItemCaseSensitive(o, key), *v;
	cJSON_ArrayForEach(v, a) {
		if (n < max && cJSON_IsString(v) && id_ok(v->valuestring))
			scopy(out[n++], IDN, v->valuestring);
	}
	return n;
}

static void add_error(struct catalog *c, const char *fmt, const char *a, const char *b)
{
	size_t len = strlen(c->error);
	if (len + 4 >= sizeof c->error)
		return;
	snprintf(c->error + len, sizeof c->error - len, "%s", len ? "; " : "");
	len = strlen(c->error);
	snprintf(c->error + len, sizeof c->error - len, fmt, a, b);
}

bool catalog_parse(struct catalog *c, const char *text)
{
	cJSON *root = json_parse(text);
	if (!cJSON_IsObject(root)) {
		cJSON_Delete(root);
		snprintf(c->error, sizeof c->error, "The catalog is not valid JSON.");
		return false;
	}
	const cJSON *fmt = cJSON_GetObjectItemCaseSensitive(root, "format");
	c->format = cJSON_IsNumber(fmt) ? fmt->valueint : 0;
	scopy(c->generated, sizeof c->generated, str(root, "generated"));
	char why[300];
	/* The Manager's own entry is read even from a catalog of a newer format, so it can update itself. */
	if (!read_release(cJSON_GetObjectItemCaseSensitive(root, "manager"), &c->manager, why, sizeof why))
		c->manager.present = false;
	if (c->format < 1 || c->format > CATALOG_FORMAT) {
		snprintf(c->error, sizeof c->error,
		         "The catalog is of format %d, which this RQ Manager (%s) cannot read: update RQ Manager.",
		         c->format, MANAGER_VERSION);
		cJSON_Delete(root);
		return false;
	}
	if (!read_release(cJSON_GetObjectItemCaseSensitive(root, "engine"), &c->engine, why, sizeof why))
		add_error(c, "RQ MOD's entry: %s%s", why, "");
	const cJSON *mods = cJSON_GetObjectItemCaseSensitive(root, "mods"), *m;
	c->mods = xcalloc(cJSON_GetArraySize(mods) + 1, sizeof *c->mods);
	cJSON_ArrayForEach(m, mods) {
		struct cat_mod *x = &c->mods[c->nmods];
		memset(x, 0, sizeof *x);
		scopy(x->id, sizeof x->id, str(m, "id"));
		scopy(x->name, sizeof x->name, str(m, "name"));
		scopy(x->author, sizeof x->author, str(m, "author"));
		scopy(x->description, sizeof x->description, str(m, "description"));
		scopy(x->version, sizeof x->version, str(m, "version"));
		scopy(x->loader, sizeof x->loader, str(m, "loader"));
		scopy(x->save, sizeof x->save, str(m, "save"));
		scopy(x->license, sizeof x->license, str(m, "license"));
		scopy(x->repo, sizeof x->repo, str(m, "repo"));
		scopy(x->tag, sizeof x->tag, str(m, "tag"));
		scopy(x->published, sizeof x->published, str(m, "published"));
		const cJSON *t, *tags = cJSON_GetObjectItemCaseSensitive(m, "tags");
		cJSON_ArrayForEach(t, tags) {
			if (x->ntags < MAX_TAGS && cJSON_IsString(t))
				scopy(x->tags[x->ntags++], sizeof x->tags[0], t->valuestring);
		}
		x->ndeps = read_ids(m, "dependencies", x->deps, MAX_LIST);
		x->nconflicts = read_ids(m, "conflicts", x->conflicts, MAX_LIST);
		if (!id_ok(x->id) || !version_ok(x->version)) {
			add_error(c, "an entry with a bad id or version (%s)", x->id[0] ? x->id : "?", "");
			continue;
		}
		if (catalog_mod(c, x->id)) {
			add_error(c, "%s is listed twice%s", x->id, "");
			continue;
		}
		if (!read_download(cJSON_GetObjectItemCaseSensitive(m, "zip"), &x->zip, why, sizeof why)) {
			add_error(c, "%s: %s", x->id, why);
			continue;
		}
		if (!x->name[0])
			scopy(x->name, sizeof x->name, x->id);
		c->nmods++;
	}
	cJSON_Delete(root);
	c->loaded = true;
	return true;
}

void catalog_free(struct catalog *c)
{
	free(c->mods);
	memset(c, 0, sizeof *c);
}

const struct cat_mod *catalog_mod(const struct catalog *c, const char *id)
{
	for (int i = 0; i < c->nmods; i++)
		if (!strcmp(c->mods[i].id, id))
			return &c->mods[i];
	return NULL;
}

bool catalog_load(struct catalog *c, const char *source)
{
	catalog_free(c);
	uint8_t *text = NULL;
	size_t n = 0;
	char cache[PATHN] = "";
	bool have_cache = app_data_path(cache, sizeof cache, "mods.json");
	if (source) {
		g_allow_local = true;
		scopy(c->source, sizeof c->source, source);
		if (!net_get(source, &text, &n, NULL, NULL)) {
			snprintf(c->error, sizeof c->error, "Could not read the catalog %s: %s", source, last_error());
			return false;
		}
		bool ok = catalog_parse(c, (const char *)text);
		free(text);
		return ok;
	}
	scopy(c->source, sizeof c->source, CATALOG_URL);
	if (!g_offline && net_get(CATALOG_URL, &text, &n, NULL, NULL)) {
		struct catalog fresh = { 0 };
		scopy(fresh.source, sizeof fresh.source, CATALOG_URL);
		if (catalog_parse(&fresh, (const char *)text) || fresh.manager.present) {
			if (have_cache)
				fs_write(cache, text, n);
			char t[32];
			stamp(t, sizeof t, false);
			settings_set("catalog_read", t);
			free(text);
			*c = fresh;
			return c->loaded;
		}
		free(text);
		catalog_free(&fresh);
	}
	char why[400];
	scopy(why, sizeof why, g_offline ? "--offline" : last_error());
	/* The site did not answer (or was not asked): the last catalog read. */
	if (have_cache && (text = fs_read(cache, &n)) != NULL) {
		bool ok = catalog_parse(c, (const char *)text);
		free(text);
		c->from_cache = true;
		scopy(c->source, sizeof c->source, cache);
		const char *when = settings_get("catalog_read") ? settings_get("catalog_read") : "an earlier day";
		if (ok && g_offline)
			snprintf(c->error, sizeof c->error, "Offline (--offline): the catalog read on %s is shown.", when);
		else if (ok)
			snprintf(c->error, sizeof c->error, "The site did not answer (%s): the catalog read on %s is shown.", why, when);
		return ok;
	}
	if (g_offline)
		snprintf(c->error, sizeof c->error, "Offline (--offline), and no catalog read before to show.");
	else
		snprintf(c->error, sizeof c->error, "Could not read the catalog: %s", why);
	return false;
}

/* ---- rq-manager\updates.json ----
 *
 * RQ MOD never goes on the network: the game reads this file to say in its Config's Mods tab and on
 * its title what has a newer release. It holds every mod of the catalog, installed or not, so the
 * game can answer for any mod it loads; a release's notes as a link. */

static void add_str(cJSON *o, const char *key, const char *value)
{
	cJSON_AddStringToObject(o, key, value ? value : "");
}

bool updates_write(const char *game, const struct catalog *c, char **text)
{
	if (text)
		*text = NULL;
	if (!c->loaded || !game || !game[0])
		return false;
	time_t t = time(NULL);
	struct tm tm;
	gmtime_s(&tm, &t);
	char checked[32];
	strftime(checked, sizeof checked, "%Y-%m-%dT%H:%M:%SZ", &tm);
	cJSON *o = cJSON_CreateObject();
	cJSON_AddNumberToObject(o, "format", UPDATES_FORMAT);
	add_str(o, "checked", checked);
	add_str(o, "catalog", c->generated);
	cJSON_AddBoolToObject(o, "fromCache", c->from_cache);
	cJSON *m = cJSON_AddObjectToObject(o, "manager");
	add_str(m, "version", MANAGER_VERSION);
	add_str(m, "latest", c->manager.present ? c->manager.version : "");
	char exe[PATHN] = "";
	win_exe_path(exe, sizeof exe);
	add_str(m, "exe", exe);
	if (c->engine.present) {
		cJSON *e = cJSON_AddObjectToObject(o, "rqmod");
		add_str(e, "latest", c->engine.version);
		add_str(e, "stage", c->engine.stage);
		add_str(e, "published", c->engine.published);
		add_str(e, "notes", c->engine.notes);
	} else {
		cJSON_AddNullToObject(o, "rqmod");
	}
	cJSON *mods = cJSON_AddObjectToObject(o, "mods");
	for (int i = 0; i < c->nmods; i++) {
		const struct cat_mod *x = &c->mods[i];
		cJSON *e = cJSON_AddObjectToObject(mods, x->id);
		add_str(e, "latest", x->version);
		add_str(e, "loader", x->loader);
		add_str(e, "published", x->published);
		char notes[400] = "";
		if (starts_with(x->repo, "https://") && x->tag[0])
			snprintf(notes, sizeof notes, "%s/releases/tag/%s", x->repo, x->tag);
		add_str(e, "notes", notes);
	}
	char *json = cJSON_Print(o);
	cJSON_Delete(o);
	char path[PATHN];
	mgr_path(path, sizeof path, game, "updates.json");
	/* Through a temporary file and a rename, so the game never reads half of it. */
	bool ok = json && fs_write(path, json, strlen(json));
	if (!ok)
		log_note("Could not write %s.", path);
	if (text && ok)
		*text = json;
	else
		free(json);
	return ok;
}
