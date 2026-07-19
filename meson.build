project('ddm', 'c',
  version: '0.2.5',
  license: 'MIT',
  default_options: [
    'c_std=c11',
    'warning_level=2',
    'buildtype=release',
  ],
)

cc = meson.get_compiler('c')
version = meson.project_version()
minimal = get_option('minimal')

# ---------------------------------------------------------------------------
# Dependencies — every package is declared here so `meson setup` reports each
# one's found/missing status up front.
# ---------------------------------------------------------------------------

# Always required: base greeter (DRM/KMS + libinput + PAM auth) and ddmc
# (the offline STE2 theme compiler) both need these.
dep_xkbcommon  = dependency('xkbcommon')
dep_pam        = dependency('pam')
dep_libdrm     = dependency('libdrm')
dep_gbm        = dependency('gbm')
dep_libinput   = dependency('libinput')
dep_egl        = dependency('egl')
dep_glesv2     = dependency('glesv2')
dep_libudev    = dependency('libudev')
dep_m          = cc.find_library('m', required: true)

# ddmc always needs font shaping + fontconfig lookup, regardless of the
# `minimal` greeter build (theme.ddmt is compiled ahead of time, offline).
dep_freetype2  = dependency('freetype2')
dep_fontconfig = dependency('fontconfig')

# Only the dev/full greeter (minimal=false) links the Wayland overlay path
# (zwlr_layer_shell_v1 client, for previewing the greeter inside a running
# wlroots compositor like dwl/Hyprland/Sway instead of a bare DRM/KMS VT).
dep_wayland_client = dependency('wayland-client', required: not minimal)
dep_wayland_egl    = dependency('wayland-egl', required: not minimal)

# No librsvg/cairo dependency, anywhere, on purpose: DDM is a Wayland/DRM
# client only. Logos are PNG-only (src/image.c), and the greeter pointer is
# drawn by the UI instead of loading external cursor formats.

systemd_dep = dependency('systemd', required: false)

summary({
  'minimal (DRM/KMS-only, no Wayland dev overlay)': minimal,
}, section: 'Build configuration', bool_yn: true)

summary({
  'xkbcommon':  dep_xkbcommon,
  'pam':        dep_pam,
  'libdrm':     dep_libdrm,
  'gbm':        dep_gbm,
  'libinput':   dep_libinput,
  'egl':        dep_egl,
  'glesv2':     dep_glesv2,
  'libudev':    dep_libudev,
  'libm':       dep_m,
  'freetype2':  dep_freetype2,
  'fontconfig': dep_fontconfig,
}, section: 'Required dependencies', bool_yn: true)

summary({
  'wayland-client': minimal ? 'skipped (minimal=true)' : dep_wayland_client.found(),
  'wayland-egl':    minimal ? 'skipped (minimal=true)' : dep_wayland_egl.found(),
}, section: 'Wayland dev-overlay dependencies (minimal=false)')

# ---------------------------------------------------------------------------
# Sources
# ---------------------------------------------------------------------------

common_src = files(
  'src/main.c', 'src/auth.c', 'src/session.c', 'src/ui.c', 'src/config.c',
  'src/vt.c', 'src/drm.c', 'src/renderer.c', 'src/input.c', 'src/ste2.c',
  'src/imgscale.c', 'src/exec.c', 'src/cursor.c',
)

ddm_deps = [
  dep_xkbcommon, dep_pam, dep_libdrm, dep_gbm, dep_libinput,
  dep_egl, dep_glesv2, dep_libudev, dep_m,
]
ddm_c_args = ['-DDDM_VERSION="' + version + '"']

if minimal
  ddm_src = common_src + files('src/font_min.c')
  ddm_c_args += '-DDDM_MINIMAL'
else
  ddm_src = common_src + files(
    'src/font.c', 'src/theme.c', 'src/wayland.c',
    'src/wlr-layer-shell-unstable-v1.c', 'src/image.c',
  )
  ddm_deps += [dep_freetype2, dep_fontconfig, dep_wayland_client, dep_wayland_egl]
endif

ddm_exe = executable('ddm', ddm_src,
  c_args: ddm_c_args,
  dependencies: ddm_deps,
  install: true,
)

ddmc_exe = executable('ddmc',
  files('src/ddmc.c', 'src/config.c', 'src/imgscale.c', 'src/exec.c', 'src/image.c'),
  dependencies: [dep_freetype2, dep_fontconfig, dep_m],
  install: true,
)

# ---------------------------------------------------------------------------
# theme.ddmt — precompiled STE2 theme blob, built by running ddmc against
# theme.toml. ddmc's OS-logo auto-detect looks for a relative "logos/" dir
# first, so this runs with the source directory as its working directory,
# same working directory used by manual ddmc theme compilation.
# ---------------------------------------------------------------------------

theme_ddmt = custom_target('theme.ddmt',
  input: 'theme.toml',
  output: 'theme.ddmt',
  command: [
    find_program('sh'), '-c', 'cd "$1" && exec "$2" "$3" -o "$5/$4"', 'sh',
    meson.current_source_dir(), ddmc_exe, '@INPUT@', '@OUTPUT@',
    meson.current_build_dir(),
  ],
  build_by_default: true,
  install: true,
  install_dir: '/etc/ddm',
)

# ---------------------------------------------------------------------------
# Install: PAM config, main theme.toml (editable copy), systemd unit, and the
# OS-detected logo.
# ---------------------------------------------------------------------------

install_data('theme.toml', install_dir: '/etc/ddm')
install_data('pam/ddm', install_dir: '/etc/pam.d')

systemd_unit_dir = get_option('systemd_unit_dir')
if systemd_unit_dir == ''
  systemd_unit_dir = get_option('prefix') / 'lib' / 'systemd' / 'system'
endif

configure_file(
  input: 'ddm.service',
  output: 'ddm.service',
  configuration: {'BINDIR': get_option('prefix') / get_option('bindir')},
  install_dir: systemd_unit_dir,
)

# The OS logo (see ddmc --os-logo) is picked at install time, not build
# time, because its destination filename (<distro-id>.png) is only known
# once ddmc has run — a plain install_data can't express that, so this is
# a small install script instead of another string-built sed one-liner.
meson.add_install_script('meson-install-logo.sh',
  ddmc_exe.full_path(), get_option('datadir') / 'ddm' / 'logos')

summary({
  'prefix':           get_option('prefix'),
  'bindir':           get_option('prefix') / get_option('bindir'),
  'sysconfdir':       '/etc',
  'systemd unit dir': systemd_unit_dir,
  'systemd.pc found': systemd_dep.found(),
}, section: 'Install paths')
