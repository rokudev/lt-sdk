# LVGL upstream

This directory is a copy of LVGL, https://github.com/lvgl/lvgl, at commit
`7ef0e387a9b33208e3f7d0a64977c8f021159b30` (v9.6.0 plus 174 commits).

Only what the LT build uses is kept: `src/`, `include/`, the top level headers, `Kconfig`, the license
files and this `roku-lt-port/` directory (the LT configuration, standard library shim and the Roku fonts).
The upstream `tests/`, `demos/`, `examples/`, `docs/`, `scripts/`, `env_support/`, `libs/` and the
other build system files were left out.  To update, replace `src/`, `include/` and the headers from a newer
checkout and rebuild.
