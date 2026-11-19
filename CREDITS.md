# Credits

RQ Manager is GPL-2.0-or-later (`COPYING`). It is built from these, each under its own license:

| What | By | License | Where |
| --- | --- | --- | --- |
| [cJSON](https://github.com/DaveGamble/cJSON) | Dave Gamble and contributors | MIT | `src/cJSON.c`, `src/cJSON.h` |
| [Dear ImGui 1.92.9](https://github.com/ocornut/imgui) | Omar Cornut and contributors | MIT | `third_party/cimgui/imgui` |
| [cimgui 1.92.9b](https://github.com/cimgui/cimgui) | Stephan Dilly and contributors | MIT | `third_party/cimgui` |
| [SDL2](https://www.libsdl.org/) | Sam Lantinga and contributors | zlib | linked in |
| [zlib](https://zlib.net/) | Jean-loup Gailly and Mark Adler | zlib | linked in: unpacking the zips |
| The GCC and MinGW-w64 runtime | their authors | GPL-3.0 with the GCC Runtime Library Exception, and others | linked in |

The window's frame, look and `--shot` come from [Rance Browser](https://github.com/RQ-Modding/rance-browser)
(GPL-2.0-or-later). Downloads go through Windows' own WinHTTP and the checks through its BCrypt.

The release zip carries each linked library's license in `licenses/`, as MSYS2 installs them.
