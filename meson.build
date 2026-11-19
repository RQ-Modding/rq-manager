# RQ Manager: installs, updates, turns off and removes RQ MOD and the mods of its catalog in a
# Rance Quest Magnum folder. Built on Windows with MSYS2 MINGW64; see README.md.
#
#   meson setup build --buildtype=release && ninja -C build
project('rq-manager', 'c', 'cpp',
        version : '1.0.0',
        meson_version : '>= 0.59',
        default_options : ['c_std=c11', 'cpp_std=c++17', 'warning_level=1'])
add_project_arguments('-D_DEFAULT_SOURCE', '-DUNICODE', '-D_UNICODE', '-D_WIN32_WINNT=0x0A00', language : 'c')

zlib = dependency('zlib', static : true)
sdl2 = dependency('sdl2', static : true)
gl = dependency('GL')

# ---- Dear ImGui through cimgui (MIT), vendored in third_party/cimgui, as in Rance Browser ----

cimgui_inc = include_directories('third_party/cimgui', 'third_party/cimgui/imgui',
                                 'third_party/cimgui/imgui/backends')
cimgui_lib = static_library('cimgui',
    ['third_party/cimgui/cimgui.cpp',
     'third_party/cimgui/imgui/imgui.cpp',
     'third_party/cimgui/imgui/imgui_demo.cpp',
     'third_party/cimgui/imgui/imgui_draw.cpp',
     'third_party/cimgui/imgui/imgui_tables.cpp',
     'third_party/cimgui/imgui/imgui_widgets.cpp',
     'src/cimgui_glue.cpp'],
    cpp_args : ['-DCIMGUI_NO_EXPORT', '-DCIMGUI_USE_SDL2', '-DCIMGUI_USE_OPENGL3',
                '-DIMGUI_DISABLE_DEMO_WINDOWS', '-w'],
    include_directories : cimgui_inc,
    dependencies : [sdl2])

executable('rq-manager',
    ['src/main.c', 'src/ui.c', 'src/ops.c', 'src/game.c', 'src/catalog.c', 'src/net.c',
     'src/zip.c', 'src/fs.c', 'src/win.c', 'src/util.c', 'src/png.c', 'src/cJSON.c'],
    c_args : ['-Wno-unused-parameter', '-Wno-sign-compare', '-Wno-missing-field-initializers',
              '-DMANAGER_VERSION="' + meson.project_version() + '"',
              '-DCIMGUI_NO_EXPORT'],
    include_directories : [include_directories('src'), cimgui_inc],
    dependencies : [sdl2, zlib, gl],
    link_with : cimgui_lib,
    link_args : ['-static', '-lstdc++', '-lwinhttp', '-lbcrypt', '-lole32', '-lshell32', '-luuid'],
    win_subsystem : 'windows',
    install : true)
