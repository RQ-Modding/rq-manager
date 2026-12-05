# Changelog

## 1.1.0 (not released)

- **What is newer, for the game.** Each time the Manager reads the list of releases (when its
  window opens and at Try again, and with each command), it writes `rq-manager\updates.json` in the
  game folder: when it looked, the list's date, whether the list is the one read last time because
  the site did not answer, the latest RQ MOD (its version, stage, date and release notes), and each
  mod of the list, installed or not (its latest version, the RQ MOD it needs, its date and release
  notes), with this Manager's version and path. RQ MOD never goes on the network: from 2.85.0 it
  reads this file to say in the game what has a newer release. The file is written through a
  temporary file and a rename, so the game never reads half of one; a list the Manager could not
  read leaves it as it was.
- **`rq-manager check`** reads the list, writes that file and prints it, with no window: for a
  shortcut or a script that keeps the game's news fresh without opening the Manager. Exit code 0
  when written, 1 when the list could not be read or the file could not be written.
- **`--offline`** shows the list read last time without asking the site, in the window and on the
  command line (a test list given with `--catalog` is read as given).

## 1.0.1 (not released)

The first release that 1.0.0 updates itself to.

- **One Manager at a time in a game folder.** Two Managers started on the same folder (two windows,
  or a script that does not wait for the first) could break the install: the second took the step
  the first was in the middle of for one that had stopped halfway, and finished it again under it.
  Now the Manager that changes a folder holds `rq-manager\busy` (Windows deletes it when the
  Manager ends, however it ends); another one waits a moment, then refuses its step with "Another
  RQ Manager is changing this folder", says so above its pages (`"busy": true` in `status`), and
  looks again each second, so it carries on once the first is done. A step that is really stopped
  halfway is still finished at the next start.
- Built with MSYS2's UCRT64 in place of MINGW64: the exe uses Windows' Universal C Runtime
  (`ucrtbase.dll`), which Windows 10 and 11 have (Windows 7 and 8.1 with Microsoft's update for it).

## 1.0.0 (2026-11-19)

The first release, a public beta like RQ MOD.

- Installs, updates and removes RQ MOD in a Rance Quest Magnum folder, from the list of releases the
  docs site publishes (`mods.json`). An update writes only the release's files, removes only the
  files the last release had and this one does not, keeps every other file under `xsystem4` (the
  saves) and keeps the values of your `xsystem4\config.json`.
- Installs, updates, turns off and on and removes the mods of that list. A mod's update keeps the
  files the mod wrote in its own folder. Turning a mod off moves its folder to `rq-manager\off`.
- Back to the last version, for RQ MOD and for each mod, after an update or a removal.
- The rules of each mod's `mod.json`: a newer RQ MOD it needs is installed first, the mods it needs
  come with it, a mod it conflicts with is turned off, a mod another one needs is not turned off
  alone. Each of these is asked first.
- A copy of the save folder offered before a mod that leaves things in the save is installed or
  removed, in `rq-manager\save-copies`.
- Mods installed by hand are listed; one of the list can be updated, and a zip unpacked one folder
  too deep can be moved up.
- Each download is checked against the list's size and SHA-256 before anything is unpacked; zips
  with paths outside their folder are refused. Each step writes to a side folder first and keeps a
  list of its moves, so a step stopped halfway is finished at the next start.
- Nothing changes while the game, Rance Browser or `rqmod-ctl` runs from that folder.
- Updates itself from the same list.
- A command line for scripts and tests (`status`, `install`, `update`, `off`, `on`, `remove`,
  `restore` and more; `--shot` saves a page of the window as a PNG, after the clicks `--click`
  names).
