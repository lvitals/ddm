# DDM

DDM is a small graphical login bootstrapper for Wayland. It is a project built around one job: authenticate with PAM, hand the selected Wayland session to the compositor, and leave no greeter process behind.

```
Boot → DDM → PAM auth → exec compositor (in place) → logout → systemd respawns DDM
```

No DDM process after login. The greeter authenticates then **`exec()`s the compositor in place** — the main PID *becomes* the compositor, so nothing lingers. systemd is the supervisor: `ddm.service` is `Restart=always`, so when the compositor exits (logout) a fresh greeter starts.

## Session lifecycle

```
Login → greeter exec()s compositor (no ddm process left)
      → logout (compositor exits) → systemd Restart=always → login screen
```

- Greeter `exec()`s the compositor in place — the main PID becomes the compositor, so **0 MB ddm RSS** during the session (the point of a stateless greeter)
- `exec` closes ddm's DRM/render/input fds (an explicit `exec_close_inherited_fds()` guards it regardless of `O_CLOEXEC`), so no leftover DRM client stalls the compositor's first modeset
- `setsid()` + ignore `SIGHUP` so VT hangups don't disturb the compositor
- **systemd is the supervisor:** `ddm.service` `Restart=always` starts a fresh greeter when the compositor exits
- `StartLimitBurst=5 / 30s` crash-loop guard — falls back to a usable tty instead of flickering forever

## Features

- Direct **DRM/KMS** rendering (primary backend)
- **STE2** precompiled themes — mmap at runtime, zero TOML/font/image parsing in production
- **PAM** authentication
- Session discovery from `/usr/share/wayland-sessions/`
- Mouse/touch session picker, with last successful user/session restored
- OS logo auto-detected at **build time** from `/etc/os-release`
- One-shot execution (~52 KB stripped production binary)
- GLES3 UI with cached panel/field FBOs

## Requirements

**Runtime** (production `ddm`):

- DRM/KMS, EGL/GLES (Mesa), libinput, libxkbcommon, PAM, systemd-libs

**Build** (`ddmc` theme compiler):

- base-devel, FreeType, fontconfig, JetBrains Mono Nerd Font (Arch: `ttf-jetbrains-mono-nerd`)

## Build

```bash
meson setup build --prefix=/usr --buildtype=release -Dminimal=true
meson compile -C build
meson setup build-dev --prefix=/usr -Dminimal=false
meson compile -C build-dev
```

| Meson option | Default | Meaning |
|--------------|---------|---------|
| `minimal=true` | yes | Production: STE2-only, no FreeType/fontconfig at runtime |
| `--prefix=/usr` | no | Install under `/usr` instead of Meson's `/usr/local` default |
| `--buildtype=release` | no | Optimized build |

Build auto-detects host OS logo → baked into `theme.ddmt`. Override with `logo_path` in `theme.toml`.

## Install

```bash
sudo meson install -C build
sudo systemctl enable --now ddm.service
```

Disable another display manager first, for example `sudo systemctl disable --now sddm`.

## Configuration

| File | Role |
|------|------|
| `/etc/ddm/theme.ddmt` | **Production** — precompiled STE2 blob (required) |
| `/etc/ddm/theme.toml` | Source for `ddmc`; edit then recompile |
| `/etc/pam.d/ddm` | PAM authentication stack |

After editing `theme.toml`:

```bash
sudo ddmc /etc/ddm/theme.toml -o /etc/ddm/theme.ddmt
sudo systemctl restart ddm
```

### theme.toml notes

- **No inline comments on value lines** — put `#` comments on their own line (parser strips inline `#` but keep values clean)
- `autologin_user = "name"` — pre-fill username; greeter starts on password field
- `autologin_delay = 0` — wait for password + Enter (non-zero = auto-login without password)

### Login flow

| Step | Action |
|------|--------|
| 1 | Type username (or skip if `autologin_user` set) |
| 2 | **Enter** |
| 3 | Type password (`*` in field) |
| 4 | **Enter** |

After a successful login, DDM stores the last user and selected session in
`/var/lib/ddm/state`. On the next greeter, that user is prefilled and the
username is shown first; press **Enter** or click the name to reveal the password
field. Press **Escape** from the password field to return to username entry.
Click the session combo or press **Down** to open it; press **Tab** to cycle
installed Wayland sessions such as GNOME and dwl.

### Low-RAM theme tips

- Solid `background_color` only (default) — no wallpaper GPU texture
- `bg_max_width` / `bg_max_height` cap wallpaper at compile time (default 1280×720)

## Usage

```bash
ddm --help
ddm --ste2 /path/to/theme.ddmt
```

Dev build only:

```bash
ddm --config ./theme.toml    # TOML fallback
# theme.toml: mode = "wayland"  # overlay inside Hyprland/Sway
```

## Logout

The ddm.service main PID *is* the compositor (DDM exec'd it from the
`.desktop` file — usually `start-hyprland`, not Hyprland alone). When that exits,
the unit's `Restart=always` starts a fresh greeter.

| Hyprland bind | Effect |
|---------------|--------|
| `hl.dsp.exit()` (Super+M) | Exits Hyprland; `start-hyprland` exits on clean shutdown → unit restarts → greeter returns |
| `loginctl terminate-user $USER` | Ends full user session → compositor exits → unit restarts → greeter returns |

If logout shows a black screen or getty instead of DDM, check the journal:

```bash
journalctl -t ddm -b -e          # greeter (syslog)
journalctl -u ddm -b -e          # systemd unit (start/restart)
journalctl -b | rg 'session:'      # either source
```

Expect `session: pid … exec '…' as <user>` right after login; on logout, systemd
restarts the unit and a fresh greeter comes up (`RestartSec=1`).

## Debugging

```bash
journalctl -t ddm -b -e -f
```

After login, confirm no ddm process lingers (the PID became the compositor):

```bash
pgrep -a ddm                     # expect: no output during an active session
pstree -ps "$(pgrep -x Hyprland | head -1)"
# expect: systemd → start-hyprland → Hyprland  (no ddm in the chain)
```

Look for `login ok for '…', launching '/usr/bin/…'` after auth.

## Development overlay

`meson setup build-dev --prefix=/usr -Dminimal=false` + `mode = "wayland"` in `theme.toml` — test UI inside a running compositor without taking over tty1.

## License

MIT — see [LICENSE](LICENSE).
