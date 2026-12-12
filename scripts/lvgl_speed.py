# PlatformIO pre-build step: compile LVGL with -O2 instead of the project-wide -Os.
# Scrolling a tile redraws the whole work area in software; at -Os a frame took
# 60-125 ms, most of it in LVGL's draw code. The rest of the firmware stays at -Os
# to keep the OTA slot small.
Import("env")  # noqa: F821  (provided by PlatformIO/SCons)


def _lvgl_o2(env, node):
    flags = [f for f in env["CCFLAGS"] if not (isinstance(f, str) and f.startswith("-O"))]
    return env.Object(node, CCFLAGS=flags + ["-O2"])


env.AddBuildMiddleware(_lvgl_o2, "*lvgl*")  # noqa: F821
