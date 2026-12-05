/* RQ Manager: installs, updates, turns off and removes RQ MOD and the mods of its catalog
 * (https://rq-modding.github.io/rq-modding-docs/mods.json) in a Rance Quest Magnum folder.
 *
 * The parts:
 *   util.c     strings, versions, the log and the report of a step
 *   fs.c       files and folders by UTF-8 paths (Windows' wide calls), SHA-256 (BCrypt)
 *   net.c      downloads over HTTPS (WinHTTP), with progress and cancel
 *   zip.c      reading a zip (zlib's inflate)
 *   catalog.c  mods.json: read from the site, cached, checked; rq-manager\updates.json for the game
 *   game.c     the game folder: checked, scanned (RQ MOD, the mods, the off mods), state.json
 *   ops.c      a step: planned (what it will do, what it asks), then run, with a journal
 *   win.c      the shell: settings, the folder picker, a shortcut, the running game, starting things
 *   ui.c       the window's two pages
 *   png.c      a PNG writer for --shot
 *   main.c     the command line, the window and --shot */
#ifndef MANAGER_H
#define MANAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#ifndef MANAGER_VERSION
#define MANAGER_VERSION "0.0.0"
#endif
#define WIDEN2(x) L##x
#define WIDEN(x) WIDEN2(x)
#define MANAGER_VERSION_W WIDEN(MANAGER_VERSION)
#define APP_NAME "RQ Manager"
#define APP_EXE "rq-manager"
#define MANAGER_ZIP_DIR "RQ Manager"   /* the release zip's one folder */

#define CATALOG_URL "https://rq-modding.github.io/rq-modding-docs/mods.json"
#define CATALOG_FORMAT 1
#define STATE_FORMAT 1
#define UPDATES_FORMAT 1

#define PATHN 1024
#define IDN 64
#define VERN 32
#define MAX_MODS 256
#define MAX_LIST 16
#define MAX_TAGS 12

/* ---- util.c ---- */

void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t size);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
size_t scopy(char *dst, size_t n, const char *src);
void join(char *out, size_t n, const char *a, const char *b);   /* a\b, b may hold / */
bool starts_with(const char *s, const char *prefix);
bool ends_with(const char *s, const char *suffix);
bool version_ok(const char *v);                  /* x.y.z, numbers only */
int version_cmp(const char *a, const char *b);   /* <0, 0, >0 */
bool id_ok(const char *id);                      /* lowercase letters, digits, - and _ */
void stamp(char *out, size_t n, bool for_file);  /* 2026-11-19 14:05:09, or 2026-11-19 140509 */
const char *human_size(int64_t bytes, char *buf, size_t n);
const char *url_host(const char *url, char *buf, size_t n);   /* "github.com", or "a file on disk" */
struct cJSON *json_parse(const void *text);

/* A list of strings that grows. */
struct strs {
	char **v;
	int n, cap;
};
void strs_add(struct strs *s, const char *str);
bool strs_has(const struct strs *s, const char *str);
void strs_free(struct strs *s);
void strs_sort(struct strs *s);

/* The log (rq-manager.log in the game's rq-manager folder) and the report of the step running. */
void log_open(const char *game_dir);
void log_close(void);
void say(const char *fmt, ...);        /* a line of the report, the log, and stdout on the command line */
void say_error(const char *fmt, ...);  /* the same, marked as an error, and kept as the step's error */
const char *last_error(void);
void log_note(const char *fmt, ...);   /* a line of the log only (a URL the report names by its host) */
void report_clear(void);
char *report_text(void);               /* a copy of the report so far */
extern bool g_cli;                     /* the command line: say() prints */
extern bool g_json_out;                /* ...to stderr only (status) */

/* A lock for what the step's thread and the window share. */
void lock(void);
void unlock(void);

/* ---- fs.c ---- */

wchar_t *wide(const char *s);
char *narrow(const wchar_t *w);
bool fs_exists(const char *p);
bool fs_is_dir(const char *p);
bool fs_is_file(const char *p);
int64_t fs_size(const char *p);
uint8_t *fs_read(const char *p, size_t *size);     /* with a 0 byte after the data */
bool fs_write(const char *p, const void *data, size_t n);
bool fs_mkdirs(const char *dir);
bool fs_mkdirs_for(const char *file);
bool fs_remove_file(const char *p);
bool fs_remove_tree(const char *p);                /* true when it is gone */
bool fs_move(const char *from, const char *to);    /* a file or a folder; a file replaces */
bool fs_copy_file(const char *from, const char *to);
bool fs_copy_tree(const char *from, const char *to);
bool fs_dir_empty(const char *dir);
int64_t fs_tree_size(const char *dir);
/* Each name in dir (not . or ..), or each file under it with its path from dir (with /). */
void fs_list(const char *dir, void (*fn)(const char *name, bool is_dir, void *ud), void *ud);
void fs_walk(const char *dir, struct strs *files);
bool sha256_hex(const void *data, size_t n, char out[65]);
bool sha256_file(const char *p, char out[65]);

/* ---- net.c ---- */

struct progress {
	volatile int64_t got, total;   /* bytes; total 0 when unknown */
	volatile int cancel;
};
extern bool g_allow_local;   /* a test catalog given by --catalog may name files on disk */
bool url_allowed(const char *url, bool catalog_itself);
/* The body into memory (out) or into a file (to). */
bool net_get(const char *url, uint8_t **out, size_t *out_n, const char *to, struct progress *p);
void net_set_agent(const char *agent);

/* ---- zip.c ---- */

struct zip_entry {
	char *name;
	uint32_t crc;
	uint32_t csize, usize;
	uint32_t local;
	uint16_t method;
	bool dir;
};
struct zip {
	uint8_t *data;
	size_t size;
	struct zip_entry *e;
	int n;
};
bool zip_open(struct zip *z, const char *path);
void zip_close(struct zip *z);
uint8_t *zip_read(struct zip *z, int i, size_t *n);
int zip_find(struct zip *z, const char *name);
bool zip_name_safe(const char *name);

/* ---- catalog.c ---- */

struct download {
	char name[160];
	char url[600];
	int64_t size;
	char sha256[65];
};
struct release {
	bool present;
	char version[VERN], stage[48], tag[64], published[16], notes[400];
	struct download zip;
};
struct cat_mod {
	char id[IDN], name[128], author[128], description[1200], version[VERN], loader[VERN];
	char save[16], license[48], repo[300], tag[64], published[16];
	char tags[MAX_TAGS][32];
	int ntags;
	char deps[MAX_LIST][IDN], conflicts[MAX_LIST][IDN];
	int ndeps, nconflicts;
	struct download zip;
};
struct catalog {
	bool loaded;
	bool from_cache;      /* the site did not answer: the last one read */
	char source[PATHN];   /* the URL or the file */
	char generated[32];
	int format;
	struct release engine, manager;
	struct cat_mod *mods;
	int nmods;
	char error[400];
};
bool catalog_load(struct catalog *c, const char *source);   /* NULL: the site, else the cache */
bool catalog_parse(struct catalog *c, const char *text);
void catalog_free(struct catalog *c);
const struct cat_mod *catalog_mod(const struct catalog *c, const char *id);
extern const char *const all_tags[];
extern bool g_offline;   /* --offline: the catalog read last, without asking the site */
/* rq-manager\updates.json in the game folder: the catalog's latest releases, which RQ MOD reads to
 * say in the game what is newer. Written after each read of the catalog; *text the JSON written. */
bool updates_write(const char *game, const struct catalog *c, char **text);

/* ---- game.c ---- */

struct inst_mod {
	char id[IDN], name[128], version[VERN], loader[VERN];
	char folder[260];     /* its folder's name, in mods or in rq-manager\off */
	char deps[MAX_LIST][IDN], conflicts[MAX_LIST][IDN];
	int ndeps, nconflicts;
	bool off;
	bool managed;         /* in state.json with its list of files */
	bool known;           /* in state.json */
	bool dup;             /* another folder has the same id */
};
struct nested {
	char folder[260];     /* mods\folder\folder\mod.json */
	char id[IDN];
	bool fixable;         /* the outer folder holds nothing else */
};
struct game {
	char dir[PATHN];
	bool ok;              /* Rance Quest Magnum's folder */
	char why[400];
	bool writable;
	char running[64];     /* a program of the folder that runs, or "" */
	bool rqmod;
	char rqmod_version[VERN];
	bool rqmod_managed;   /* the Manager knows its files */
	bool engine_backup;
	char engine_backup_version[VERN];
	struct inst_mod mods[MAX_MODS];
	int nmods;
	struct nested nested[32];
	int nnested;
	struct backup {
		char id[IDN], name[128], version[VERN];
	} backups[MAX_MODS];   /* rq-manager\backup\<id>.json: a mod as it was before its last update or removal */
	int nbackups;
	char save_home[PATHN];   /* the folder that holds the saves (...\Rance Quest) */
	char interrupted[400];   /* a step finished at this scan, after it was stopped, or why it could not be */
	bool stuck;              /* its pending.json could not be run: nothing else runs */
	bool busy;               /* another RQ Manager is changing the folder (it holds rq-manager\busy) */
};
struct cJSON;
struct cJSON *state_load(const char *game);   /* {"format":1,"engine":{...}|null,"mods":{...}} */
bool state_save(const char *game, struct cJSON *st);
struct cJSON *state_mod(struct cJSON *st, const char *id);
bool safe_name(const char *s);   /* a mod's id or folder that can name a folder of the Manager's */
bool game_dir_check(const char *dir, char *why, size_t n);
void game_scan(struct game *g, const char *dir);
const struct inst_mod *game_mod(const struct game *g, const char *id);
const struct backup *game_backup(const struct game *g, const char *id);
void mgr_path(char *out, size_t n, const char *game, const char *rel);   /* <game>\rq-manager\rel */
/* One Manager at a time changes a folder: rq-manager\busy, held with no sharing while a step (or the
 * journal of a stopped one) runs, deleted as it is let go or as the process ends. */
enum folder_lock { LOCK_TAKEN, LOCK_MINE, LOCK_OTHER, LOCK_FAILED };
enum folder_lock folder_try(const char *game, void **h);   /* LOCK_TAKEN: *h open until folder_release */
void folder_release(void *h);
bool folder_hold(const char *game);   /* for a step: held until folder_let_go; false, said why, if not */
void folder_let_go(void);
void save_home(const char *game, char *out, size_t n);
bool rqmod_version_from_lua(const char *game, char *out, size_t n);

/* ---- ops.c ---- */

enum req {
	REQ_NONE,
	REQ_RQMOD_INSTALL,   /* install or update */
	REQ_RQMOD_REMOVE,
	REQ_RQMOD_RESTORE,
	REQ_INSTALL,
	REQ_UPDATE,
	REQ_UPDATE_ALL,
	REQ_OFF,
	REQ_ON,
	REQ_REMOVE,
	REQ_RESTORE,
	REQ_FIX,
};
enum act {
	ACT_SAVE_COPY,
	ACT_RQMOD_PUT,
	ACT_RQMOD_REMOVE,
	ACT_RQMOD_RESTORE,
	ACT_MOD_PUT,
	ACT_MOD_OFF,
	ACT_MOD_ON,
	ACT_MOD_REMOVE,
	ACT_MOD_RESTORE,
	ACT_MOD_FIX,
};
struct action {
	enum act kind;
	char id[IDN];
};
struct plan {
	enum req req;
	struct action a[MAX_MODS];
	int n;
	struct strs lines;      /* what it will do, one line each */
	struct strs asks;       /* what the player is asked to agree to (more than was asked) */
	struct strs errors;     /* why it cannot be done */
	bool offer_save_copy;   /* a "stays" mod is installed or removed */
	bool save_copy;         /* the answer (on by default) */
	char title[200];
};
void plan_make(struct plan *p, const struct game *g, const struct catalog *c, enum req r, const char *const *ids, int nids);
void plan_free(struct plan *p);
bool plan_run(const struct plan *p, const struct game *g, const struct catalog *c, struct progress *pr);
bool finish_interrupted(const char *game, char *what, size_t n);   /* runs a journal a stopped step left */
bool self_update(const struct catalog *c, struct progress *pr, const char *game);
void self_update_cleanup(void);
const char *req_name(enum req r);
const char *plan_after(enum req r);   /* the line after a step that went well */

/* What the step's thread shows the window. */
struct step {
	volatile int running;
	volatile int done;
	volatile int ok;
	char what[300];          /* under lock() */
	struct progress pr;
};
extern struct step S;
void step_what(const char *fmt, ...);

/* ---- win.c ---- */

void win_init(void);
bool win_exe_path(char *out, size_t n);
bool win_exe_dir(char *out, size_t n);
const char *settings_get(const char *key);
void settings_set(const char *key, const char *value);
void settings_remember_game(const char *dir);
int settings_games(char out[][PATHN], int max);
void settings_forget_game(const char *dir);
bool app_data_path(char *out, size_t n, const char *name);   /* %LOCALAPPDATA%\RQ Manager\name */
bool win_pick_folder(const char *title, char *out, size_t n);
void win_message(const char *title, const char *text);
void win_attach_console(void);
bool win_open(const char *what);                 /* a folder or an https URL, in the shell */
bool win_start(const char *exe, const char *dir, const char *args);
bool win_shortcut(const char *target, const char *dir, const char *name, char *made, size_t n);
bool win_running_in(const char *game, char *what, size_t n);
bool win_relaunch(const char *args);

/* ---- png.c ---- */

bool save_png(const char *path, const uint8_t *rgba, int w, int h);

/* ---- ui.c ---- */

void ui_init(const char *game, const char *catalog_source, const char *select, int page);
void ui_frame(void);
bool ui_busy(void);   /* --shot waits until the catalog is read */
void ui_pick_game(void);
void ui_click_target(const char *label);   /* --shot --click: the button to find (NULL: none) */
bool ui_click_spot(float *x, float *y);    /* its centre, once drawn */
char *ui_shot_state(void);                  /* --shot's last line: the folder held, RQ MOD, the report (JSON) */
struct game *ui_game(void);
struct catalog *ui_catalog(void);
extern float g_scale;

#endif
