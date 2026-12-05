/* The window: a bar for the Manager's own update and the catalog's state, then two pages.
 *   RQ MOD: the game folder, RQ MOD itself (install, update, Play, back to the last version,
 *           remove, a desktop shortcut), a summary of the mods, the saves.
 *   Mods:   the catalog's mods and the installed ones in one list (search, tags, a filter), the
 *           selected mod's details and buttons.
 * A step asks first when it does more than was asked (a dependency, a conflict, RQ MOD first),
 * removes something or touches a "stays" mod; it runs on a thread of its own behind a progress
 * window, then shows its report. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "manager.h"
#include "gui.h"

float g_scale = 1;

static struct game G;
static struct catalog C, C_new;
static char cat_source[PATHN];   /* --catalog, or "" for the site */
static int want_page = -1;
static char selected[IDN + 16];  /* a mod's id, or "nested:<folder>" */
static char search[128];
static bool tag_on[16];
static int show = 0;             /* 0 all, 1 installed, 2 updates, 3 not installed */
static struct plan P;
static bool ask_open, report_open;
static char *report;
static bool report_ok;
static char note[400];
static double note_until;
static bool demo_progress;       /* --shot of the progress window */

enum job { JOB_NONE, JOB_CATALOG, JOB_PLAN, JOB_SELF };
static volatile enum job job;
static HANDLE job_thread;
static int cat_reads;            /* the catalog's reads, for rq-manager\updates.json */

static void notice(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(note, sizeof note, fmt, ap);
	va_end(ap);
	note_until = igGetTime() + 6;
}

static unsigned __stdcall job_main(void *arg)
{
	(void)arg;
	bool ok = false;
	switch (job) {
	case JOB_CATALOG: ok = catalog_load(&C_new, cat_source[0] ? cat_source : NULL); break;
	case JOB_PLAN: ok = plan_run(&P, &G, &C, &S.pr); break;
	case JOB_SELF: ok = self_update(&C, &S.pr, G.dir); break;
	default: break;
	}
	S.ok = ok;
	S.done = 1;
	return 0;
}

static void start_job(enum job j)
{
	S.done = 0;
	S.ok = 0;
	S.pr.got = S.pr.total = 0;
	S.pr.cancel = 0;
	S.what[0] = 0;
	S.running = 1;
	report_clear();
	job = j;
	job_thread = (HANDLE)_beginthreadex(NULL, 0, job_main, NULL, 0, NULL);
	if (!job_thread) {
		job_main(NULL);
	}
}

bool ui_busy(void)
{
	return job != JOB_NONE;
}

static void rescan(void)
{
	if (G.dir[0])
		game_scan(&G, G.dir);
}

/* While another Manager changes the folder, it is looked at again each second, so its end shows
 * here (and a step it left stopped is finished by the scan). */
static void look_again(void)
{
	static double next;
	if (!G.busy || job != JOB_NONE || igGetTime() < next)
		return;
	next = igGetTime() + 1;
	void *h;
	enum folder_lock l = folder_try(G.dir, &h);
	folder_release(h);
	if (l != LOCK_OTHER)
		rescan();
}

static void finish_job(void)
{
	if (job_thread) {
		WaitForSingleObject(job_thread, INFINITE);
		CloseHandle(job_thread);
		job_thread = NULL;
	}
	enum job j = job;
	job = JOB_NONE;
	S.running = 0;
	if (j == JOB_CATALOG) {
		catalog_free(&C);
		C = C_new;
		memset(&C_new, 0, sizeof C_new);
		cat_reads++;
		return;
	}
	free(report);
	report = report_text();
	report_ok = S.ok;
	if (j == JOB_SELF && S.ok) {
		char args[PATHN + 64] = "";
		if (G.dir[0])
			snprintf(args, sizeof args, "--game \"%s\"", G.dir);
		if (cat_source[0]) {
			size_t n = strlen(args);
			snprintf(args + n, sizeof args - n, " --catalog \"%s\"", cat_source);
		}
		if (win_relaunch(args))
			exit(0);
	}
	rescan();
	report_open = true;
}

void ui_init(const char *game, const char *catalog_source, const char *select, int page)
{
	scopy(cat_source, sizeof cat_source, catalog_source ? catalog_source : "");
	if (game && game[0]) {
		game_scan(&G, game);
		if (G.ok && !g_cli)
			settings_remember_game(G.dir);
	}
	if (select) {
		if (!strcmp(select, "progress"))
			demo_progress = true;
		else
			scopy(selected, sizeof selected, select);
	}
	want_page = page;
	start_job(JOB_CATALOG);
}

/* ---- helpers ---- */

static const ImVec4_c GREEN = { 0.45f, 0.85f, 0.45f, 1 }, YELLOW = { 1.0f, 0.82f, 0.35f, 1 },
                      RED = { 1.0f, 0.45f, 0.40f, 1 }, ORANGE = { 1.0f, 0.62f, 0.30f, 1 },
                      DIM = { 0.62f, 0.62f, 0.66f, 1 }, BLUE = { 0.55f, 0.75f, 1.0f, 1 };

/* --shot --click LABEL: where the button with that label was last drawn, for the clicks main.c sends. */
static const char *click_label;
static bool click_found;
static ImVec2_c click_at;

void ui_click_target(const char *label)
{
	click_label = label;
	click_found = false;
}

bool ui_click_spot(float *x, float *y)
{
	if (!click_found)
		return false;
	*x = click_at.x;
	*y = click_at.y;
	return true;
}

/* --shot: what the window ends on, for tests (one JSON line on stdout): the game folder it holds,
 * RQ MOD's version there, and the last step's report. */
char *ui_shot_state(void)
{
	cJSON *o = cJSON_CreateObject();
	cJSON_AddStringToObject(o, "game", G.dir);
	cJSON_AddStringToObject(o, "rqmod", G.rqmod ? G.rqmod_version : "");
	cJSON_AddStringToObject(o, "report", report ? report : "");
	cJSON_AddBoolToObject(o, "report_ok", report && report_ok);
	char *s = cJSON_PrintUnformatted(o);
	cJSON_Delete(o);
	return s;
}

static void click_spot(const char *label)
{
	if (!click_label || strcmp(click_label, label))
		return;
	ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
	click_at = v2((a.x + b.x) / 2, (a.y + b.y) / 2);
	click_found = true;
}

static bool button(const char *label, bool enabled, const char *tip)
{
	igBeginDisabled(!enabled);
	bool hit = igButton(label, v2(0, 0));
	igEndDisabled();
	click_spot(label);
	if (tip && igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		igSetTooltip("%s", tip);
	return hit && enabled;
}

static bool can_change(void)
{
	return G.ok && G.writable && !G.running[0] && !G.busy && job == JOB_NONE;
}

static const char *why_not(void)
{
	static char buf[300];
	if (!G.ok)
		return "Pick the game's folder first.";
	if (!G.writable)
		return "The Manager cannot write in this folder.";
	if (G.running[0]) {
		snprintf(buf, sizeof buf, "%s runs from this folder: close it first.", G.running);
		return buf;
	}
	if (G.busy)
		return "Another RQ Manager is changing this folder: wait for it to finish.";
	return NULL;
}

/* Plan a step; ask when it does more than was asked, removes something or touches the save. */
static void request(enum req r, const char *id)
{
	const char *ids[1] = { id };
	plan_make(&P, &G, &C, r, ids, id ? 1 : 0);
	bool ask = P.errors.n || P.asks.n || P.offer_save_copy || r == REQ_RQMOD_REMOVE || r == REQ_REMOVE ||
	           r == REQ_RQMOD_RESTORE || r == REQ_RESTORE || r == REQ_UPDATE_ALL || P.n > 1;
	if (ask)
		ask_open = true;
	else
		start_job(JOB_PLAN);
}

void ui_pick_game(void)
{
	char dir[PATHN];
	while (win_pick_folder("Pick Rance Quest Magnum's folder (the one with RanceQuest.exe)", dir, sizeof dir)) {
		char why[400];
		if (game_dir_check(dir, why, sizeof why)) {
			game_scan(&G, dir);
			settings_remember_game(G.dir);
			return;
		}
		win_message(APP_NAME, why);
	}
}

static bool str_icontains(const char *hay, const char *needle)
{
	if (!needle[0])
		return true;
	size_t n = strlen(needle);
	for (const char *h = hay; *h; h++)
		if (!_strnicmp(h, needle, n))
			return true;
	return false;
}

/* ---- the rows of the Mods page ---- */

struct row {
	char id[IDN];
	char folder[260];   /* a nested one */
	const struct cat_mod *cm;
	const struct inst_mod *im;
	const struct backup *bk;
	const struct nested *nest;
	const char *name;
	const char *state;
	ImVec4_c color;
	bool update;
};
static struct row rows[MAX_MODS * 2 + 32];
static int nrows;

static void row_state(struct row *r)
{
	if (r->nest) {
		r->state = "One folder too deep";
		r->color = RED;
	} else if (r->im && r->im->dup) {
		r->state = "Two folders, one id";
		r->color = RED;
	} else if (r->im && r->cm && version_cmp(r->im->version, r->cm->version) < 0) {
		r->state = r->im->off ? "Off, update available" : "Update available";
		r->color = YELLOW;
		r->update = true;
	} else if (r->im && r->im->off) {
		r->state = "Off";
		r->color = DIM;
	} else if (r->im && !r->cm) {
		r->state = "Not in the catalog";
		r->color = ORANGE;
	} else if (r->im && !r->im->known) {
		r->state = "Installed by hand";
		r->color = GREEN;
	} else if (r->im) {
		r->state = "Installed";
		r->color = GREEN;
	} else if (r->bk) {
		r->state = "Removed (can go back)";
		r->color = DIM;
	} else {
		r->state = "Not installed";
		r->color = DIM;
	}
}

static int row_cmp(const void *a, const void *b)
{
	return _stricmp(((const struct row *)a)->name, ((const struct row *)b)->name);
}

static void build_rows(void)
{
	nrows = 0;
	for (int i = 0; i < C.nmods; i++) {
		struct row *r = &rows[nrows++];
		memset(r, 0, sizeof *r);
		scopy(r->id, sizeof r->id, C.mods[i].id);
		r->cm = &C.mods[i];
	}
	for (int i = 0; i < G.nmods; i++) {
		const struct inst_mod *m = &G.mods[i];
		struct row *r = NULL;
		for (int k = 0; k < nrows; k++)
			if (!strcmp(rows[k].id, m->id) && !rows[k].im)
				r = &rows[k];
		if (!r) {
			/* Two folders with one id each get a row. */
			bool seen = false;
			for (int k = 0; k < nrows; k++)
				if (!strcmp(rows[k].id, m->id) && rows[k].im && !strcmp(rows[k].im->folder, m->folder))
					seen = true;
			if (seen)
				continue;
			r = &rows[nrows++];
			memset(r, 0, sizeof *r);
			scopy(r->id, sizeof r->id, m->id);
			r->cm = catalog_mod(&C, m->id);
		}
		r->im = m;
	}
	for (int i = 0; i < G.nbackups; i++) {
		struct row *r = NULL;
		for (int k = 0; k < nrows; k++)
			if (!strcmp(rows[k].id, G.backups[i].id))
				r = &rows[k];
		if (!r) {
			r = &rows[nrows++];
			memset(r, 0, sizeof *r);
			scopy(r->id, sizeof r->id, G.backups[i].id);
		}
		r->bk = &G.backups[i];
	}
	for (int i = 0; i < G.nnested; i++) {
		struct row *r = &rows[nrows++];
		memset(r, 0, sizeof *r);
		snprintf(r->id, sizeof r->id, "%s", G.nested[i].id[0] ? G.nested[i].id : G.nested[i].folder);
		scopy(r->folder, sizeof r->folder, G.nested[i].folder);
		r->nest = &G.nested[i];
		r->cm = G.nested[i].id[0] ? catalog_mod(&C, G.nested[i].id) : NULL;
	}
	for (int i = 0; i < nrows; i++) {
		struct row *r = &rows[i];
		r->name = r->cm ? r->cm->name : r->im ? r->im->name : r->bk ? r->bk->name : r->id;
		row_state(r);
	}
	qsort(rows, nrows, sizeof rows[0], row_cmp);
}

static void row_key(const struct row *r, char *out, size_t n)
{
	if (r->nest)
		snprintf(out, n, "nested:%s", r->folder);
	else if (r->im && r->im->dup)
		snprintf(out, n, "%s:%s", r->id, r->im->folder);
	else
		scopy(out, n, r->id);
}

static bool row_shown(const struct row *r)
{
	if (search[0] && !str_icontains(r->name, search) && !str_icontains(r->id, search) &&
	    !(r->cm && str_icontains(r->cm->description, search)))
		return false;
	bool any_tag = false, match = false;
	for (int t = 0; all_tags[t]; t++) {
		if (!tag_on[t])
			continue;
		any_tag = true;
		for (int k = 0; r->cm && k < r->cm->ntags; k++)
			if (!strcmp(r->cm->tags[k], all_tags[t]))
				match = true;
	}
	if (any_tag && !match)
		return false;
	switch (show) {
	case 1: return r->im != NULL;
	case 2: return r->update;
	case 3: return !r->im && !r->nest;
	}
	return true;
}

/* ---- the bars ---- */

static void top_bars(void)
{
	if (C.manager.present && version_cmp(C.manager.version, MANAGER_VERSION) > 0) {
		igPushStyleColor_Vec4(ImGuiCol_ChildBg, v4(0.30f, 0.24f, 0.08f, 1));
		igBeginChild_Str("upd", v2(0, igGetFrameHeightWithSpacing() + S(10)), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
		igSetCursorPosY(igGetCursorPosY() + S(5));
		igSetCursorPosX(S(8));
		igAlignTextToFramePadding();
		igTextColored(YELLOW, "RQ Manager %s is out (you have %s).", C.manager.version, MANAGER_VERSION);
		igSameLine(0, S(12));
		if (button("Update RQ Manager", job == JOB_NONE, "Downloads it, checks it against the catalog, puts it in place of this one and starts it."))
			start_job(JOB_SELF);
		igSameLine(0, S(8));
		if (C.manager.notes[0] && button("What's new", true, C.manager.notes))
			win_open(C.manager.notes);
		igEndChild();
		igPopStyleColor(1);
	}
	if (job == JOB_CATALOG) {
		igTextColored(DIM, "Reading the catalog...");
	} else if (!C.loaded || C.from_cache || C.error[0]) {
		igPushTextWrapPos(igGetContentRegionAvail().x - S(120));
		igTextColored(C.loaded ? ORANGE : RED, "%s", C.error[0] ? C.error : "No catalog.");
		igPopTextWrapPos();
		igSameLine(0, S(10));
		if (button("Try again", job == JOB_NONE, NULL))
			start_job(JOB_CATALOG);
	}
	if (G.interrupted[0]) {
		igPushTextWrapPos(0);
		igTextColored(G.stuck ? RED : BLUE, "%s", G.interrupted);
		igPopTextWrapPos();
	}
}

/* ---- the RQ MOD page ---- */

static void page_rqmod(void)
{
	igSeparatorText("Game folder");
	if (!G.dir[0]) {
		igTextWrapped("Pick Rance Quest Magnum's folder: the one with RanceQuest.exe in it.");
	} else {
		igTextWrapped("%s", G.dir);
		if (!G.ok)
			igTextColored(RED, "%s", G.why);
		else
			igTextColored(GREEN, "Rance Quest Magnum");
		if (G.ok && !G.writable)
			igTextColored(RED, "The Manager cannot write here. RQ MOD writes its logs and saves in this folder too: "
			              "move the game to a folder of yours (such as C:\\Games) and pick it again.");
		if (G.running[0])
			igTextColored(ORANGE, "%s runs from this folder: close it before changing anything.", G.running);
		if (G.busy)
			igTextColored(ORANGE, "Another RQ Manager is changing this folder: this one waits for it to finish.");
	}
	if (button("Change folder...", job == JOB_NONE, NULL))
		ui_pick_game();
	igSameLine(0, S(8));
	if (button("Open folder", G.ok, NULL))
		win_open(G.dir);
	char games[8][PATHN];
	int ng = settings_games(games, 8);
	if (ng > 1) {
		igSameLine(0, S(8));
		igSetNextItemWidth(S(260));
		if (igBeginCombo("##games", "Other game folders", 0)) {
			for (int i = 0; i < ng; i++)
				if (_stricmp(games[i], G.dir) && igSelectable_Bool(games[i], false, 0, v2(0, 0))) {
					game_scan(&G, games[i]);
					if (G.ok)
						settings_remember_game(G.dir);
				}
			igEndCombo();
		}
	}
	if (!G.ok)
		return;

	igSeparatorText("RQ MOD");
	const struct release *e = &C.engine;
	char size[32];
	if (!G.rqmod) {
		igText("Not installed.");
		if (e->present)
			igTextColored(DIM, "The catalog's release: %s%s%s%s, %s.", e->version, e->stage[0] ? " (" : "", e->stage,
			              e->stage[0] ? ")" : "", human_size(e->zip.size, size, sizeof size));
		if (button("Install RQ MOD", can_change() && e->present, why_not()))
			request(REQ_RQMOD_INSTALL, NULL);
	} else {
		igText("Installed: %s", G.rqmod_version);
		if (!G.rqmod_managed) {
			igSameLine(0, S(8));
			igTextColored(DIM, "(installed by hand)");
		}
		bool newer = e->present && version_cmp(G.rqmod_version, e->version) < 0;
		if (newer) {
			igTextColored(YELLOW, "Update available: %s%s%s%s, %s.", e->version, e->stage[0] ? " (" : "", e->stage,
			              e->stage[0] ? ")" : "", human_size(e->zip.size, size, sizeof size));
			if (button("Update RQ MOD", can_change(), why_not()))
				request(REQ_RQMOD_INSTALL, NULL);
			igSameLine(0, S(8));
		} else if (e->present) {
			igTextColored(GREEN, "Up to date.");
			if (!G.rqmod_managed && !version_cmp(G.rqmod_version, e->version)) {
				if (button("Install again with the Manager", can_change(),
				           "Writes the same release over it, so the Manager knows RQ MOD's files and can update or remove it later."))
					request(REQ_RQMOD_INSTALL, NULL);
				igSameLine(0, S(8));
			}
		}
		char exe[PATHN], dir[PATHN];
		join(dir, sizeof dir, G.dir, "xsystem4");
		join(exe, sizeof exe, dir, "xsystem4.exe");
		if (button("Play", job == JOB_NONE && !G.running[0], "Starts xsystem4\\xsystem4.exe."))
			if (!win_start(exe, dir, NULL))
				notice("Could not start %s.", exe);
		igSameLine(0, S(8));
		if (button("Desktop shortcut", true, "Makes a shortcut on your desktop that starts the game with RQ MOD.")) {
			char made[PATHN];
			if (win_shortcut(exe, dir, "Rance Quest Magnum (RQ MOD)", made, sizeof made))
				notice("Made %s.", made);
			else
				notice("Could not make the shortcut.");
		}
		igSameLine(0, S(8));
		if (e->notes[0] && button("Release notes", true, e->notes))
			win_open(e->notes);
		if (G.engine_backup) {
			char label[80];
			snprintf(label, sizeof label, "Back to %s", G.engine_backup_version);
			if (button(label, can_change(), "Puts back RQ MOD as it was before the Manager's last change to it."))
				request(REQ_RQMOD_RESTORE, NULL);
			igSameLine(0, S(8));
		}
		if (button("Remove RQ MOD", can_change() && G.rqmod_managed,
		           G.rqmod_managed ? "Removes the files RQ MOD's zip put here. The game's own files, mods, logs and your saves stay."
		                           : "Installed by hand: install it again with the Manager first, so it knows RQ MOD's files."))
			request(REQ_RQMOD_REMOVE, NULL);
	}

	igSeparatorText("Mods");
	int on = 0, off = 0, upd = 0;
	for (int i = 0; i < G.nmods; i++) {
		if (G.mods[i].off)
			off++;
		else
			on++;
		const struct cat_mod *cm = catalog_mod(&C, G.mods[i].id);
		if (cm && version_cmp(G.mods[i].version, cm->version) < 0)
			upd++;
	}
	igText("%d installed: %d on, %d off.", on + off, on, off);
	if (C.loaded)
		igTextColored(upd ? YELLOW : DIM, upd == 1 ? "1 update available." : upd ? "%d updates available." : "No updates.", upd);
	if (G.nnested)
		igTextColored(RED, "%d mod folder%s one level too deep: see the Mods page.", G.nnested, G.nnested == 1 ? " is" : "s are");
	bool rq_upd = G.rqmod && C.engine.present && version_cmp(G.rqmod_version, C.engine.version) < 0;
	if (button("Update all", can_change() && (upd || rq_upd), why_not()))
		request(REQ_UPDATE_ALL, NULL);
	igSameLine(0, S(8));
	if (button("Go to the mods", true, NULL))
		want_page = 1;

	igSeparatorText("Saves");
	igTextWrapped("Your saves: %s", G.save_home);
	igTextColored(DIM, "The Manager never writes or removes them. Before a mod that leaves things in the save is "
	              "installed or removed, it offers to copy them.");
	if (button("Open the save folder", fs_is_dir(G.save_home), NULL))
		win_open(G.save_home);
	char copies[PATHN];
	mgr_path(copies, sizeof copies, G.dir, "save-copies");
	if (fs_is_dir(copies) && !fs_dir_empty(copies)) {
		igSameLine(0, S(8));
		char label[80];
		snprintf(label, sizeof label, "Open the copies (%s)", human_size(fs_tree_size(copies), size, sizeof size));
		if (button(label, true, copies))
			win_open(copies);
	}
}

/* ---- the Mods page ---- */

static void details(const struct row *r)
{
	const struct cat_mod *cm = r->cm;
	const struct inst_mod *im = r->im;
	igTextColored(v4(1, 1, 1, 1), "%s", r->name);
	igSameLine(0, S(10));
	igTextColored(r->color, "%s", r->state);
	if (cm && cm->author[0])
		igTextColored(DIM, "by %s", cm->author);
	igSpacing();
	if (r->nest) {
		igTextWrapped("mods\\%s holds the mod's folder inside another folder, so the game does not load it "
		              "(the mod.json must be right inside mods\\<folder>).", r->folder);
		if (!r->nest->fixable)
			igTextColored(ORANGE, "The outer folder holds more than the mod's folder: move the mod's folder up by hand.");
		if (button("Move it up", can_change() && r->nest->fixable, why_not()))
			request(REQ_FIX, r->folder);
		return;
	}
	if (cm && cm->description[0])
		igTextWrapped("%s", cm->description);
	igSpacing();
	if (im)
		igText("Installed: %s%s", im->version, im->off ? " (off)" : "");
	if (cm)
		igText("In the catalog: %s%s%s", cm->version, cm->published[0] ? ", " : "", cm->published);
	if (r->bk)
		igTextColored(DIM, "Kept: %s (Back to %s puts it back)", r->bk->version, r->bk->version);
	const char *loader = cm ? cm->loader : im ? im->loader : "";
	if (loader[0]) {
		bool old = G.rqmod && version_cmp(G.rqmod_version, loader) < 0;
		igTextColored(old ? ORANGE : DIM, "Needs RQ MOD %s or newer%s", loader, old ? " (yours is older: it is updated with it)" : "");
	}
	if (cm && cm->ntags) {
		char tags[400] = "";
		for (int i = 0; i < cm->ntags; i++) {
			size_t n = strlen(tags);
			snprintf(tags + n, sizeof tags - n, "%s%s", i ? ", " : "", cm->tags[i]);
		}
		igTextColored(DIM, "Tags: %s", tags);
	}
	int nd = cm ? cm->ndeps : im ? im->ndeps : 0, nc = cm ? cm->nconflicts : im ? im->nconflicts : 0;
	for (int i = 0; i < nd; i++)
		igTextColored(DIM, "Needs the mod %s", cm ? cm->deps[i] : im->deps[i]);
	for (int i = 0; i < nc; i++)
		igTextColored(DIM, "Conflicts with %s", cm ? cm->conflicts[i] : im->conflicts[i]);
	if (cm) {
		if (!strcmp(cm->save, "stays"))
			igTextColored(ORANGE, "Leaves things in your save: they stay after the mod is removed.");
		else
			igTextColored(DIM, "Changes nothing in your save that stays after it is removed.");
	}
	if (im && !cm)
		igTextColored(ORANGE, "Not in the catalog: the Manager can turn it off and on and remove it, never update it.");
	if (im && cm && !im->known)
		igTextColored(DIM, "Installed by hand: an update keeps every file the new zip does not have.");
	if (im && im->dup)
		igTextColored(RED, "Two folders in mods hold the id %s, so the game loads neither: remove one by hand (this one is mods\\%s).",
		              im->id, im->folder);
	igSpacing();

	bool ok = can_change();
	const char *tip = why_not();
	if (!im && cm && button("Install", ok, tip))
		request(REQ_INSTALL, cm->id);
	if (im && cm && version_cmp(im->version, cm->version) < 0) {
		char label[80];
		snprintf(label, sizeof label, "Update to %s", cm->version);
		if (button(label, ok && !im->dup, tip))
			request(REQ_UPDATE, im->id);
		igSameLine(0, S(8));
	}
	if (im && !im->off && button("Turn off", ok && !im->dup, tip ? tip : "Moves its folder to rq-manager\\off: the game no longer loads it, and its settings stay."))
		request(REQ_OFF, im->id);
	if (im && im->off && button("Turn on", ok, tip))
		request(REQ_ON, im->id);
	if (im) {
		igSameLine(0, S(8));
		if (button("Remove", ok && !im->dup, tip ? tip : "Its folder is kept as the last version, so Back to puts it back."))
			request(REQ_REMOVE, im->id);
	}
	if (r->bk) {
		if (im)
			igSameLine(0, S(8));
		char label[80];
		snprintf(label, sizeof label, "Back to %s", r->bk->version);
		if (button(label, ok && !(im && im->dup), tip))
			request(REQ_RESTORE, r->id);
	}
	if (cm && cm->repo[0] && starts_with(cm->repo, "https://github.com/")) {
		char url[700];
		snprintf(url, sizeof url, "%s/blob/%s/README.md", cm->repo, cm->tag);
		if (button("Read me", true, url))
			win_open(url);
		igSameLine(0, S(8));
		snprintf(url, sizeof url, "%s/blob/%s/CHANGELOG.md", cm->repo, cm->tag);
		if (button("Changes", true, url))
			win_open(url);
		igSameLine(0, S(8));
	}
	if (im) {
		char p[PATHN], rel[300];
		if (im->off) {
			snprintf(rel, sizeof rel, "off\\%s", im->folder);
			mgr_path(p, sizeof p, G.dir, rel);
		} else {
			join(p, sizeof p, G.dir, "mods");
			join(p, sizeof p, p, im->folder);
		}
		if (button("Open its folder", true, p))
			win_open(p);
	}
}

static void page_mods(void)
{
	if (!G.ok) {
		igTextWrapped("Pick the game's folder on the RQ MOD page first.");
		return;
	}
	build_rows();
	ImVec2_c avail = igGetContentRegionAvail();
	float left = avail.x * 0.56f;
	igBeginChild_Str("list", v2(left, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None);
	igSetNextItemWidth(S(220));
	igInputTextWithHint("##search", "Search", search, sizeof search, 0, NULL, NULL);
	igSameLine(0, S(8));
	static const char *const shows[] = { "All", "Installed", "Updates", "Not installed" };
	igSetNextItemWidth(S(140));
	if (igBeginCombo("##show", shows[show], 0)) {
		for (int i = 0; i < 4; i++)
			if (igSelectable_Bool(shows[i], show == i, 0, v2(0, 0)))
				show = i;
		igEndCombo();
	}
	int upd = 0;
	for (int i = 0; i < nrows; i++)
		if (rows[i].update)
			upd++;
	igSameLine(0, S(8));
	char label[64];
	snprintf(label, sizeof label, "Update all (%d)", upd);
	if (button(label, can_change() && upd > 0, why_not()))
		request(REQ_UPDATE_ALL, NULL);
	/* The tags, as toggles that wrap. */
	float x_max = igGetContentRegionAvail().x;
	float used = 0;
	for (int t = 0; all_tags[t]; t++) {
		float w = igCalcTextSize(all_tags[t], NULL, false, -1).x + igGetStyle()->FramePadding.x * 2;
		if (t && used + w < x_max)
			igSameLine(0, S(4));
		else
			used = 0;
		used += w + S(4);
		/* The pop follows what was pushed, not the state the click just changed. */
		bool on = tag_on[t];
		if (on)
			igPushStyleColor_Vec4(ImGuiCol_Button, *igGetStyleColorVec4(ImGuiCol_ButtonActive));
		if (igSmallButton(all_tags[t]))
			tag_on[t] = !tag_on[t];
		click_spot(all_tags[t]);
		if (on)
			igPopStyleColor(1);
	}
	igSpacing();
	ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
	if (igBeginTable("mods", 4, tf, v2(0, 0), 0)) {
		igTableSetupScrollFreeze(0, 1);
		igTableSetupColumn("Mod", ImGuiTableColumnFlags_WidthStretch, 3.0f, 0);
		igTableSetupColumn("Installed", ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
		igTableSetupColumn("Catalog", ImGuiTableColumnFlags_WidthStretch, 1.0f, 0);
		igTableSetupColumn("State", ImGuiTableColumnFlags_WidthStretch, 2.0f, 0);
		igTableHeadersRow();
		for (int i = 0; i < nrows; i++) {
			struct row *r = &rows[i];
			if (!row_shown(r))
				continue;
			char key[IDN + 280];
			row_key(r, key, sizeof key);
			igTableNextRow(0, 0);
			igTableNextColumn();
			igPushID_Str(key);
			bool sel = !strcmp(selected, key);
			if (igSelectable_Bool(r->name, sel, ImGuiSelectableFlags_SpanAllColumns, v2(0, 0)))
				scopy(selected, sizeof selected, key);
			click_spot(r->name);
			igPopID();
			igTableNextColumn();
			igTextColored(DIM, "%s", r->im ? r->im->version : "");
			igTableNextColumn();
			igTextColored(DIM, "%s", r->cm ? r->cm->version : "");
			igTableNextColumn();
			igTextColored(r->color, "%s", r->state);
		}
		igEndTable();
	}
	igEndChild();
	igSameLine(0, S(12));
	igBeginChild_Str("details", v2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None);
	const struct row *r = NULL;
	for (int i = 0; i < nrows; i++) {
		char key[IDN + 280];
		row_key(&rows[i], key, sizeof key);
		if (!strcmp(selected, key))
			r = &rows[i];
	}
	if (r)
		details(r);
	else
		igTextColored(DIM, nrows ? "Pick a mod in the list." : "No mods: the catalog is not read yet, and none is installed.");
	igEndChild();
}

/* ---- the windows over the pages ---- */

static void ask_window(void)
{
	if (ask_open) {
		igOpenPopup_Str("##ask", 0);
		ask_open = false;
	}
	ImGuiIO *io = igGetIO_Nil();
	igSetNextWindowPos(v2(io->DisplaySize.x / 2, io->DisplaySize.y / 2), ImGuiCond_Always, v2(0.5f, 0.5f));
	igSetNextWindowSize(v2(S(620), 0), ImGuiCond_Always);
	if (!igBeginPopupModal("##ask", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize))
		return;
	igTextColored(v4(1, 1, 1, 1), "%s", P.title);
	igSeparator();
	igPushTextWrapPos(S(600));
	/* igBullet and then the text: BulletText does not wrap, and a line with a path ran out of the box. */
	for (int i = 0; i < P.lines.n; i++) {
		igBullet();
		igTextUnformatted(P.lines.v[i], NULL);
	}
	if (P.asks.n) {
		igSpacing();
		igTextColored(YELLOW, "Also:");
		for (int i = 0; i < P.asks.n; i++) {
			igBullet();
			igTextColored(YELLOW, "%s", P.asks.v[i]);
		}
	}
	if (P.errors.n) {
		igSpacing();
		igTextColored(RED, "It cannot be done:");
		for (int i = 0; i < P.errors.n; i++) {
			igBullet();
			igTextColored(RED, "%s", P.errors.v[i]);
		}
	}
	if (P.offer_save_copy && !P.errors.n) {
		igSpacing();
		igCheckbox("Copy the save folder first (into rq-manager\\save-copies)", &P.save_copy);
	}
	igPopTextWrapPos();
	igSpacing();
	if (!P.errors.n) {
		bool go = igButton("Go ahead", v2(S(120), 0));
		click_spot("Go ahead");
		if (go) {
			igCloseCurrentPopup();
			start_job(JOB_PLAN);
		}
		igSameLine(0, S(8));
	}
	const char *close = P.errors.n ? "Close" : "Cancel";
	bool closed = igButton(close, v2(S(120), 0));
	click_spot(close);
	if (closed)
		igCloseCurrentPopup();
	igEndPopup();
}

static void progress_window(void)
{
	bool busy = (job == JOB_PLAN || job == JOB_SELF) || demo_progress;
	if (!busy)
		return;
	if (!igIsPopupOpen_Str("##work", 0))
		igOpenPopup_Str("##work", 0);
	ImGuiIO *io = igGetIO_Nil();
	igSetNextWindowPos(v2(io->DisplaySize.x / 2, io->DisplaySize.y / 2), ImGuiCond_Always, v2(0.5f, 0.5f));
	igSetNextWindowSize(v2(S(520), 0), ImGuiCond_Always);
	if (!igBeginPopupModal("##work", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize))
		return;
	char what[300];
	lock();
	scopy(what, sizeof what, demo_progress ? "Downloading RQ-MOD-2.59.2-windows.zip (28.3 MB)" : S.what);
	unlock();
	igTextWrapped("%s", what[0] ? what : "Working...");
	int64_t got = demo_progress ? 12345678 : S.pr.got, total = demo_progress ? 29706379 : S.pr.total;
	char overlay[64], a[32], b[32];
	if (total > 0)
		snprintf(overlay, sizeof overlay, "%s of %s", human_size(got, a, sizeof a), human_size(total, b, sizeof b));
	else
		snprintf(overlay, sizeof overlay, "%s", got ? human_size(got, a, sizeof a) : "");
	igProgressBar(total > 0 ? (float)got / (float)total : (float)(-igGetTime()), v2(-1, 0), overlay);
	if (button("Stop the download", !S.pr.cancel, "Stops a download. Once the files are being put in place, the step finishes."))
		S.pr.cancel = 1;
	if (job == JOB_NONE && !demo_progress)
		igCloseCurrentPopup();
	igEndPopup();
}

static void report_window(void)
{
	if (report_open) {
		igOpenPopup_Str("##report", 0);
		report_open = false;
	}
	ImGuiIO *io = igGetIO_Nil();
	igSetNextWindowPos(v2(io->DisplaySize.x / 2, io->DisplaySize.y / 2), ImGuiCond_Always, v2(0.5f, 0.5f));
	igSetNextWindowSize(v2(S(700), S(420)), ImGuiCond_Always);
	if (!igBeginPopupModal("##report", NULL, ImGuiWindowFlags_NoTitleBar))
		return;
	igTextColored(report_ok ? GREEN : RED, report_ok ? "Done" : "Stopped");
	if (report_ok)
		igTextColored(DIM, "%s", plan_after(P.req));
	igBeginChild_Str("text", v2(0, -igGetFrameHeightWithSpacing() - S(6)), ImGuiChildFlags_Borders, ImGuiWindowFlags_None);
	igPushTextWrapPos(0);
	igTextUnformatted(report ? report : "", NULL);
	igPopTextWrapPos();
	igEndChild();
	if (igButton("Copy", v2(S(100), 0)))
		igSetClipboardText(report ? report : "");
	igSameLine(0, S(8));
	bool closed = igButton("Close", v2(S(100), 0));
	click_spot("Close");
	if (closed)
		igCloseCurrentPopup();
	igEndPopup();
}

static void status_line(void)
{
	igSeparator();
	if (note[0] && igGetTime() < note_until) {
		igTextColored(YELLOW, "%s", note);
		return;
	}
	if (C.loaded)
		igTextColored(DIM, "RQ Manager %s  ·  the catalog of %s, %d mods%s", MANAGER_VERSION, C.generated, C.nmods,
		              C.from_cache ? " (the last one read)" : cat_source[0] ? " (a test catalog)" : "");
	else
		igTextColored(DIM, "RQ Manager %s", MANAGER_VERSION);
}

/* rq-manager\updates.json, for the game: written once for each read of the catalog and each game
 * folder the window holds. */
static void keep_updates(void)
{
	static int reads_done = -1;
	static char dir_done[PATHN];
	if (job != JOB_NONE || !C.loaded || !G.ok)
		return;
	if (reads_done == cat_reads && !strcmp(dir_done, G.dir))
		return;
	reads_done = cat_reads;
	scopy(dir_done, sizeof dir_done, G.dir);
	updates_write(G.dir, &C, NULL);
}

void ui_frame(void)
{
	if (job != JOB_NONE && S.done)
		finish_job();
	look_again();
	keep_updates();
	ImGuiIO *io = igGetIO_Nil();
	igSetNextWindowPos(v2(0, 0), ImGuiCond_Always, v2(0, 0));
	igSetNextWindowSize(io->DisplaySize, ImGuiCond_Always);
	igBegin("##root", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
	        ImGuiWindowFlags_NoBringToFrontOnFocus);
	top_bars();
	float status_h = igGetFrameHeightWithSpacing() + S(4);
	int want = want_page;
	want_page = -1;
	if (igBeginTabBar("pages", 0)) {
		if (igBeginTabItem("RQ MOD###rqmod", NULL, want == 0 ? ImGuiTabItemFlags_SetSelected : 0)) {
			igBeginChild_Str("p0", v2(0, -status_h), ImGuiChildFlags_None, ImGuiWindowFlags_None);
			page_rqmod();
			igEndChild();
			igEndTabItem();
		}
		if (igBeginTabItem("Mods###mods", NULL, want == 1 ? ImGuiTabItemFlags_SetSelected : 0)) {
			igBeginChild_Str("p1", v2(0, -status_h), ImGuiChildFlags_None, ImGuiWindowFlags_None);
			page_mods();
			igEndChild();
			igEndTabItem();
		}
		igEndTabBar();
	}
	status_line();
	ask_window();
	progress_window();
	report_window();
	igEnd();
}

/* The command line's game folder and catalog, for main.c's commands. */
struct game *ui_game(void) { return &G; }
struct catalog *ui_catalog(void) { return &C; }
