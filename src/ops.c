/* A step: first planned from what the folder holds and the catalog (what it will do, what more it
 * asks to do: a dependency, a conflict turned off, RQ MOD first), then run.
 *
 * Running a step: every download is checked against the catalog's size and SHA-256 and unpacked
 * into rq-manager\staging before anything in the game changes. Then the moves (the old files to
 * rq-manager\backup, the new ones into place) and the new state.json are written to
 * rq-manager\pending.json, the journal, and done. A step stopped during the moves is finished at
 * the next start (finish_interrupted): each move can run again without harm.
 *
 * What is never touched: the game's own files, the saves (inside xsystem4\Rance Quest by default),
 * the mods' stores, logs. RQ MOD's files are its zip's list: only they are written, and a file is
 * removed only when the last zip installed had it and the new one does not. A mod's update keeps
 * the files the mod wrote in its folder itself (no zip had them). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "manager.h"

struct step S;

void step_what(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	lock();
	vsnprintf(S.what, sizeof S.what, fmt, ap);
	unlock();
	va_end(ap);
}

const char *req_name(enum req r)
{
	switch (r) {
	case REQ_RQMOD_INSTALL: return "install-rqmod";
	case REQ_RQMOD_REMOVE: return "remove-rqmod";
	case REQ_RQMOD_RESTORE: return "restore rqmod";
	case REQ_INSTALL: return "install";
	case REQ_UPDATE: return "update";
	case REQ_UPDATE_ALL: return "update-all";
	case REQ_OFF: return "off";
	case REQ_ON: return "on";
	case REQ_REMOVE: return "remove";
	case REQ_RESTORE: return "restore";
	case REQ_FIX: return "fix";
	default: return "";
	}
}

/* The line after a step that went well. The game never runs during a step (the Manager waits for
 * it to close), so it says how to start it, not to start it again. */
const char *plan_after(enum req r)
{
	switch (r) {
	case REQ_RQMOD_INSTALL:
	case REQ_RQMOD_RESTORE: return "Play (or xsystem4\\xsystem4.exe) starts the game with RQ MOD.";
	case REQ_RQMOD_REMOVE: return "RanceQuest.exe starts the game without RQ MOD, as before.";
	default: return "The game loads the mods as they are now the next time you start it.";
	}
}

/* ================================================================ planning ================ */

struct ctx {
	const struct game *g;
	const struct catalog *c;
	struct plan *p;
	char engine[VERN];   /* RQ MOD's version after the actions planned so far, "" when none */
	bool engine_planned;
	struct strs installed, on;   /* the mods after the actions planned so far */
	int depth;
};

static void line(struct strs *s, const char *fmt, ...)
{
	char buf[700];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	if (!strs_has(s, buf))
		strs_add(s, buf);
}

static bool planned(const struct ctx *x, enum act k, const char *id)
{
	for (int i = 0; i < x->p->n; i++)
		if (x->p->a[i].kind == k && !strcmp(x->p->a[i].id, id))
			return true;
	return false;
}

static void add(struct ctx *x, enum act k, const char *id)
{
	if (planned(x, k, id) || x->p->n >= MAX_MODS)
		return;
	x->p->a[x->p->n].kind = k;
	scopy(x->p->a[x->p->n].id, IDN, id);
	x->p->n++;
}

static void strs_del(struct strs *s, const char *str)
{
	for (int i = 0; i < s->n; i++)
		if (!strcmp(s->v[i], str)) {
			free(s->v[i]);
			s->v[i] = s->v[--s->n];
			return;
		}
}

static const char *mod_name(const struct ctx *x, const char *id)
{
	const struct cat_mod *cm = catalog_mod(x->c, id);
	if (cm)
		return cm->name;
	const struct inst_mod *im = game_mod(x->g, id);
	return im ? im->name : id;
}

/* The ids a mod conflicts with: its catalog entry, else its mod.json. */
static bool conflicts_with(const struct ctx *x, const char *a, const char *b)
{
	const struct cat_mod *cm = catalog_mod(x->c, a);
	const struct inst_mod *im = game_mod(x->g, a);
	for (int i = 0; cm && i < cm->nconflicts; i++)
		if (!strcmp(cm->conflicts[i], b))
			return true;
	for (int i = 0; im && i < im->nconflicts; i++)
		if (!strcmp(im->conflicts[i], b))
			return true;
	return false;
}

static bool depends_on(const struct ctx *x, const char *a, const char *b)
{
	const struct cat_mod *cm = catalog_mod(x->c, a);
	const struct inst_mod *im = game_mod(x->g, a);
	/* What will be on disk: the catalog's when the mod is being installed or updated. */
	if (cm && (planned(x, ACT_MOD_PUT, a) || !im)) {
		for (int i = 0; i < cm->ndeps; i++)
			if (!strcmp(cm->deps[i], b))
				return true;
		return false;
	}
	for (int i = 0; im && i < im->ndeps; i++)
		if (!strcmp(im->deps[i], b))
			return true;
	return false;
}

static void plan_rqmod_put(struct ctx *x, bool asked);
static void plan_install(struct ctx *x, const char *id, bool asked, const char *why);
static void plan_off(struct ctx *x, const char *id, bool asked, const char *why);
static void plan_on(struct ctx *x, const char *id, bool asked, const char *why);

/* A mod that needs RQ MOD at loader or newer. */
static void need_rqmod(struct ctx *x, const char *loader, const char *who)
{
	const struct release *e = &x->c->engine;
	if (!x->engine[0]) {
		if (!e->present) {
			line(&x->p->errors, "RQ MOD is not installed, and the catalog has no release of it.");
			return;
		}
		line(&x->p->asks, "RQ MOD %s will be installed first: %s needs it.", e->version, who);
		plan_rqmod_put(x, false);
		return;
	}
	if (!version_ok(loader) || version_cmp(x->engine, loader) >= 0)
		return;
	if (e->present && version_cmp(e->version, loader) >= 0) {
		line(&x->p->asks, "RQ MOD will be updated to %s first: %s needs %s or newer (you have %s).", e->version, who, loader, x->engine);
		plan_rqmod_put(x, false);
	} else {
		line(&x->p->errors, "%s needs RQ MOD %s or newer, and the catalog's is %s.", who, loader, e->present ? e->version : "missing");
	}
}

/* Its dependencies there and on, its conflicts off. */
static void plan_needs(struct ctx *x, const char *id, const char deps[][IDN], int ndeps)
{
	const char *who = mod_name(x, id);
	for (int i = 0; i < ndeps; i++) {
		const char *d = deps[i];
		if (strs_has(&x->on, d))
			continue;
		if (strs_has(&x->installed, d)) {
			char why[300];
			snprintf(why, sizeof why, "%s needs it", who);
			plan_on(x, d, false, why);
		} else if (catalog_mod(x->c, d)) {
			char why[300];
			snprintf(why, sizeof why, "%s needs it", who);
			plan_install(x, d, false, why);
		} else {
			line(&x->p->errors, "%s needs the mod %s, which is not installed and not in the catalog.", who, d);
		}
	}
	for (int i = 0; i < x->on.n; i++) {
		const char *o = x->on.v[i];
		if (!strcmp(o, id))
			continue;
		if (conflicts_with(x, id, o) || conflicts_with(x, o, id)) {
			char why[300];
			snprintf(why, sizeof why, "it conflicts with %s", who);
			plan_off(x, o, false, why);
			i = -1;   /* the list changed */
		}
	}
}

static void plan_rqmod_put(struct ctx *x, bool asked)
{
	const struct release *e = &x->c->engine;
	if (x->engine_planned)
		return;
	if (!e->present) {
		line(&x->p->errors, "The catalog has no release of RQ MOD.");
		return;
	}
	if (x->g->rqmod && version_cmp(x->g->rqmod_version, e->version) > 0) {
		line(&x->p->errors, "RQ MOD %s is newer than the catalog's %s: nothing to install.", x->g->rqmod_version, e->version);
		return;
	}
	if (asked && x->g->rqmod && !version_cmp(x->g->rqmod_version, e->version) && x->g->rqmod_managed) {
		line(&x->p->errors, "RQ MOD %s is installed, the catalog's release: nothing to do.", e->version);
		return;
	}
	x->engine_planned = true;
	char size[32];
	if (!x->g->rqmod)
		line(&x->p->lines, "Install RQ MOD %s (a %s download).", e->version, human_size(e->zip.size, size, sizeof size));
	else if (!version_cmp(x->g->rqmod_version, e->version))
		line(&x->p->lines, "Install RQ MOD %s again over the one installed by hand, so the Manager knows its files.", e->version);
	else
		line(&x->p->lines, "Update RQ MOD %s to %s. Your config.json keeps its settings.", x->g->rqmod_version, e->version);
	add(x, ACT_RQMOD_PUT, "rqmod");
	scopy(x->engine, sizeof x->engine, e->version);
}

static void plan_install(struct ctx *x, const char *id, bool asked, const char *why)
{
	const struct cat_mod *cm = catalog_mod(x->c, id);
	const struct inst_mod *im = game_mod(x->g, id);
	if (!cm) {
		line(&x->p->errors, "%s is not in the catalog.", id);
		return;
	}
	if (planned(x, ACT_MOD_PUT, id) || ++x->depth > 32) {
		x->depth--;
		return;
	}
	if (im && !planned(x, ACT_MOD_REMOVE, id)) {
		if (version_cmp(im->version, cm->version) >= 0 && !(im->dup)) {
			if (im->off) {
				plan_on(x, id, asked, why);
			} else if (asked) {
				line(&x->p->errors, "%s %s is installed already%s.", cm->name, im->version,
				     version_cmp(im->version, cm->version) > 0 ? ", newer than the catalog's" : "");
			}
			x->depth--;
			return;
		}
	}
	need_rqmod(x, cm->loader, cm->name);
	plan_needs(x, id, cm->deps, cm->ndeps);
	if (im) {
		line(&x->p->lines, "Update %s %s to %s%s.", cm->name, im->version, cm->version, im->off ? " (it stays off)" : "");
	} else {
		line(&x->p->lines, "Install %s %s.", cm->name, cm->version);
		if (!asked && why)
			line(&x->p->asks, "%s will be installed too: %s.", cm->name, why);
		if (!strcmp(cm->save, "stays")) {
			x->p->offer_save_copy = true;
			line(&x->p->lines, "%s puts things in your save that stay there after it is removed.", cm->name);
		}
	}
	add(x, ACT_MOD_PUT, id);
	if (!strs_has(&x->installed, id))
		strs_add(&x->installed, id);
	if ((!im || !im->off) && !strs_has(&x->on, id))
		strs_add(&x->on, id);
	x->depth--;
}

static void plan_off(struct ctx *x, const char *id, bool asked, const char *why)
{
	const struct inst_mod *im = game_mod(x->g, id);
	if (!im || !strs_has(&x->on, id)) {
		if (asked)
			line(&x->p->errors, "%s is not on.", mod_name(x, id));
		return;
	}
	if (im->dup) {
		line(&x->p->errors, "Two folders in mods hold %s: remove one by hand first.", id);
		return;
	}
	strs_del(&x->on, id);
	/* The mods that need it go off too. */
	for (int i = 0; i < x->on.n; i++) {
		const char *o = x->on.v[i];
		if (depends_on(x, o, id)) {
			char w[300];
			snprintf(w, sizeof w, "it needs %s", mod_name(x, id));
			plan_off(x, o, false, w);
			i = -1;
		}
	}
	line(&x->p->lines, "Turn %s off (its folder moves to rq-manager\\off; its settings stay).", mod_name(x, id));
	if (!asked && why)
		line(&x->p->asks, "%s will be turned off: %s.", mod_name(x, id), why);
	add(x, ACT_MOD_OFF, id);
}

static void plan_on(struct ctx *x, const char *id, bool asked, const char *why)
{
	const struct inst_mod *im = game_mod(x->g, id);
	if (!im || !im->off || strs_has(&x->on, id)) {
		if (asked)
			line(&x->p->errors, "%s is not off.", mod_name(x, id));
		return;
	}
	if (planned(x, ACT_MOD_ON, id))
		return;
	strs_add(&x->on, id);
	need_rqmod(x, im->loader, im->name);
	plan_needs(x, id, im->deps, im->ndeps);
	line(&x->p->lines, "Turn %s on.", im->name);
	if (!asked && why)
		line(&x->p->asks, "%s will be turned on: %s.", im->name, why);
	add(x, ACT_MOD_ON, id);
}

static void plan_remove(struct ctx *x, const char *id)
{
	const struct inst_mod *im = game_mod(x->g, id);
	const struct cat_mod *cm = catalog_mod(x->c, id);
	if (!im) {
		line(&x->p->errors, "%s is not installed.", id);
		return;
	}
	if (im->dup) {
		line(&x->p->errors, "Two folders in mods hold %s: remove one by hand first.", id);
		return;
	}
	if (strs_has(&x->on, id)) {
		strs_del(&x->on, id);
		for (int i = 0; i < x->on.n; i++) {
			const char *o = x->on.v[i];
			if (depends_on(x, o, id)) {
				char w[300];
				snprintf(w, sizeof w, "it needs %s", im->name);
				plan_off(x, o, false, w);
				i = -1;
			}
		}
	}
	strs_del(&x->installed, id);
	line(&x->p->lines, "Remove %s %s. Its settings and saved data stay; Back to the last version puts it back.", im->name, im->version);
	if (!cm)
		line(&x->p->asks, "%s is not in the catalog: the Manager cannot install it again (Back to the last version can).", im->name);
	if (cm && !strcmp(cm->save, "stays")) {
		x->p->offer_save_copy = true;
		line(&x->p->asks, "%s put things in your save that stay there after it is removed.", im->name);
	}
	add(x, ACT_MOD_REMOVE, id);
}

void plan_free(struct plan *p)
{
	strs_free(&p->lines);
	strs_free(&p->asks);
	strs_free(&p->errors);
	memset(p, 0, sizeof *p);
}

void plan_make(struct plan *p, const struct game *g, const struct catalog *c, enum req r, const char *const *ids, int nids)
{
	plan_free(p);
	p->req = r;
	p->save_copy = true;
	struct ctx x = { g, c, p };
	if (g->rqmod)
		scopy(x.engine, sizeof x.engine, g->rqmod_version);
	for (int i = 0; i < g->nmods; i++) {
		if (!strs_has(&x.installed, g->mods[i].id))
			strs_add(&x.installed, g->mods[i].id);
		if (!g->mods[i].off && !strs_has(&x.on, g->mods[i].id))
			strs_add(&x.on, g->mods[i].id);
	}

	if (!g->ok)
		line(&p->errors, "%s", g->why[0] ? g->why : "No game folder.");
	else if (!g->writable)
		line(&p->errors, "The Manager cannot write in %s. RQ MOD writes its logs and saves there too: move the game "
		     "to a folder of yours (such as C:\\Games) and pick it again.", g->dir);
	else if (g->running[0])
		line(&p->errors, "%s runs from this folder: close it first.", g->running);
	else if (g->stuck)
		line(&p->errors, "%s", g->interrupted);
	bool cat = c->loaded;
	switch (r) {
	case REQ_RQMOD_INSTALL:
		snprintf(p->title, sizeof p->title, g->rqmod ? "Update RQ MOD" : "Install RQ MOD");
		if (!cat)
			line(&p->errors, "No catalog: %s", c->error);
		else
			plan_rqmod_put(&x, true);
		break;
	case REQ_RQMOD_REMOVE:
		snprintf(p->title, sizeof p->title, "Remove RQ MOD");
		if (!g->rqmod) {
			line(&p->errors, "RQ MOD is not installed.");
		} else if (!g->rqmod_managed) {
			line(&p->errors, "RQ MOD was installed by hand, so the Manager does not know its files. Install it with the "
			     "Manager once (Install RQ MOD again), then it can remove it.");
		} else {
			line(&p->lines, "Remove RQ MOD %s: the files its zip put in the game folder.", g->rqmod_version);
			line(&p->lines, "The game's own files, mods, logs and your saves (%s) stay.", g->save_home);
			line(&p->lines, "Back to the last version puts RQ MOD back.");
			add(&x, ACT_RQMOD_REMOVE, "rqmod");
		}
		break;
	case REQ_RQMOD_RESTORE:
		snprintf(p->title, sizeof p->title, "RQ MOD back to %s", g->engine_backup_version);
		if (!g->engine_backup)
			line(&p->errors, "There is no earlier RQ MOD to put back.");
		else {
			line(&p->lines, "Put RQ MOD %s back, as it was before the last change.", g->engine_backup_version);
			add(&x, ACT_RQMOD_RESTORE, "rqmod");
		}
		break;
	case REQ_INSTALL:
	case REQ_UPDATE:
		snprintf(p->title, sizeof p->title, "%s %s", r == REQ_INSTALL ? "Install" : "Update", nids == 1 ? mod_name(&x, ids[0]) : "mods");
		if (!cat)
			line(&p->errors, "No catalog: %s", c->error);
		for (int i = 0; cat && i < nids; i++) {
			const struct inst_mod *im = game_mod(g, ids[i]);
			const struct cat_mod *cm = catalog_mod(c, ids[i]);
			if (r == REQ_UPDATE && !im)
				line(&p->errors, "%s is not installed.", ids[i]);
			else if (r == REQ_UPDATE && cm && version_cmp(im->version, cm->version) >= 0)
				line(&p->errors, "%s %s is up to date.", im->name, im->version);
			else
				plan_install(&x, ids[i], true, NULL);
		}
		break;
	case REQ_UPDATE_ALL:
		snprintf(p->title, sizeof p->title, "Update all");
		if (!cat) {
			line(&p->errors, "No catalog: %s", c->error);
			break;
		}
		if (g->rqmod && c->engine.present && version_cmp(g->rqmod_version, c->engine.version) < 0)
			plan_rqmod_put(&x, true);
		for (int i = 0; i < g->nmods; i++) {
			const struct inst_mod *im = &g->mods[i];
			const struct cat_mod *cm = catalog_mod(c, im->id);
			if (cm && !im->dup && version_cmp(im->version, cm->version) < 0)
				plan_install(&x, im->id, true, NULL);
		}
		if (!p->n && !p->errors.n)
			line(&p->errors, "Everything is up to date.");
		break;
	case REQ_OFF:
		snprintf(p->title, sizeof p->title, "Turn off %s", nids == 1 ? mod_name(&x, ids[0]) : "mods");
		for (int i = 0; i < nids; i++)
			plan_off(&x, ids[i], true, NULL);
		break;
	case REQ_ON:
		snprintf(p->title, sizeof p->title, "Turn on %s", nids == 1 ? mod_name(&x, ids[0]) : "mods");
		for (int i = 0; i < nids; i++)
			plan_on(&x, ids[i], true, NULL);
		break;
	case REQ_REMOVE:
		snprintf(p->title, sizeof p->title, "Remove %s", nids == 1 ? mod_name(&x, ids[0]) : "mods");
		for (int i = 0; i < nids; i++)
			plan_remove(&x, ids[i]);
		break;
	case REQ_RESTORE:
		snprintf(p->title, sizeof p->title, "Back to the last version");
		for (int i = 0; i < nids; i++) {
			const struct backup *b = game_backup(g, ids[i]);
			const struct inst_mod *im = game_mod(g, ids[i]);
			if (!b) {
				line(&p->errors, "There is no earlier version of %s to put back.", ids[i]);
				continue;
			}
			if (im && im->dup) {
				line(&p->errors, "Two folders in mods hold %s: remove one by hand first.", ids[i]);
				continue;
			}
			if (im)
				line(&p->lines, "Put %s %s back in place of %s.", b->name, b->version, im->version);
			else
				line(&p->lines, "Put %s %s back.", b->name, b->version);
			add(&x, ACT_MOD_RESTORE, ids[i]);
		}
		break;
	case REQ_FIX:
		snprintf(p->title, sizeof p->title, "Move a mod up one folder");
		for (int i = 0; i < nids; i++) {
			const struct nested *n = NULL;
			for (int k = 0; k < g->nnested; k++)
				if (!strcmp(g->nested[k].folder, ids[i]))
					n = &g->nested[k];
			if (!n)
				line(&p->errors, "mods\\%s is not a mod one folder too deep.", ids[i]);
			else if (!n->fixable)
				line(&p->errors, "mods\\%s holds more than the mod's folder: move the mod's folder up by hand.", ids[i]);
			else {
				line(&p->lines, "Move mods\\%s\\...\\mod.json up, so the mod's files are right inside its folder in mods.", ids[i]);
				add(&x, ACT_MOD_FIX, ids[i]);
			}
		}
		break;
	default:
		break;
	}
	if (!p->offer_save_copy)
		p->save_copy = false;
	strs_free(&x.installed);
	strs_free(&x.on);
}

/* ================================================================ the journal ============= */

/* The moves, relative to the game folder. "b": put aside (skipped when its target is there
 * already); "p": put in place (skipped when its source is gone). */
struct journal {
	cJSON *root, *moves, *prune, *cleanup;
};

static void j_begin(struct journal *j, const char *what)
{
	j->root = cJSON_CreateObject();
	cJSON_AddStringToObject(j->root, "what", what);
	j->moves = cJSON_AddArrayToObject(j->root, "moves");
	j->prune = cJSON_AddArrayToObject(j->root, "prune");
	j->cleanup = cJSON_AddArrayToObject(j->root, "cleanup");
}

static void j_move(struct journal *j, const char *kind, const char *from, const char *to)
{
	cJSON *m = cJSON_CreateArray();
	cJSON_AddItemToArray(m, cJSON_CreateString(kind));
	cJSON_AddItemToArray(m, cJSON_CreateString(from));
	cJSON_AddItemToArray(m, cJSON_CreateString(to));
	cJSON_AddItemToArray(j->moves, m);
}

static void j_prune(struct journal *j, const char *rel)
{
	cJSON_AddItemToArray(j->prune, cJSON_CreateString(rel));
}

static void j_cleanup(struct journal *j, const char *rel)
{
	cJSON_AddItemToArray(j->cleanup, cJSON_CreateString(rel));
}

/* Empty folders left by removed files, up to the game folder; mods is kept. */
static void prune_up(const char *game, const char *rel)
{
	char r[PATHN];
	scopy(r, sizeof r, rel);
	for (char *c = r; *c; c++)
		if (*c == '/')
			*c = '\\';
	for (;;) {
		char *s = strrchr(r, '\\');
		if (!s)
			break;
		*s = 0;
		if (!_stricmp(r, "mods"))
			break;
		char p[PATHN];
		join(p, sizeof p, game, r);
		if (!fs_is_dir(p) || !fs_dir_empty(p))
			break;
		fs_remove_tree(p);
	}
}

/* Each move three strings, the paths safe; prune and cleanup lists of strings. */
static bool journal_valid(const cJSON *root)
{
	if (!cJSON_IsObject(root))
		return false;
	const cJSON *moves = cJSON_GetObjectItemCaseSensitive(root, "moves"), *m, *v;
	if (!cJSON_IsArray(moves))
		return false;
	cJSON_ArrayForEach(m, moves) {
		if (!cJSON_IsArray(m) || cJSON_GetArraySize(m) != 3)
			return false;
		cJSON_ArrayForEach(v, m) {
			if (!cJSON_IsString(v) || !v->valuestring[0] || strstr(v->valuestring, "..") || strchr(v->valuestring, ':'))
				return false;
		}
	}
	static const char *const lists[] = { "prune", "cleanup" };
	for (size_t i = 0; i < 2; i++) {
		const cJSON *a = cJSON_GetObjectItemCaseSensitive(root, lists[i]);
		if (a && !cJSON_IsArray(a))
			return false;
		cJSON_ArrayForEach(v, a) {
			if (!cJSON_IsString(v) || strstr(v->valuestring, "..") || strchr(v->valuestring, ':'))
				return false;
		}
	}
	return true;
}

static bool run_journal(const char *game, cJSON *root)
{
	const cJSON *what = cJSON_GetObjectItemCaseSensitive(root, "what");
	const cJSON *moves = cJSON_GetObjectItemCaseSensitive(root, "moves"), *m;
	bool ok = true;
	int done = 0, total = cJSON_GetArraySize(moves);
	cJSON_ArrayForEach(m, moves) {
		const char *kind = cJSON_GetArrayItem(m, 0)->valuestring;
		const char *from = cJSON_GetArrayItem(m, 1)->valuestring;
		const char *to = cJSON_GetArrayItem(m, 2)->valuestring;
		char a[PATHN], b[PATHN];
		join(a, sizeof a, game, from);
		join(b, sizeof b, game, to);
		if ((++done & 31) == 0)
			step_what("%s: %d of %d files", cJSON_IsString(what) ? what->valuestring : "Moving", done, total);
		if (!fs_exists(a))
			continue;
		if (kind[0] == 'b' && fs_exists(b))
			continue;
		if (kind[0] == 'p' && fs_is_dir(a) && fs_exists(b)) {
			say_error("Cannot put %s in place: %s is there already.", from, to);
			ok = false;
			break;
		}
		if (!fs_move(a, b)) {
			say_error("Could not move %s to %s (error %lu).", from, to, (unsigned long)GetLastError());
			ok = false;
			break;
		}
	}
	if (!ok)
		return false;
	const cJSON *prune = cJSON_GetObjectItemCaseSensitive(root, "prune"), *v;
	cJSON_ArrayForEach(v, prune) prune_up(game, v->valuestring);
	cJSON *st = cJSON_GetObjectItemCaseSensitive(root, "state");
	if (cJSON_IsObject(st) && !state_save(game, st)) {
		say_error("Could not write rq-manager\\state.json.");
		return false;
	}
	const cJSON *cleanup = cJSON_GetObjectItemCaseSensitive(root, "cleanup");
	cJSON_ArrayForEach(v, cleanup) {
		char p[PATHN];
		join(p, sizeof p, game, v->valuestring);
		fs_remove_tree(p);
	}
	char pj[PATHN];
	mgr_path(pj, sizeof pj, game, "pending.json");
	fs_remove_file(pj);
	return true;
}

static bool j_run(struct journal *j, const char *game, cJSON *state)
{
	cJSON_AddItemToObject(j->root, "state", state);
	char pj[PATHN];
	mgr_path(pj, sizeof pj, game, "pending.json");
	char *text = cJSON_Print(j->root);
	bool ok = text && fs_write(pj, text, strlen(text));
	free(text);
	if (!ok) {
		say_error("Could not write rq-manager\\pending.json.");
	} else {
		ok = run_journal(game, j->root);
	}
	cJSON_Delete(j->root);
	j->root = NULL;
	return ok;
}

bool finish_interrupted(const char *game, char *out, size_t n)
{
	char pj[PATHN];
	mgr_path(pj, sizeof pj, game, "pending.json");
	uint8_t *text = fs_read(pj, NULL);
	if (!text)
		return true;
	cJSON *root = json_parse(text);
	free(text);
	const cJSON *w = cJSON_GetObjectItemCaseSensitive(root, "what");
	scopy(out, n, cJSON_IsString(w) ? w->valuestring : "");
	if (!journal_valid(root)) {
		say_error("rq-manager\\pending.json is damaged; it was left as it is.");
		cJSON_Delete(root);
		return false;
	}
	const cJSON *what = cJSON_GetObjectItemCaseSensitive(root, "what");
	say("Finishing a step that was stopped halfway: %s", cJSON_IsString(what) ? what->valuestring : "?");
	bool ok = run_journal(game, root);
	cJSON_Delete(root);
	return ok;
}

/* ================================================================ running ================= */

static const char *G_DIR;   /* the game folder of the step that runs */
static struct game cur;     /* the folder as it is now, read again before each action */


static bool download(const struct download *d, char *path, size_t n, struct progress *pr)
{
	char rel[300];
	snprintf(rel, sizeof rel, "downloads\\%s", d->name);
	mgr_path(path, n, G_DIR, rel);
	char size[32];
	step_what("Downloading %s (%s)", d->name, human_size(d->size, size, sizeof size));
	char host[200];
	say("Downloading %s (%s) from %s.", d->name, size, url_host(d->url, host, sizeof host));
	log_note("From %s", d->url);
	if (!net_get(d->url, NULL, NULL, path, pr))
		return false;
	int64_t got = fs_size(path);
	if (got != d->size) {
		say_error("%s is %lld bytes, the catalog says %lld: not used.", d->name, (long long)got, (long long)d->size);
		fs_remove_file(path);
		return false;
	}
	char sha[65];
	step_what("Checking %s", d->name);
	if (!sha256_file(path, sha) || strcmp(sha, d->sha256)) {
		say_error("%s does not match the catalog's SHA-256: not used.", d->name);
		fs_remove_file(path);
		return false;
	}
	say("Checked %s: %s, SHA-256 as the catalog's.", d->name, human_size(d->size, size, sizeof size));
	return true;
}

static cJSON *strs_json(const struct strs *s)
{
	cJSON *a = cJSON_CreateArray();
	for (int i = 0; i < s->n; i++)
		cJSON_AddItemToArray(a, cJSON_CreateString(s->v[i]));
	return a;
}

static void json_strs(const cJSON *a, struct strs *s)
{
	const cJSON *v;
	cJSON_ArrayForEach(v, a) {
		if (cJSON_IsString(v))
			strs_add(s, v->valuestring);
	}
}

static void slashes(char *s, char from, char to)
{
	for (; *s; s++)
		if (*s == from)
			*s = to;
}

/* Every key the player's config.json has keeps its value; keys only the new one has are added. */
static void merge_keys(cJSON *mine, const cJSON *theirs)
{
	const cJSON *t;
	cJSON_ArrayForEach(t, theirs) {
		cJSON *m = cJSON_GetObjectItemCaseSensitive(mine, t->string);
		if (!m)
			cJSON_AddItemToObject(mine, t->string, cJSON_Duplicate(t, true));
		else if (cJSON_IsObject(m) && cJSON_IsObject(t))
			merge_keys(m, t);
	}
}

static bool engine_name_ok(const char *name)
{
	if (!zip_name_safe(name))
		return false;
	if (!strcmp(name, "RQ-MOD-README.txt") || !strcmp(name, ".luarc.json") || !strcmp(name, "mods/"))
		return true;
	if (!_strnicmp(name, "xsystem4/Rance Quest", 20))
		return false;   /* the saves' folder */
	return starts_with(name, "xsystem4/") || starts_with(name, "lua/");
}

static bool act_rqmod_put(const struct catalog *c, struct progress *pr)
{
	const struct release *e = &c->engine;
	char zpath[PATHN];
	if (!download(&e->zip, zpath, sizeof zpath, pr))
		return false;
	struct zip z;
	if (!zip_open(&z, zpath))
		return false;
	bool ok = true;
	struct strs files = { 0 };
	for (int i = 0; i < z.n && ok; i++) {
		if (!engine_name_ok(z.e[i].name)) {
			say_error("RQ MOD's zip holds %s, outside what RQ MOD installs: not used.", z.e[i].name);
			ok = false;
		} else if (!z.e[i].dir) {
			strs_add(&files, z.e[i].name);
		}
	}
	if (ok && (zip_find(&z, "xsystem4/xsystem4.exe") < 0 || zip_find(&z, "lua/rq.lua") < 0)) {
		say_error("RQ MOD's zip has no xsystem4/xsystem4.exe or lua/rq.lua: not used.");
		ok = false;
	}
	if (ok) {
		size_t n;
		char *lua = (char *)zip_read(&z, zip_find(&z, "lua/rq.lua"), &n);
		char key[64];
		snprintf(key, sizeof key, "\nrq.version = \"%s\"", e->version);
		if (!lua || !strstr(lua, key)) {
			say_error("RQ MOD's zip is not version %s (its rq.lua says otherwise): not used.", e->version);
			ok = false;
		}
		free(lua);
	}
	char staging[PATHN];
	mgr_path(staging, sizeof staging, G_DIR, "staging\\engine");
	if (ok) {
		fs_remove_tree(staging);
		step_what("Unpacking RQ MOD %s", e->version);
		for (int i = 0; i < z.n && ok; i++) {
			if (z.e[i].dir)
				continue;
			size_t n;
			uint8_t *data = zip_read(&z, i, &n);
			char p[PATHN];
			join(p, sizeof p, staging, z.e[i].name);
			ok = data && fs_write(p, data, n);
			if (data && !ok)
				say_error("Could not write %s (is the disk full?)", p);
			free(data);
		}
	}
	zip_close(&z);

	cJSON *st = state_load(G_DIR);
	cJSON *old_eng = cJSON_GetObjectItemCaseSensitive(st, "engine");
	struct strs old = { 0 };
	bool old_known = cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(old_eng, "files"));
	json_strs(cJSON_GetObjectItemCaseSensitive(old_eng, "files"), &old);
	char old_version[VERN] = "";
	if (cur.rqmod)
		scopy(old_version, sizeof old_version, cur.rqmod_version);

	/* config.json: the player's settings kept. */
	if (ok) {
		char mine_p[PATHN], new_p[PATHN];
		join(mine_p, sizeof mine_p, G_DIR, "xsystem4\\config.json");
		join(new_p, sizeof new_p, staging, "xsystem4\\config.json");
		uint8_t *mine_t = fs_read(mine_p, NULL), *new_t = fs_read(new_p, NULL);
		if (mine_t && new_t) {
			cJSON *mine = json_parse(mine_t), *theirs = json_parse(new_t);
			if (cJSON_IsObject(mine) && cJSON_IsObject(theirs)) {
				merge_keys(mine, theirs);
				char *out = cJSON_Print(mine);
				ok = out && fs_write(new_p, out, strlen(out));
				free(out);
				say("xsystem4\\config.json: your settings kept, new ones added.");
			} else {
				fs_remove_file(new_p);
				say("xsystem4\\config.json is not valid JSON: left as it is.");
			}
			cJSON_Delete(mine);
			cJSON_Delete(theirs);
		}
		free(mine_t);
		free(new_t);
	}
	if (!ok) {
		strs_free(&files);
		strs_free(&old);
		cJSON_Delete(st);
		fs_remove_tree(staging);
		return false;
	}

	/* The backup: what is replaced or removed, and what is added. */
	char bdir[PATHN];
	mgr_path(bdir, sizeof bdir, G_DIR, "backup\\engine");
	fs_remove_tree(bdir);
	struct journal j;
	char what[100];
	snprintf(what, sizeof what, "RQ MOD %s", e->version);
	j_begin(&j, what);
	struct strs replaced = { 0 }, added = { 0 };
	for (int i = 0; i < files.n; i++) {
		char rel[PATHN], p[PATHN], to[PATHN];
		scopy(rel, sizeof rel, files.v[i]);
		slashes(rel, '/', '\\');
		join(p, sizeof p, G_DIR, rel);
		snprintf(to, sizeof to, "rq-manager\\backup\\engine\\files\\%s", rel);
		if (fs_exists(p)) {
			j_move(&j, "b", rel, to);
			strs_add(&replaced, files.v[i]);
		} else {
			strs_add(&added, files.v[i]);
		}
	}
	for (int i = 0; i < old.n; i++) {
		if (strs_has(&files, old.v[i]) || !zip_name_safe(old.v[i]) || !engine_name_ok(old.v[i]))
			continue;
		char rel[PATHN], p[PATHN], to[PATHN];
		scopy(rel, sizeof rel, old.v[i]);
		slashes(rel, '/', '\\');
		join(p, sizeof p, G_DIR, rel);
		if (!fs_is_file(p))
			continue;
		snprintf(to, sizeof to, "rq-manager\\backup\\engine\\files\\%s", rel);
		j_move(&j, "b", rel, to);
		j_prune(&j, rel);
		strs_add(&replaced, old.v[i]);
		say("Removing %s (RQ MOD %s no longer has it).", old.v[i], e->version);
	}
	for (int i = 0; i < files.n; i++) {
		char rel[PATHN], from[PATHN];
		scopy(rel, sizeof rel, files.v[i]);
		slashes(rel, '/', '\\');
		snprintf(from, sizeof from, "rq-manager\\staging\\engine\\%s", rel);
		j_move(&j, "p", from, rel);
	}
	char mods[PATHN];
	join(mods, sizeof mods, G_DIR, "mods");
	fs_mkdirs(mods);

	cJSON *b = cJSON_CreateObject();
	if (old_version[0])
		cJSON_AddStringToObject(b, "version", old_version);
	else
		cJSON_AddNullToObject(b, "version");
	if (old_known)
		cJSON_AddItemToObject(b, "files", strs_json(&old));
	else
		cJSON_AddNullToObject(b, "files");
	cJSON_AddItemToObject(b, "replaced", strs_json(&replaced));
	cJSON_AddItemToObject(b, "added", strs_json(&added));
	char bj[PATHN];
	join(bj, sizeof bj, bdir, "backup.json");
	char *bt = cJSON_Print(b);
	ok = bt && fs_write(bj, bt, strlen(bt));
	free(bt);
	cJSON_Delete(b);

	cJSON_DeleteItemFromObjectCaseSensitive(st, "engine");
	cJSON *ne = cJSON_AddObjectToObject(st, "engine");
	cJSON_AddStringToObject(ne, "version", e->version);
	cJSON_AddItemToObject(ne, "files", strs_json(&files));
	char zrel[300];
	snprintf(zrel, sizeof zrel, "rq-manager\\downloads\\%s", e->zip.name);
	j_cleanup(&j, "rq-manager\\staging\\engine");
	j_cleanup(&j, zrel);
	step_what("Putting RQ MOD %s in place", e->version);
	if (ok)
		ok = j_run(&j, G_DIR, st);
	else {
		cJSON_Delete(j.root);
		cJSON_Delete(st);
		say_error("Could not write the backup's list.");
	}
	if (ok)
		say("RQ MOD %s is installed (%d files%s).", e->version, files.n,
		    old_version[0] ? ", the files it replaced kept for Back to the last version" : "");
	strs_free(&files);
	strs_free(&old);
	strs_free(&replaced);
	strs_free(&added);
	return ok;
}

static bool write_json(const char *path, cJSON *o)
{
	char *t = cJSON_Print(o);
	bool ok = t && fs_write(path, t, strlen(t));
	free(t);
	return ok;
}

static cJSON *read_json(const char *path)
{
	uint8_t *t = fs_read(path, NULL);
	if (!t)
		return NULL;
	cJSON *o = json_parse(t);
	free(t);
	return o;
}

static bool act_rqmod_remove(void)
{
	cJSON *st = state_load(G_DIR);
	cJSON *eng = cJSON_GetObjectItemCaseSensitive(st, "engine");
	cJSON *fa = cJSON_GetObjectItemCaseSensitive(eng, "files");
	if (!cJSON_IsArray(fa)) {
		say_error("The Manager does not know RQ MOD's files here.");
		cJSON_Delete(st);
		return false;
	}
	struct strs files = { 0 }, moved = { 0 };
	json_strs(fa, &files);
	char bdir[PATHN];
	mgr_path(bdir, sizeof bdir, G_DIR, "backup\\engine");
	fs_remove_tree(bdir);
	struct journal j;
	j_begin(&j, "Removing RQ MOD");
	for (int i = 0; i < files.n; i++) {
		if (!engine_name_ok(files.v[i]))
			continue;
		char rel[PATHN], p[PATHN], to[PATHN];
		scopy(rel, sizeof rel, files.v[i]);
		slashes(rel, '/', '\\');
		join(p, sizeof p, G_DIR, rel);
		if (!fs_is_file(p))
			continue;
		snprintf(to, sizeof to, "rq-manager\\backup\\engine\\files\\%s", rel);
		j_move(&j, "b", rel, to);
		j_prune(&j, rel);
		strs_add(&moved, files.v[i]);
	}
	cJSON *b = cJSON_CreateObject();
	cJSON_AddStringToObject(b, "version", cur.rqmod_version);
	cJSON_AddItemToObject(b, "files", strs_json(&files));
	cJSON_AddItemToObject(b, "replaced", strs_json(&moved));
	cJSON_AddItemToObject(b, "added", cJSON_CreateArray());
	char bj[PATHN];
	join(bj, sizeof bj, bdir, "backup.json");
	bool ok = write_json(bj, b);
	cJSON_Delete(b);
	cJSON_DeleteItemFromObjectCaseSensitive(st, "engine");
	step_what("Removing RQ MOD");
	if (ok) {
		ok = j_run(&j, G_DIR, st);
	} else {
		cJSON_Delete(j.root);
		cJSON_Delete(st);
	}
	if (ok)
		say("RQ MOD is removed (%d files). mods, logs and your saves stay.", moved.n);
	strs_free(&files);
	strs_free(&moved);
	return ok;
}

static bool act_rqmod_restore(void)
{
	char bdir[PATHN], bj[PATHN];
	mgr_path(bdir, sizeof bdir, G_DIR, "backup\\engine");
	join(bj, sizeof bj, bdir, "backup.json");
	cJSON *b = read_json(bj);
	cJSON *ver = cJSON_GetObjectItemCaseSensitive(b, "version");
	if (!cJSON_IsString(ver)) {
		say_error("There is no earlier RQ MOD to put back.");
		cJSON_Delete(b);
		return false;
	}
	struct strs replaced = { 0 }, added = { 0 };
	json_strs(cJSON_GetObjectItemCaseSensitive(b, "replaced"), &replaced);
	json_strs(cJSON_GetObjectItemCaseSensitive(b, "added"), &added);
	struct journal j;
	char what[100];
	snprintf(what, sizeof what, "RQ MOD back to %s", ver->valuestring);
	j_begin(&j, what);
	for (int i = 0; i < added.n; i++) {
		if (!engine_name_ok(added.v[i]))
			continue;
		char rel[PATHN], to[PATHN];
		scopy(rel, sizeof rel, added.v[i]);
		slashes(rel, '/', '\\');
		snprintf(to, sizeof to, "rq-manager\\trash\\engine\\%s", rel);
		j_move(&j, "b", rel, to);
		j_prune(&j, rel);
	}
	for (int i = 0; i < replaced.n; i++) {
		if (!engine_name_ok(replaced.v[i]))
			continue;
		char rel[PATHN], from[PATHN];
		scopy(rel, sizeof rel, replaced.v[i]);
		slashes(rel, '/', '\\');
		snprintf(from, sizeof from, "rq-manager\\backup\\engine\\files\\%s", rel);
		j_move(&j, "p", from, rel);
	}
	cJSON *st = state_load(G_DIR);
	cJSON_DeleteItemFromObjectCaseSensitive(st, "engine");
	cJSON *ne = cJSON_AddObjectToObject(st, "engine");
	cJSON_AddStringToObject(ne, "version", ver->valuestring);
	cJSON *files = cJSON_GetObjectItemCaseSensitive(b, "files");
	if (cJSON_IsArray(files))
		cJSON_AddItemToObject(ne, "files", cJSON_Duplicate(files, true));
	j_cleanup(&j, "rq-manager\\backup\\engine");
	j_cleanup(&j, "rq-manager\\trash");
	step_what("Putting RQ MOD %s back", ver->valuestring);
	char v[VERN];
	scopy(v, sizeof v, ver->valuestring);
	cJSON_Delete(b);
	bool ok = j_run(&j, G_DIR, st);
	if (ok)
		say("RQ MOD %s is back.", v);
	strs_free(&replaced);
	strs_free(&added);
	return ok;
}

/* The folder a mod is in, from the game folder: mods\<folder> or rq-manager\off\<folder>. */
static void mod_rel(char *out, size_t n, const struct inst_mod *m)
{
	snprintf(out, n, m->off ? "rq-manager\\off\\%s" : "mods\\%s", m->folder);
}

static cJSON *mod_backup_json(const struct inst_mod *m, cJSON *st)
{
	cJSON *b = cJSON_CreateObject();
	cJSON_AddStringToObject(b, "id", m->id);
	cJSON_AddStringToObject(b, "name", m->name);
	cJSON_AddStringToObject(b, "version", m->version);
	cJSON_AddStringToObject(b, "folder", m->folder);
	cJSON_AddBoolToObject(b, "off", m->off);
	cJSON *sm = state_mod(st, m->id);
	cJSON *files = sm && m->managed ? cJSON_GetObjectItemCaseSensitive(sm, "files") : NULL;
	if (cJSON_IsArray(files))
		cJSON_AddItemToObject(b, "files", cJSON_Duplicate(files, true));
	else
		cJSON_AddNullToObject(b, "files");
	return b;
}

/* The old backup of a mod goes; its folder and list are written for the new one. */
static bool mod_backup_begin(const struct inst_mod *m, cJSON *st, struct journal *j)
{
	char bdir[PATHN], bj[PATHN], rel[300];
	snprintf(rel, sizeof rel, "backup\\%s", m->id);
	mgr_path(bdir, sizeof bdir, G_DIR, rel);
	snprintf(rel, sizeof rel, "backup\\%s.json", m->id);
	mgr_path(bj, sizeof bj, G_DIR, rel);
	fs_remove_tree(bdir);
	fs_remove_file(bj);
	cJSON *b = mod_backup_json(m, st);
	bool ok = write_json(bj, b);
	cJSON_Delete(b);
	if (!ok) {
		say_error("Could not write %s.", bj);
		return false;
	}
	char from[PATHN], to[PATHN];
	mod_rel(from, sizeof from, m);
	snprintf(to, sizeof to, "rq-manager\\backup\\%s", m->id);
	j_move(j, "b", from, to);
	return true;
}

static void state_set_mod(cJSON *st, const char *id, const char *version, const char *folder, bool off, cJSON *files)
{
	cJSON *mods = cJSON_GetObjectItemCaseSensitive(st, "mods");
	cJSON_DeleteItemFromObjectCaseSensitive(mods, id);
	cJSON *m = cJSON_AddObjectToObject(mods, id);
	cJSON_AddStringToObject(m, "version", version);
	cJSON_AddStringToObject(m, "folder", folder);
	cJSON_AddBoolToObject(m, "off", off);
	if (files)
		cJSON_AddItemToObject(m, "files", files);
}

static bool act_mod_put(const struct catalog *c, const char *id, struct progress *pr)
{
	const struct cat_mod *cm = catalog_mod(c, id);
	if (!cm) {
		say_error("%s is not in the catalog.", id);
		return false;
	}
	const struct inst_mod *im = game_mod(&cur, id);
	char zpath[PATHN];
	if (!download(&cm->zip, zpath, sizeof zpath, pr))
		return false;
	struct zip z;
	if (!zip_open(&z, zpath))
		return false;
	char prefix[IDN + 2];
	snprintf(prefix, sizeof prefix, "%s/", id);
	bool ok = true;
	struct strs files = { 0 };
	for (int i = 0; i < z.n && ok; i++) {
		const char *name = z.e[i].name;
		if (!zip_name_safe(name) || !starts_with(name, prefix)) {
			say_error("%s's zip holds %s, outside its folder %s: not used.", cm->name, name, prefix);
			ok = false;
		} else if (!z.e[i].dir) {
			strs_add(&files, name + strlen(prefix));
		}
	}
	char want[IDN + 16];
	snprintf(want, sizeof want, "%smod.json", prefix);
	int mj = ok ? zip_find(&z, want) : -1;
	snprintf(want, sizeof want, "%sinit.lua", prefix);
	if (ok && (mj < 0 || zip_find(&z, want) < 0)) {
		say_error("%s's zip has no %smod.json or %sinit.lua: not used.", cm->name, prefix, prefix);
		ok = false;
	}
	if (ok) {
		char *t = (char *)zip_read(&z, mj, NULL);
		cJSON *o = t ? json_parse(t) : NULL;
		cJSON *zid = cJSON_GetObjectItemCaseSensitive(o, "id"), *zv = cJSON_GetObjectItemCaseSensitive(o, "version");
		if (!cJSON_IsString(zid) || strcmp(zid->valuestring, id) || !cJSON_IsString(zv) || strcmp(zv->valuestring, cm->version)) {
			say_error("%s's zip holds a mod.json that is not %s %s: not used.", cm->name, id, cm->version);
			ok = false;
		}
		cJSON_Delete(o);
		free(t);
	}
	char srel[300], staging[PATHN];
	snprintf(srel, sizeof srel, "staging\\%s", id);
	mgr_path(staging, sizeof staging, G_DIR, srel);
	fs_remove_tree(staging);
	step_what("Unpacking %s %s", cm->name, cm->version);
	for (int i = 0; i < z.n && ok; i++) {
		if (z.e[i].dir)
			continue;
		size_t n;
		uint8_t *data = zip_read(&z, i, &n);
		char p[PATHN];
		join(p, sizeof p, staging, z.e[i].name + strlen(prefix));
		ok = data && fs_write(p, data, n);
		if (data && !ok)
			say_error("Could not write %s (is the disk full?)", p);
		free(data);
	}
	zip_close(&z);
	if (ok)
		fs_mkdirs(staging);   /* a zip of only folders still makes one */

	cJSON *st = state_load(G_DIR);
	struct journal j;
	char what[200];
	snprintf(what, sizeof what, "%s %s", cm->name, cm->version);
	j_begin(&j, what);
	char folder[260] = "";
	bool off = false;
	int kept = 0;
	if (ok && im) {
		/* The files the mod wrote in its folder itself: in no zip. */
		scopy(folder, sizeof folder, im->folder);
		off = im->off;
		char base_rel[PATHN], base[PATHN];
		mod_rel(base_rel, sizeof base_rel, im);
		join(base, sizeof base, G_DIR, base_rel);
		struct strs now = { 0 }, old = { 0 };
		fs_walk(base, &now);
		cJSON *sm = state_mod(st, id);
		if (sm && im->managed)
			json_strs(cJSON_GetObjectItemCaseSensitive(sm, "files"), &old);
		for (int i = 0; i < now.n && ok; i++) {
			if (strs_has(&files, now.v[i]) || (im->managed && strs_has(&old, now.v[i])))
				continue;
			char a[PATHN], b[PATHN];
			join(a, sizeof a, base, now.v[i]);
			join(b, sizeof b, staging, now.v[i]);
			ok = fs_copy_file(a, b);
			if (!ok)
				say_error("Could not keep %s.", a);
			else
				kept++;
		}
		if (ok && im->managed) {
			for (int i = 0; i < old.n; i++)
				if (!strs_has(&files, old.v[i]))
					say("Removing %s/%s (%s %s no longer has it).", folder, old.v[i], cm->name, cm->version);
		}
		strs_free(&now);
		strs_free(&old);
		if (ok)
			ok = mod_backup_begin(im, st, &j);
	} else if (ok) {
		scopy(folder, sizeof folder, id);
		char p[PATHN];
		join(p, sizeof p, G_DIR, "mods");
		join(p, sizeof p, p, id);
		if (fs_exists(p)) {
			say_error("mods\\%s is there already and is not %s: move it away first.", id, cm->name);
			ok = false;
		}
	}
	if (!ok) {
		cJSON_Delete(j.root);
		cJSON_Delete(st);
		strs_free(&files);
		fs_remove_tree(staging);
		return false;
	}
	char from[PATHN], to[PATHN];
	snprintf(from, sizeof from, "rq-manager\\staging\\%s", id);
	snprintf(to, sizeof to, off ? "rq-manager\\off\\%s" : "mods\\%s", folder);
	j_move(&j, "p", from, to);
	state_set_mod(st, id, cm->version, folder, off, strs_json(&files));
	char zrel[300];
	snprintf(zrel, sizeof zrel, "rq-manager\\downloads\\%s", cm->zip.name);
	j_cleanup(&j, zrel);
	step_what("Putting %s %s in place", cm->name, cm->version);
	ok = j_run(&j, G_DIR, st);
	if (ok) {
		if (im)
			say("%s is updated to %s%s.", cm->name, cm->version, kept ? " (the files it wrote itself kept)" : "");
		else
			say("%s %s is installed.", cm->name, cm->version);
	}
	strs_free(&files);
	return ok;
}

static bool act_mod_off_on(const char *id, bool to_off)
{
	const struct inst_mod *im = game_mod(&cur, id);
	if (!im || im->off == to_off) {
		say_error("%s is not %s.", id, to_off ? "on" : "off");
		return false;
	}
	char from[PATHN], to[PATHN], p[PATHN];
	mod_rel(from, sizeof from, im);
	snprintf(to, sizeof to, to_off ? "rq-manager\\off\\%s" : "mods\\%s", im->folder);
	join(p, sizeof p, G_DIR, to);
	if (fs_exists(p)) {
		say_error("%s is there already: move it away first.", to);
		return false;
	}
	cJSON *st = state_load(G_DIR);
	cJSON *sm = state_mod(st, id);
	cJSON *files = sm && im->managed ? cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(sm, "files"), true) : NULL;
	state_set_mod(st, id, im->version, im->folder, to_off, files);
	struct journal j;
	char what[200];
	snprintf(what, sizeof what, "%s %s", im->name, to_off ? "off" : "on");
	j_begin(&j, what);
	j_move(&j, "p", from, to);
	bool ok = j_run(&j, G_DIR, st);
	if (ok)
		say("%s is %s.", im->name, to_off ? "off" : "on");
	return ok;
}

static bool act_mod_remove(const char *id)
{
	const struct inst_mod *im = game_mod(&cur, id);
	if (!im) {
		say_error("%s is not installed.", id);
		return false;
	}
	cJSON *st = state_load(G_DIR);
	struct journal j;
	char what[200];
	snprintf(what, sizeof what, "Removing %s", im->name);
	j_begin(&j, what);
	if (!mod_backup_begin(im, st, &j)) {
		cJSON_Delete(j.root);
		cJSON_Delete(st);
		return false;
	}
	cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(st, "mods"), id);
	bool ok = j_run(&j, G_DIR, st);
	if (ok)
		say("%s is removed (kept for Back to the last version).", im->name);
	return ok;
}

static bool act_mod_restore(const char *id)
{
	char bj[PATHN], rel[300];
	snprintf(rel, sizeof rel, "backup\\%s.json", id);
	mgr_path(bj, sizeof bj, G_DIR, rel);
	cJSON *b = read_json(bj);
	cJSON *ver = cJSON_GetObjectItemCaseSensitive(b, "version"), *folder = cJSON_GetObjectItemCaseSensitive(b, "folder");
	cJSON *name = cJSON_GetObjectItemCaseSensitive(b, "name");
	char bdir[PATHN];
	snprintf(rel, sizeof rel, "backup\\%s", id);
	mgr_path(bdir, sizeof bdir, G_DIR, rel);
	if (!cJSON_IsString(ver) || !cJSON_IsString(folder) || !safe_name(folder->valuestring) || !fs_is_dir(bdir)) {
		say_error("There is no earlier version of %s to put back.", id);
		cJSON_Delete(b);
		return false;
	}
	bool off = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b, "off"));
	const struct inst_mod *im = game_mod(&cur, id);
	struct journal j;
	char what[200];
	snprintf(what, sizeof what, "%s back to %s", cJSON_IsString(name) ? name->valuestring : id, ver->valuestring);
	j_begin(&j, what);
	if (im) {
		char from[PATHN], to[PATHN];
		mod_rel(from, sizeof from, im);
		snprintf(to, sizeof to, "rq-manager\\trash\\%s", id);
		j_move(&j, "b", from, to);
	}
	char from[PATHN], to[PATHN], p[PATHN];
	snprintf(from, sizeof from, "rq-manager\\backup\\%s", id);
	snprintf(to, sizeof to, off ? "rq-manager\\off\\%s" : "mods\\%s", folder->valuestring);
	join(p, sizeof p, G_DIR, to);
	if (fs_exists(p) && !(im && !strcmp(im->folder, folder->valuestring) && im->off == off)) {
		say_error("%s is there already and is another mod: move it away first.", to);
		cJSON_Delete(j.root);
		cJSON_Delete(b);
		return false;
	}
	j_move(&j, "p", from, to);
	cJSON *st = state_load(G_DIR);
	cJSON *files = cJSON_GetObjectItemCaseSensitive(b, "files");
	state_set_mod(st, id, ver->valuestring, folder->valuestring, off, cJSON_IsArray(files) ? cJSON_Duplicate(files, true) : NULL);
	char brel[300];
	snprintf(brel, sizeof brel, "rq-manager\\backup\\%s.json", id);
	j_cleanup(&j, brel);
	j_cleanup(&j, "rq-manager\\trash");
	char done[300];
	snprintf(done, sizeof done, "%s %s is back.", cJSON_IsString(name) ? name->valuestring : id, ver->valuestring);
	cJSON_Delete(b);
	bool ok = j_run(&j, G_DIR, st);
	if (ok)
		say("%s", done);
	return ok;
}

static bool act_mod_fix(const char *outer)
{
	const struct nested *n = NULL;
	for (int k = 0; k < cur.nnested; k++)
		if (!strcmp(cur.nested[k].folder, outer))
			n = &cur.nested[k];
	if (!n || !n->fixable) {
		say_error("mods\\%s cannot be moved up by the Manager.", outer);
		return false;
	}
	char dir[PATHN];
	join(dir, sizeof dir, G_DIR, "mods");
	join(dir, sizeof dir, dir, outer);
	/* The one folder inside. */
	struct strs inner = { 0 };
	fs_walk(dir, &inner);
	char inner_name[260] = "";
	if (inner.n) {
		scopy(inner_name, sizeof inner_name, inner.v[0]);
		char *s = strchr(inner_name, '/');
		if (s)
			*s = 0;
	}
	strs_free(&inner);
	const char *target = n->id[0] && !strcmp(inner_name, n->id) ? n->id : outer;
	char from[PATHN], to[PATHN], mid[PATHN], p[PATHN];
	snprintf(from, sizeof from, "mods\\%s", outer);
	snprintf(mid, sizeof mid, "rq-manager\\trash\\nested-%s", outer);
	snprintf(to, sizeof to, "mods\\%s", target);
	if (strcmp(target, outer)) {
		join(p, sizeof p, G_DIR, to);
		if (fs_exists(p)) {
			say_error("%s is there already: move it away first.", to);
			return false;
		}
	}
	struct journal j;
	j_begin(&j, "Moving a mod up one folder");
	j_move(&j, "p", from, mid);
	char inner_rel[PATHN];
	snprintf(inner_rel, sizeof inner_rel, "%s\\%s", mid, inner_name);
	j_move(&j, "p", inner_rel, to);
	j_cleanup(&j, "rq-manager\\trash");
	bool ok = j_run(&j, G_DIR, state_load(G_DIR));
	if (ok)
		say("mods\\%s holds the mod's files now.", target);
	return ok;
}

static bool act_save_copy(void)
{
	if (!fs_is_dir(cur.save_home)) {
		say("No saves yet (%s): nothing to copy.", cur.save_home);
		return true;
	}
	char t[40], rel[300], dst[PATHN];
	stamp(t, sizeof t, true);
	const char *base = strrchr(cur.save_home, '\\');
	snprintf(rel, sizeof rel, "save-copies\\%s\\%s", t, base ? base + 1 : "saves");
	mgr_path(dst, sizeof dst, G_DIR, rel);
	step_what("Copying the save folder");
	if (!fs_copy_tree(cur.save_home, dst)) {
		say_error("Could not copy the save folder %s to %s.", cur.save_home, dst);
		return false;
	}
	char size[32];
	say("The save folder is copied to %s (%s).", dst, human_size(fs_tree_size(dst), size, sizeof size));
	return true;
}

bool plan_run(const struct plan *p, const struct game *g, const struct catalog *c, struct progress *pr)
{
	G_DIR = g->dir;
	log_open(g->dir);
	say("== %s (RQ Manager %s) ==", p->title, MANAGER_VERSION);
	if (p->errors.n) {
		for (int i = 0; i < p->errors.n; i++)
			say_error("%s", p->errors.v[i]);
		return false;
	}
	/* Held from the first look at the folder to the step's end. */
	if (!folder_hold(g->dir))
		return false;
	game_scan(&cur, g->dir);
	if (cur.running[0]) {
		say_error("%s runs from this folder: close it first.", cur.running);
		folder_let_go();
		return false;
	}
	bool ok = true;
	if (p->offer_save_copy && p->save_copy)
		ok = act_save_copy();
	for (int i = 0; ok && i < p->n; i++) {
		const struct action *a = &p->a[i];
		game_scan(&cur, g->dir);
		switch (a->kind) {
		case ACT_SAVE_COPY: ok = act_save_copy(); break;
		case ACT_RQMOD_PUT: ok = act_rqmod_put(c, pr); break;
		case ACT_RQMOD_REMOVE: ok = act_rqmod_remove(); break;
		case ACT_RQMOD_RESTORE: ok = act_rqmod_restore(); break;
		case ACT_MOD_PUT: ok = act_mod_put(c, a->id, pr); break;
		case ACT_MOD_OFF: ok = act_mod_off_on(a->id, true); break;
		case ACT_MOD_ON: ok = act_mod_off_on(a->id, false); break;
		case ACT_MOD_REMOVE: ok = act_mod_remove(a->id); break;
		case ACT_MOD_RESTORE: ok = act_mod_restore(a->id); break;
		case ACT_MOD_FIX: ok = act_mod_fix(a->id); break;
		}
	}
	char dl[PATHN];
	mgr_path(dl, sizeof dl, g->dir, "downloads");
	fs_remove_tree(dl);
	/* Left empty by the moves. */
	static const char *const empty[] = { "staging", "trash" };
	for (size_t i = 0; i < sizeof empty / sizeof empty[0]; i++) {
		mgr_path(dl, sizeof dl, g->dir, empty[i]);
		if (fs_is_dir(dl) && fs_dir_empty(dl))
			fs_remove_tree(dl);
	}
	folder_let_go();
	if (ok)
		say("Done. %s", plan_after(p->req));
	else
		say("Stopped: %s", last_error());
	return ok;
}

/* ================================================================ its own update ========== */

bool self_update(const struct catalog *c, struct progress *pr, const char *game)
{
	(void)game;
	const struct release *m = &c->manager;
	if (!m->present || version_cmp(m->version, MANAGER_VERSION) <= 0) {
		say_error("No newer RQ Manager in the catalog.");
		return false;
	}
	char exe[PATHN], zpath[PATHN], rel[300];
	if (!win_exe_path(exe, sizeof exe))
		return false;
	snprintf(rel, sizeof rel, "downloads\\%s", m->zip.name);
	if (!app_data_path(zpath, sizeof zpath, rel))
		return false;
	step_what("Downloading RQ Manager %s", m->version);
	char size[32], host[200];
	say("Downloading %s (%s) from %s.", m->zip.name, human_size(m->zip.size, size, sizeof size),
	    url_host(m->zip.url, host, sizeof host));
	log_note("From %s", m->zip.url);
	if (!net_get(m->zip.url, NULL, NULL, zpath, pr))
		return false;
	char sha[65];
	if (fs_size(zpath) != m->zip.size || !sha256_file(zpath, sha) || strcmp(sha, m->zip.sha256)) {
		say_error("%s does not match the catalog's size and SHA-256: not used.", m->zip.name);
		fs_remove_file(zpath);
		return false;
	}
	struct zip z;
	if (!zip_open(&z, zpath))
		return false;
	/* The release zip holds it in its folder "RQ Manager"; at the root is taken too. */
	int i = zip_find(&z, MANAGER_ZIP_DIR "/" APP_EXE ".exe");
	if (i < 0)
		i = zip_find(&z, APP_EXE ".exe");
	size_t n = 0;
	uint8_t *data = i >= 0 ? zip_read(&z, i, &n) : NULL;
	zip_close(&z);
	fs_remove_file(zpath);
	if (!data || n < 1024 || data[0] != 'M' || data[1] != 'Z') {
		say_error("The zip holds no " APP_EXE ".exe.");
		free(data);
		return false;
	}
	char nw[PATHN + 8], old[PATHN + 8];
	snprintf(nw, sizeof nw, "%s.new", exe);
	snprintf(old, sizeof old, "%s.old", exe);
	bool ok = fs_write(nw, data, n);
	free(data);
	if (!ok) {
		say_error("Could not write %s.", nw);
		return false;
	}
	fs_remove_file(old);
	/* Windows lets a running program's file be renamed, not written. */
	if (!fs_move(exe, old)) {
		say_error("Could not rename %s.", exe);
		fs_remove_file(nw);
		return false;
	}
	if (!fs_move(nw, exe)) {
		say_error("Could not put the new %s in place.", exe);
		fs_move(old, exe);
		return false;
	}
	say("RQ Manager %s is in place; it starts now.", m->version);
	return true;
}

void self_update_cleanup(void)
{
	char exe[PATHN], old[PATHN + 8];
	if (!win_exe_path(exe, sizeof exe))
		return;
	snprintf(old, sizeof old, "%s.old", exe);
	for (int i = 0; i < 30 && fs_exists(old); i++) {
		if (fs_remove_file(old))
			break;
		Sleep(100);
	}
}
