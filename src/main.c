/* rq-manager.exe: the window, the command line and --shot.
 *
 *   rq-manager [--game DIR] [--catalog URL|FILE] [--offline] [--scale F]
 *   rq-manager [--game DIR] [--catalog URL|FILE] [--offline] [--yes] [--no-save-copy] COMMAND [ID...]
 *   rq-manager --shot PAGE FILE.png [--game DIR] [--catalog URL|FILE] [--select ID|progress] [--click LABEL]...
 *              [--size WxH] [--scale F]
 *
 * --click sends a click to the button with that label (a mod tag or a page's button) through
 * ImGui's own input, in order, before the picture: the window's paths that only a click reaches.
 *
 * The game folder: --game, else the program's own folder or the one above it (a Manager put in the
 * game folder or in its xsystem4), else the last one used, else the window asks. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL_opengl.h>

#include "cJSON.h"
#include "manager.h"
#include "gui.h"

SDL_Window *g_window;

static struct {
	const char *game, *catalog, *cmd, *shot_page, *shot_path, *select;
	const char *ids[MAX_MODS];
	int nids;
	const char *clicks[16];
	int nclicks;
	bool yes, no_save_copy, offline;
	int w, h;
	bool size_given;
	float scale;
} A = { .w = 1180, .h = 760 };

static void usage(void)
{
	win_attach_console();
	printf(APP_NAME " " MANAGER_VERSION ": installs and updates RQ MOD and its mods in Rance Quest Magnum.\n\n"
	       "  " APP_EXE " [--game DIR] [--catalog URL|FILE] [--offline] [--scale F]          the window\n"
	       "  " APP_EXE " [--game DIR] [--catalog URL|FILE] [--offline] [--yes] [--no-save-copy] COMMAND [ID...]\n"
	       "      status                       JSON: RQ MOD, each mod and its state\n"
	       "      check                        reads the catalog and writes rq-manager\\updates.json\n"
	       "                                   (what RQ MOD shows as newer in the game), and prints it\n"
	       "      install-rqmod | update-rqmod | remove-rqmod\n"
	       "      install ID... | update ID... | update-all\n"
	       "      off ID... | on ID... | remove ID... | restore ID|rqmod | fix FOLDER\n"
	       "      update-manager               this program, from the catalog\n"
	       "    --catalog: a test catalog instead of the site's (it may name zips on disk)\n"
	       "    --offline: the catalog read last, without asking the site\n"
	       "    Each read of the catalog writes rq-manager\\updates.json in the game folder.\n"
	       "    --yes: agree to what a step asks (a dependency, a conflict turned off, RQ MOD first);\n"
	       "      it copies the save folder first when a mod that stays in the save changes,\n"
	       "      unless --no-save-copy\n"
	       "  " APP_EXE " --shot PAGE FILE.png [--game DIR] [--catalog ...] [--select ID|progress] [--click LABEL]...\n"
	       "               [--size WxH] [--scale F]\n"
	       "      PAGE: rqmod or mods; --click: a click on the button with that label first, in order\n"
	       "Exit codes: 0 done, 1 failed, 2 a wrong command line, 3 the step asks first (add --yes).\n");
}

static void parse_args(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "--game") && i + 1 < argc)
			A.game = argv[++i];
		else if (!strcmp(a, "--catalog") && i + 1 < argc)
			A.catalog = argv[++i];
		else if (!strcmp(a, "--yes"))
			A.yes = true;
		else if (!strcmp(a, "--no-save-copy"))
			A.no_save_copy = true;
		else if (!strcmp(a, "--offline"))
			A.offline = g_offline = true;
		else if (!strcmp(a, "--shot") && i + 2 < argc) {
			A.shot_page = argv[++i];
			A.shot_path = argv[++i];
		} else if (!strcmp(a, "--select") && i + 1 < argc)
			A.select = argv[++i];
		else if (!strcmp(a, "--click") && i + 1 < argc) {
			if (A.nclicks < (int)(sizeof A.clicks / sizeof A.clicks[0]))
				A.clicks[A.nclicks++] = argv[++i];
			else
				i++;
		}
		else if (!strcmp(a, "--size") && i + 1 < argc) {
			sscanf(argv[++i], "%dx%d", &A.w, &A.h);
			A.size_given = true;
		} else if (!strcmp(a, "--scale") && i + 1 < argc) {
			A.scale = (float)atof(argv[++i]);
			if (A.scale < 1 || A.scale > 4)
				A.scale = 0;
		} else if (!strcmp(a, "--help") || !strcmp(a, "-h") || !strcmp(a, "/?")) {
			usage();
			exit(0);
		} else if (!strcmp(a, "--updated")) {
			/* started by its own update */
		} else if (a[0] == '-') {
			usage();
			exit(2);
		} else if (!A.cmd) {
			A.cmd = a;
		} else if (A.nids < MAX_MODS) {
			A.ids[A.nids++] = a;
		}
	}
}

static bool find_game(char *out, size_t n)
{
	char why[400];
	if (A.game) {
		scopy(out, n, A.game);
		return true;
	}
	char dir[PATHN];
	if (win_exe_dir(dir, sizeof dir)) {
		if (game_dir_check(dir, why, sizeof why)) {
			scopy(out, n, dir);
			return true;
		}
		char *s = strrchr(dir, '\\');
		if (s) {
			*s = 0;
			if (game_dir_check(dir, why, sizeof why)) {
				scopy(out, n, dir);
				return true;
			}
		}
	}
	const char *last = settings_get("last");
	if (last && game_dir_check(last, why, sizeof why)) {
		scopy(out, n, last);
		return true;
	}
	return false;
}

/* ---- the command line ---- */

static struct game GC;
static struct catalog CC;
static struct plan PC;

static const char *mod_state(const struct inst_mod *im, const struct cat_mod *cm)
{
	if (im && im->dup) return "duplicate";
	if (im && cm && version_cmp(im->version, cm->version) < 0) return im->off ? "off-update" : "update";
	if (im && im->off) return "off";
	if (im && !cm) return "not-in-catalog";
	if (im && !im->known) return "by-hand";
	if (im) return "installed";
	return "not-installed";
}

static int cmd_status(void)
{
	cJSON *o = cJSON_CreateObject();
	cJSON_AddStringToObject(o, "manager", MANAGER_VERSION);
	cJSON_AddStringToObject(o, "game", GC.dir);
	cJSON_AddBoolToObject(o, "ok", GC.ok);
	if (!GC.ok)
		cJSON_AddStringToObject(o, "why", GC.why);
	cJSON_AddBoolToObject(o, "writable", GC.writable);
	cJSON_AddStringToObject(o, "running", GC.running);
	cJSON_AddStringToObject(o, "saves", GC.save_home);
	cJSON *cat = cJSON_AddObjectToObject(o, "catalog");
	cJSON_AddBoolToObject(cat, "loaded", CC.loaded);
	cJSON_AddStringToObject(cat, "source", CC.source);
	cJSON_AddStringToObject(cat, "generated", CC.generated);
	cJSON_AddBoolToObject(cat, "fromCache", CC.from_cache);
	if (CC.error[0])
		cJSON_AddStringToObject(cat, "error", CC.error);
	if (CC.manager.present)
		cJSON_AddStringToObject(cat, "manager", CC.manager.version);
	cJSON *rq = cJSON_AddObjectToObject(o, "rqmod");
	cJSON_AddBoolToObject(rq, "installed", GC.rqmod);
	cJSON_AddStringToObject(rq, "version", GC.rqmod_version);
	cJSON_AddBoolToObject(rq, "managed", GC.rqmod_managed);
	cJSON_AddStringToObject(rq, "catalog", CC.engine.present ? CC.engine.version : "");
	cJSON_AddBoolToObject(rq, "update", GC.rqmod && CC.engine.present && version_cmp(GC.rqmod_version, CC.engine.version) < 0);
	cJSON_AddStringToObject(rq, "backup", GC.engine_backup ? GC.engine_backup_version : "");
	cJSON *mods = cJSON_AddArrayToObject(o, "mods");
	for (int i = 0; i < GC.nmods; i++) {
		const struct inst_mod *im = &GC.mods[i];
		const struct cat_mod *cm = catalog_mod(&CC, im->id);
		const struct backup *bk = game_backup(&GC, im->id);
		cJSON *m = cJSON_CreateObject();
		cJSON_AddStringToObject(m, "id", im->id);
		cJSON_AddStringToObject(m, "name", im->name);
		cJSON_AddStringToObject(m, "folder", im->folder);
		cJSON_AddStringToObject(m, "installed", im->version);
		cJSON_AddStringToObject(m, "catalog", cm ? cm->version : "");
		cJSON_AddStringToObject(m, "state", mod_state(im, cm));
		cJSON_AddBoolToObject(m, "off", im->off);
		cJSON_AddBoolToObject(m, "managed", im->managed);
		cJSON_AddStringToObject(m, "backup", bk ? bk->version : "");
		cJSON_AddItemToArray(mods, m);
	}
	for (int i = 0; i < GC.nbackups; i++) {
		if (game_mod(&GC, GC.backups[i].id))
			continue;
		cJSON *m = cJSON_CreateObject();
		cJSON_AddStringToObject(m, "id", GC.backups[i].id);
		cJSON_AddStringToObject(m, "name", GC.backups[i].name);
		cJSON_AddStringToObject(m, "state", "removed");
		cJSON_AddStringToObject(m, "backup", GC.backups[i].version);
		cJSON_AddItemToArray(mods, m);
	}
	cJSON *nested = cJSON_AddArrayToObject(o, "nested");
	for (int i = 0; i < GC.nnested; i++) {
		cJSON *m = cJSON_CreateObject();
		cJSON_AddStringToObject(m, "folder", GC.nested[i].folder);
		cJSON_AddStringToObject(m, "id", GC.nested[i].id);
		cJSON_AddBoolToObject(m, "fixable", GC.nested[i].fixable);
		cJSON_AddItemToArray(nested, m);
	}
	if (GC.interrupted[0])
		cJSON_AddStringToObject(o, "interrupted", GC.interrupted);
	if (GC.busy)
		cJSON_AddBoolToObject(o, "busy", true);
	char *text = cJSON_Print(o);
	printf("%s\n", text);
	free(text);
	cJSON_Delete(o);
	return GC.ok ? 0 : 1;
}

/* check: the catalog read and rq-manager\updates.json written (as each command does), then printed. */
static int cmd_check(bool wrote, char *text)
{
	int code = 1;
	if (!GC.ok)
		fprintf(stderr, APP_EXE ": %s\n", GC.why);
	else if (!CC.loaded)
		fprintf(stderr, APP_EXE ": %s\n", CC.error[0] ? CC.error : "no catalog");
	else if (!wrote)
		fprintf(stderr, APP_EXE ": could not write rq-manager\\updates.json in %s\n", GC.dir);
	else {
		if (CC.error[0])
			fprintf(stderr, APP_EXE ": %s\n", CC.error);
		printf("%s\n", text);
		code = 0;
	}
	free(text);
	return code;
}

static int run_cli(void)
{
	g_cli = true;
	g_json_out = !strcmp(A.cmd, "status") || !strcmp(A.cmd, "check");
	win_attach_console();
	char dir[PATHN];
	if (!find_game(dir, sizeof dir)) {
		fprintf(stderr, APP_EXE ": no game folder (use --game DIR)\n");
		return 2;
	}
	game_scan(&GC, dir);
	bool cat_ok = catalog_load(&CC, A.catalog);
	char *written = NULL;
	bool wrote = GC.ok && CC.loaded && updates_write(GC.dir, &CC, &written);
	if (!strcmp(A.cmd, "check")) {
		if (A.nids) {
			free(written);
			usage();
			return 2;
		}
		return cmd_check(wrote, written);
	}
	free(written);
	if (!strcmp(A.cmd, "status"))
		return cmd_status();
	if (!GC.ok) {
		fprintf(stderr, APP_EXE ": %s\n", GC.why);
		return 1;
	}
	if (!cat_ok && CC.error[0])
		fprintf(stderr, APP_EXE ": %s\n", CC.error);
	else if (CC.from_cache)
		fprintf(stderr, APP_EXE ": %s\n", CC.error);
	if (!strcmp(A.cmd, "update-manager")) {
		struct progress pr = { 0 };
		log_open(GC.dir);
		return self_update(&CC, &pr, GC.dir) ? 0 : 1;
	}
	static const struct { const char *name; enum req r; bool ids; } cmds[] = {
		{ "install-rqmod", REQ_RQMOD_INSTALL, false }, { "update-rqmod", REQ_RQMOD_INSTALL, false },
		{ "remove-rqmod", REQ_RQMOD_REMOVE, false }, { "install", REQ_INSTALL, true }, { "update", REQ_UPDATE, true },
		{ "update-all", REQ_UPDATE_ALL, false }, { "off", REQ_OFF, true }, { "on", REQ_ON, true },
		{ "remove", REQ_REMOVE, true }, { "restore", REQ_RESTORE, true }, { "fix", REQ_FIX, true },
	};
	enum req r = REQ_NONE;
	bool need_ids = false;
	for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++)
		if (!strcmp(A.cmd, cmds[i].name)) {
			r = cmds[i].r;
			need_ids = cmds[i].ids;
		}
	if (r == REQ_RESTORE && A.nids == 1 && !strcmp(A.ids[0], "rqmod")) {
		r = REQ_RQMOD_RESTORE;
		need_ids = false;
		A.nids = 0;
	}
	if (r == REQ_NONE || (need_ids && !A.nids) || (!need_ids && A.nids)) {
		usage();
		return 2;
	}
	plan_make(&PC, &GC, &CC, r, A.ids, A.nids);
	printf("%s:\n", PC.title);
	for (int i = 0; i < PC.lines.n; i++)
		printf("  - %s\n", PC.lines.v[i]);
	for (int i = 0; i < PC.asks.n; i++)
		printf("  + %s\n", PC.asks.v[i]);
	if (PC.offer_save_copy)
		printf("  + %s\n", A.no_save_copy ? "The save folder is not copied first (--no-save-copy)." :
		                                    "The save folder is copied first, into rq-manager\\save-copies.");
	for (int i = 0; i < PC.errors.n; i++)
		fprintf(stderr, "  ! %s\n", PC.errors.v[i]);
	if (PC.errors.n)
		return 1;
	if ((PC.asks.n || PC.offer_save_copy) && !A.yes) {
		fprintf(stderr, APP_EXE ": this step asks first (the lines with +): run it again with --yes.\n");
		return 3;
	}
	PC.save_copy = PC.offer_save_copy && !A.no_save_copy;
	struct progress pr = { 0 };
	return plan_run(&PC, &GC, &CC, &pr) ? 0 : 1;
}

/* ---- the window ---- */

static const char *ui_fonts[] = { "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf" };
static const char *jp_fallbacks[] = { "C:/Windows/Fonts/YuGothM.ttc", "C:/Windows/Fonts/meiryo.ttc", "C:/Windows/Fonts/msgothic.ttc" };

static void load_fonts(float size)
{
	ImGuiIO *io = igGetIO_Nil();
	ImFont *font = NULL;
	for (size_t i = 0; !font && i < sizeof ui_fonts / sizeof ui_fonts[0]; i++)
		if (fs_is_file(ui_fonts[i]))
			font = ImFontAtlas_AddFontFromFileTTF(io->Fonts, ui_fonts[i], size, NULL, NULL);
	if (!font)
		ImFontAtlas_AddFontDefault(io->Fonts, NULL);
	/* A mod's name or a folder in Japanese. */
	for (size_t i = 0; i < sizeof jp_fallbacks / sizeof jp_fallbacks[0]; i++) {
		if (!fs_is_file(jp_fallbacks[i]))
			continue;
		ImFontConfig *cfg = ImFontConfig_ImFontConfig();
		cfg->MergeMode = true;
		ImFontAtlas_AddFontFromFileTTF(io->Fonts, jp_fallbacks[i], size, cfg, NULL);
		ImFontConfig_destroy(cfg);
		break;
	}
}

static void style(void)
{
	ImGuiStyle *fresh = ImGuiStyle_ImGuiStyle();
	*igGetStyle() = *fresh;
	ImGuiStyle_destroy(fresh);
	igStyleColorsDark(NULL);
	ImGuiStyle *s = igGetStyle();
	s->WindowRounding = 0;
	s->ChildRounding = 4;
	s->FrameRounding = 4;
	s->GrabRounding = 4;
	s->TabRounding = 4;
	s->PopupRounding = 6;
	s->WindowPadding = v2(12, 10);
	s->FramePadding = v2(10, 5);
	s->ItemSpacing = v2(8, 7);
	s->SeparatorTextPadding = v2(0, 6);
	s->Colors[ImGuiCol_ModalWindowDimBg] = v4(0, 0, 0, 0.55f);   /* darker behind a question, not lighter */
	ImGuiStyle_ScaleAllSizes(s, g_scale);
	s->FontScaleDpi = g_scale;
}

static float display_scale(int display)
{
	float s = ImGui_ImplSDL2_GetContentScaleForDisplay(display < 0 ? 0 : display);
	return s >= 1 && s <= 4 ? s : 1;
}

static PFNGLGENFRAMEBUFFERSPROC p_gen_fb;
static PFNGLBINDFRAMEBUFFERPROC p_bind_fb;
static PFNGLFRAMEBUFFERTEXTURE2DPROC p_fb_tex;
static PFNGLCHECKFRAMEBUFFERSTATUSPROC p_fb_status;

static GLuint shot_fbo(int w, int h)
{
	p_gen_fb = (PFNGLGENFRAMEBUFFERSPROC)SDL_GL_GetProcAddress("glGenFramebuffers");
	p_bind_fb = (PFNGLBINDFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBindFramebuffer");
	p_fb_tex = (PFNGLFRAMEBUFFERTEXTURE2DPROC)SDL_GL_GetProcAddress("glFramebufferTexture2D");
	p_fb_status = (PFNGLCHECKFRAMEBUFFERSTATUSPROC)SDL_GL_GetProcAddress("glCheckFramebufferStatus");
	if (!p_gen_fb || !p_bind_fb || !p_fb_tex || !p_fb_status)
		return 0;
	GLuint tex, fbo;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glBindTexture(GL_TEXTURE_2D, 0);
	p_gen_fb(1, &fbo);
	p_bind_fb(GL_FRAMEBUFFER, fbo);
	p_fb_tex(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	bool ok = p_fb_status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
	p_bind_fb(GL_FRAMEBUFFER, 0);
	return ok ? fbo : 0;
}

static bool shot_save(int w, int h, const char *path)
{
	uint8_t *px = xmalloc((size_t)w * h * 4), *row = xmalloc((size_t)w * 4);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
	for (int y = 0; y < h / 2; y++) {
		memcpy(row, px + (size_t)y * w * 4, (size_t)w * 4);
		memcpy(px + (size_t)y * w * 4, px + (size_t)(h - 1 - y) * w * 4, (size_t)w * 4);
		memcpy(px + (size_t)(h - 1 - y) * w * 4, row, (size_t)w * 4);
	}
	for (size_t i = 0; i < (size_t)w * h; i++)
		px[i * 4 + 3] = 255;
	bool ok = save_png(path, px, w, h);
	free(px);
	free(row);
	return ok;
}

static int run_window(void)
{
	char dir[PATHN] = "";
	bool have_game = find_game(dir, sizeof dir);
	int page = 0;
	if (A.shot_path) {
		if (!strcmp(A.shot_page, "mods"))
			page = 1;
		else if (strcmp(A.shot_page, "rqmod")) {
			usage();
			return 2;
		}
	}
	SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
		win_message(APP_NAME, SDL_GetError());
		return 1;
	}
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
	if (A.shot_path)
		flags |= SDL_WINDOW_HIDDEN;
	int ww = A.w, wh = A.h;
	if (A.shot_path) {
		g_scale = A.scale > 0 ? A.scale : 1;
	} else {
		g_scale = A.scale > 0 ? A.scale : display_scale(0);
		if (!A.size_given) {
			ww = (int)(A.w * g_scale);
			wh = (int)(A.h * g_scale);
		}
		SDL_Rect r;
		if (SDL_GetDisplayUsableBounds(0, &r) == 0) {
			if (ww > r.w - 40) ww = r.w - 40;
			if (wh > r.h - 60) wh = r.h - 60;
		}
	}
	g_window = SDL_CreateWindow(APP_NAME " " MANAGER_VERSION, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh, flags);
	if (!g_window) {
		win_message(APP_NAME, SDL_GetError());
		return 1;
	}
	SDL_GLContext gl = SDL_GL_CreateContext(g_window);
	if (!gl) {
		win_message(APP_NAME, SDL_GetError());
		return 1;
	}
	SDL_GL_MakeCurrent(g_window, gl);
	SDL_GL_SetSwapInterval(A.shot_path ? 0 : 1);
	igCreateContext(NULL);
	ImGuiIO *io = igGetIO_Nil();
	io->IniFilename = NULL;
	style();
	load_fonts(18);
	ImGui_ImplSDL2_InitForOpenGL(g_window, gl);
	ImGui_ImplOpenGL3_Init("#version 130");

	ui_init(have_game ? dir : NULL, A.catalog, A.select, page);
	GLuint fbo = 0;
	if (A.shot_path) {
		fbo = shot_fbo(A.w, A.h);
		if (!fbo) {
			fprintf(stderr, APP_EXE ": no framebuffer for --shot\n");
			return 1;
		}
	}
	int code = 0, frame = 0;
	bool asked = false;
	/* --click: find the button (a frame to draw it), move there, press, release, a frame to act. */
	int click = 0, click_step = 0, click_wait = 0, shot_from = 0;
	for (bool run = true; run; frame++) {
		SDL_Event ev;
		while (SDL_PollEvent(&ev)) {
			ImGui_ImplSDL2_ProcessEvent(&ev);
			if (ev.type == SDL_QUIT)
				run = false;
			if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)
				run = false;
			if (!A.shot_path && !A.scale && ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED) {
				float s = display_scale(ev.window.data1);
				if (s != g_scale) {
					g_scale = s;
					style();
				}
			}
		}
		/* No game folder found: ask once the window shows. */
		if (!asked && !have_game && !A.shot_path && frame == 2) {
			asked = true;
			ui_pick_game();
		}
		/* A step that runs keeps going when the window is closed: wait for it. */
		if (!run && ui_busy() && !A.shot_path) {
			run = true;
		}
		ImGui_ImplOpenGL3_NewFrame();
		ImGui_ImplSDL2_NewFrame();
		if (fbo && click < A.nclicks && frame > 40 && !ui_busy()) {
			float x, y;
			if (click_step == 0) {
				ui_click_target(A.clicks[click]);
				click_step = 1;
				click_wait = 0;
			} else if (click_step == 1) {
				if (ui_click_spot(&x, &y)) {
					ImGuiIO_AddMousePosEvent(io, x, y);
					click_step = 2;
				} else if (++click_wait > 60) {
					fprintf(stderr, APP_EXE ": --click: no button \"%s\" on the page\n", A.clicks[click]);
					code = 1;
					run = false;
				}
			} else if (click_step == 2) {
				ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true);
				click_step = 3;
			} else if (click_step == 3) {
				ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
				click_step = 4;
			} else {
				ui_click_target(NULL);
				click_step = 0;
				if (++click == A.nclicks)
					shot_from = frame + 5;
			}
		}
		igNewFrame();
		ui_frame();
		igRender();
		if (fbo)
			p_bind_fb(GL_FRAMEBUFFER, fbo);
		glViewport(0, 0, (int)(io->DisplaySize.x * io->DisplayFramebufferScale.x), (int)(io->DisplaySize.y * io->DisplayFramebufferScale.y));
		glClearColor(0.08f, 0.08f, 0.09f, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		ImGui_ImplOpenGL3_RenderDrawData(igGetDrawData());
		if (fbo) {
			if (code)
				run = false;
			else if ((frame > 40 && !ui_busy() && click == A.nclicks && frame >= shot_from) || frame > 3000) {
				code = shot_save(A.w, A.h, A.shot_path) ? 0 : 1;
				if (code)
					fprintf(stderr, APP_EXE ": could not write %s\n", A.shot_path);
				char *state = ui_shot_state();
				printf("%s\n", state);
				fflush(stdout);
				cJSON_free(state);
				run = false;
			}
			p_bind_fb(GL_FRAMEBUFFER, 0);
			SDL_Delay(5);
		} else {
			SDL_GL_SwapWindow(g_window);
			if (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MINIMIZED)
				SDL_Delay(50);
		}
	}
	ImGui_ImplOpenGL3_Shutdown();
	ImGui_ImplSDL2_Shutdown();
	igDestroyContext(NULL);
	SDL_GL_DeleteContext(gl);
	SDL_DestroyWindow(g_window);
	SDL_Quit();
	return code;
}

int main(int argc, char **argv)
{
	/* The arguments as UTF-8: a game folder may hold letters outside the ANSI code page. */
	int wargc = 0;
	wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
	char **u8 = argv;
	if (wargv) {
		u8 = xcalloc(wargc + 1, sizeof(char *));
		for (int i = 0; i < wargc; i++)
			u8[i] = narrow(wargv[i]);
		argc = wargc;
		LocalFree(wargv);
	}
	parse_args(argc, u8);
	if (A.shot_path || A.cmd) {
		win_attach_console();
		/* A failed check (an ImGui assert) prints and ends the run instead of waiting on a dialog. */
		_set_error_mode(_OUT_TO_STDERR);
	}
	win_init();
	self_update_cleanup();
	if (A.cmd && !A.shot_path)
		return run_cli();
	if (A.shot_path)
		g_cli = true;
	return run_window();
}
