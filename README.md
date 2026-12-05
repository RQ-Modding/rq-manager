# RQ Manager

RQ Manager installs [RQ MOD](https://github.com/RQ-Modding/RQ-Mod) and its mods in your copy of
Rance Quest Magnum, keeps them up to date, turns mods off and on, and puts the last version back
when an update goes wrong. It reads the same list of mods as the
[Mods page](https://rq-modding.github.io/rq-modding-docs/mods): only mods with a release there.

It is for Windows, like RQ MOD. RQ MOD is a public beta, and so is the Manager.

## Getting it

Download `rq-manager-<version>-windows.zip` from the
[releases](https://github.com/RQ-Modding/rq-manager/releases), or from the
[Download page](https://rq-modding.github.io/rq-modding-docs/download), and unzip it into your game
folder (the one with `RanceQuest.exe`): it makes a folder `RQ Manager` there, with `rq-manager.exe`
in it. Anywhere else works too. It is one program, with nothing to install.

When a newer RQ Manager is out, a bar at the top of its window offers it; one click and it starts
again as the new version.

## Using it

1. Start `rq-manager.exe`. In a folder of the game folder (as the zip makes it), in the game folder
   itself or in its `xsystem4`, it finds the game at once; otherwise it asks for the folder that
   holds `RanceQuest.ain`.
2. **RQ MOD** page: **Install RQ MOD**. Then **Play** starts the game with RQ MOD.
3. **Mods** page: pick a mod and **Install**. A mod that needs another one, or a newer RQ MOD, says
   so and brings it in the same step. Two mods that do not work together are never on together.

Close the game before changing anything: the Manager waits for it.

What each button does:

| Button | What it does |
| --- | --- |
| Install, Update | Downloads the release, checks it against the list's size and SHA-256, and puts it in place |
| Update all | Every update at once, RQ MOD's first |
| Turn off, Turn on | Moves the mod's folder to `rq-manager\off` and back. Its settings stay |
| Remove | Takes the mod's folder out. Its settings and saved data stay |
| Back to the last version | Puts back what the last update or removal replaced |
| Remove RQ MOD | Takes out the files RQ MOD's zip put in. The game itself runs as before |

## What it keeps safe

- **Your saves** are never written or removed. Before a mod that leaves things in the save is
  installed or removed, the Manager offers a copy of the save folder first, in
  `rq-manager\save-copies`.
- **Your RQ MOD settings:** an update keeps every value of your `xsystem4\config.json` and adds the
  new ones.
- **What a mod wrote in its own folder** stays when the mod is updated.
- **The game's own files** are never touched.
- **A step stopped halfway** (the PC turned off, no network) is finished the next time the Manager
  starts: each step writes to a side folder first and keeps a list of its moves until the end.
- **One Manager at a time** changes a game folder: a second one (another window, a script) changes
  nothing there until the first has finished its step.

It downloads only over HTTPS, only from GitHub, and only the files the list names, each checked
before anything is unpacked.

## Where it keeps things

In the game folder, beside `mods`:

| `rq-manager\` | Holds |
| --- | --- |
| `state.json` | What the Manager installed: RQ MOD's version and files, each mod's version, folder and files |
| `off\` | The mods turned off |
| `backup\` | The last version of RQ MOD and of each mod, for Back to the last version |
| `save-copies\` | The copies of the save folder it made; it never deletes them |
| `rq-manager.log` | What it did, to attach to a bug report |
| `busy` | Only while a Manager changes the folder; gone when it ends |
| `updates.json` | The latest RQ MOD and mods of the list, written each time the Manager reads it, for RQ MOD to say in the game what is newer |

Its own settings (the game folders it was used on) are in `%LOCALAPPDATA%\RQ Manager`.

Mods you put in `mods` by hand are listed too. A mod of the list installed by hand can be updated:
the first update keeps every file the new release does not have. A zip unpacked one folder too deep
is named, with a button that moves it up.

## The command line

The same work with no window, for scripts and tests:

```
rq-manager [--game DIR] [--catalog URL|FILE] [--offline] [--yes] [--no-save-copy] COMMAND [ID...]
    status                       JSON: RQ MOD, each mod and its state
    check                        reads the list, writes rq-manager\updates.json and prints it
    install-rqmod | update-rqmod | remove-rqmod
    install ID... | update ID... | update-all
    off ID... | on ID... | remove ID... | restore ID|rqmod | fix FOLDER
    update-manager
rq-manager --shot PAGE FILE.png [--game DIR] [--select ID|progress] [--click LABEL]... [--size WxH] [--scale F]
```

`--click` clicks the button with that label (a mod tag, a page's button) before the picture, in
order, through the window's own input: tests reach what only a click reaches. `--shot` ends with a
line of JSON on stdout: the game folder the window holds, RQ MOD's version there and the last step's
report. With `--shot` or a command, an internal error is printed and ends the run instead of
opening a dialog.

A step that would ask a question in the window (a mod brought in, another turned off, the save
copy) ends with exit code 3 and the question; `--yes` answers yes. Exit codes: 0 done, 1 failed,
2 a wrong command line, 3 asks first.

`--catalog` reads another list instead of the site's, such as a file on disk; such a list may name
zips on disk. It is for testing. `--offline` shows the list read last time without asking the site.

Each read of the list (the window's start, Try again, each command) writes `rq-manager\updates.json`
in the game folder, which RQ MOD reads to say in the game what is newer; the game never goes on the
network itself. `check` does only that, with no window: a shortcut to `rq-manager.exe check` (or a
task in Windows' Task Scheduler) keeps the game's news fresh without opening the Manager. The file
holds when the Manager looked, the list's date, `fromCache` when the site did not answer, the
latest RQ MOD and every mod of the list, installed or not:

```json
{
  "format": 1,
  "checked": "2026-12-05T21:16:02Z",
  "catalog": "2026-11-23",
  "fromCache": false,
  "manager": { "version": "1.1.0", "latest": "1.1.0", "exe": "C:\\Games\\RQ Manager\\rq-manager.exe" },
  "rqmod": { "latest": "2.85.0", "stage": "Public Beta", "published": "2026-12-20",
             "notes": "https://github.com/RQ-Modding/RQ-Mod/releases/tag/v2.85.0" },
  "mods": {
    "binoculars": { "latest": "1.2.4", "loader": "2.56.0", "published": "2026-11-18",
                    "notes": "https://github.com/RQ-Modding/binoculars/releases/tag/v1.2.4" }
  }
}
```

A newer `format` is one an older RQ MOD leaves alone.

## Building

On Windows with [MSYS2](https://www.msys2.org/), in its UCRT64 shell:

```
pacman -S --needed base-devel mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-meson mingw-w64-ucrt-x86_64-pkg-config mingw-w64-ucrt-x86_64-SDL2 mingw-w64-ucrt-x86_64-zlib
meson setup build --buildtype=release
ninja -C build
```

`build/rq-manager.exe` is linked statically and needs no DLL beside it. A push to `main` builds the
release zip as a workflow artifact; a tag `v<version>` matching `meson.build` publishes it as a
release.

## License

GPL-2.0-or-later (`COPYING`). What it is built from is in `CREDITS.md`.

## Community

- [RQ MOD on Discord](https://discord.gg/maCKqfTGne), the official server: questions, bugs and ideas
- [Rance & Alicesoft Western Community](https://discord.gg/RANCE) on Discord
- This repository's issues
