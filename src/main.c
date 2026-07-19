#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/wait.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <sys/stat.h>
#include <errno.h>
#include <linux/input.h>

#include <gbm.h>
#include <xf86drm.h>
#include "config.h"
#include "auth.h"
#include "session.h"
#include "vt.h"
#include "drm.h"
#include "renderer.h"
#include "font.h"
#include "input.h"
#include "ui.h"
#include "cursor.h"
#include "ste2.h"
#ifndef DDM_MINIMAL
#include <wayland-client.h>
#include "theme.h"
#include "wayland.h"
#endif

#define MAX_EVENTS 8
#define DDM_SESSION_VT 7
#define DDM_STATE_DIR "/var/lib/ddm"
#define DDM_STATE_FILE DDM_STATE_DIR "/state"

static int running = 1;
static int timer_fd = -1;
static int vt_fd = -1;
static int drm_fd = -1;

struct ddm_state {
    char username[64];
    char session[64];
};

struct backend {
    int is_drm;
    union {
        struct ddm_gbm *gbm;
#ifndef DDM_MINIMAL
        struct ddm_wayland *wl;
#endif
    };
};

static void do_login(struct ui_state *ui, struct backend *backend);

static void sigusr1_handler(int sig)
{
    (void)sig;
}

static void sigterm_handler(int sig)
{
    (void)sig;
    running = 0;
}

static void set_cursor_timer(void)
{
    if (timer_fd < 0) return;
    struct itimerspec its = {
        .it_value = { .tv_sec = 0, .tv_nsec = 500000000 },
        .it_interval = { .tv_sec = 0, .tv_nsec = 500000000 },
    };
    timerfd_settime(timer_fd, 0, &its, NULL);
}

static void set_autologin_timer(void)
{
    if (timer_fd < 0) return;
    struct itimerspec its = {
        .it_value = { .tv_sec = 1, .tv_nsec = 0 },
        .it_interval = { .tv_sec = 1, .tv_nsec = 0 },
    };
    timerfd_settime(timer_fd, 0, &its, NULL);
}

static void clear_timer(void)
{
    if (timer_fd < 0) return;
    struct itimerspec its = {0};
    timerfd_settime(timer_fd, 0, &its, NULL);
}

static void trim_line(char *s)
{
    s[strcspn(s, "\r\n")] = '\0';
}

static void state_load(struct ddm_state *state)
{
    memset(state, 0, sizeof(*state));

    FILE *f = fopen(DDM_STATE_FILE, "r");
    if (!f)
        return;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        trim_line(line);
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        const char *key = line;
        const char *val = eq + 1;
        if (strcmp(key, "user") == 0)
            strncpy(state->username, val, sizeof(state->username) - 1);
        else if (strcmp(key, "session") == 0)
            strncpy(state->session, val, sizeof(state->session) - 1);
    }
    fclose(f);
}

static int safe_state_value(const char *s)
{
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c == '=')
            return 0;
    }
    return 1;
}

static void state_save(const char *username, const char *session)
{
    if (!username || !username[0] || !session || !session[0])
        return;
    if (!safe_state_value(username) || !safe_state_value(session))
        return;

    if (mkdir(DDM_STATE_DIR, 0755) < 0 && errno != EEXIST)
        return;

    FILE *f = fopen(DDM_STATE_FILE ".tmp", "w");
    if (!f)
        return;
    fprintf(f, "user=%s\nsession=%s\n", username, session);
    fclose(f);
    rename(DDM_STATE_FILE ".tmp", DDM_STATE_FILE);
}

static void do_render(struct ddm_renderer *r, struct ui_state *ui,
                      struct backend *backend)
{
    static int last_input_mode = -1;

    if (vt_fd >= 0 && ui->input_mode == INPUT_PASSWORD) {
        if (last_input_mode != INPUT_PASSWORD)
            vt_scrub(vt_fd);
        else
            vt_console_shield(vt_fd);
    }
    last_input_mode = ui->input_mode;

    ui_render(ui, r);
    if (!renderer_swap(r)) return;

    if (backend->is_drm) {
        struct ddm_gbm *gbm = backend->gbm;
        struct gbm_bo *bo = renderer_lock_front(r);
        if (bo) {
            drm_flip(gbm, bo);
            if (gbm->previous_bo)
                gbm_surface_release_buffer(gbm->surface, gbm->previous_bo);
            gbm->previous_bo = bo;
        }
    }
#ifndef DDM_MINIMAL
    else {
        wayland_flush(backend->wl);
    }
#endif
}

static void handle_ui_action(enum ui_action act, struct ui_state *ui,
                             struct backend *backend)
{
    switch (act) {
    case UI_LOGIN:
        do_login(ui, backend);
        break;
    case UI_POWEROFF:
        if (fork() == 0) {
            execl("/usr/bin/systemctl", "systemctl", "poweroff", NULL);
            _exit(1);
        }
        break;
    case UI_REBOOT:
        if (fork() == 0) {
            execl("/usr/bin/systemctl", "systemctl", "reboot", NULL);
            _exit(1);
        }
        break;
    case UI_SUSPEND:
        if (fork() == 0) {
            execl("/usr/bin/systemctl", "systemctl", "suspend", NULL);
            _exit(1);
        }
        break;
    default:
        break;
    }
}

static int wait_for_vt_return(int nr)
{
    struct timespec delay = {
        .tv_sec = 0,
        .tv_nsec = 100000000,
    };

    while (running && vt_fd >= 0 && vt_get_active_nr(vt_fd) != nr)
        nanosleep(&delay, NULL);

    return running && vt_fd >= 0 ? 0 : -1;
}

static int drm_switch_vt(struct ddm_input *input, int *input_fd, int epoll_fd,
                         int target_vt, int enable_numlock,
                         struct ddm_renderer *renderer, struct ui_state *ui,
                         struct backend *backend)
{
    struct epoll_event ev_input = {
        .events = EPOLLIN,
    };
    int greeter_vt;

    if (!backend->is_drm || vt_fd < 0 || target_vt < 1)
        return 0;

    greeter_vt = vt_get_active_nr(vt_fd);
    if (target_vt == greeter_vt)
        return 0;

    fprintf(stderr, "ddm: switching to tty%d\n", target_vt);
    fflush(stderr);

    if (*input_fd >= 0)
        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, *input_fd, NULL);
    input_destroy(input);
    *input_fd = -1;

    drmDropMaster(drm_fd);
    vt_set_text(vt_fd);
    vt_give_control(vt_fd);
    vt_prepare_console(target_vt);
    vt_activate(vt_fd, target_vt);

    if (wait_for_vt_return(greeter_vt) < 0)
        return -1;

    vt_take_control(vt_fd);
    vt_set_graphics(vt_fd);
    vt_scrub(vt_fd);
    if (drm_fd >= 0 && drmSetMaster(drm_fd) < 0)
        fprintf(stderr, "ddm: drmSetMaster after VT return failed: %s\n",
                strerror(errno));

    if (input_init(input, enable_numlock) < 0) {
        fprintf(stderr, "ddm: input reinit after VT return failed\n");
        return -1;
    }
    *input_fd = input_get_fd(input);
    ev_input.data.fd = *input_fd;
    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, *input_fd, &ev_input) < 0) {
        fprintf(stderr, "ddm: epoll add input after VT return failed: %s\n",
                strerror(errno));
        input_destroy(input);
        *input_fd = -1;
        return -1;
    }

    do_render(renderer, ui, backend);
    return 0;
}

static void session_pre_fork(struct backend *backend, int session_vt)
{
    if (!backend->is_drm) return;
    (void)session_vt;
    drmDropMaster(drm_fd);
    vt_give_control(vt_fd);
    vt_clear(vt_fd);
    vt_set_text(vt_fd);
}

static void session_activate_vt(struct backend *backend, int session_vt)
{
    if (!backend->is_drm || session_vt <= 0) return;
    vt_prepare_graphics_console(session_vt);
    vt_activate(vt_fd, session_vt);
    vt_prepare_graphics_console(session_vt);
}

static void session_free_opts(struct session_opts *opts)
{
    if (!opts->pam_env) return;
    for (int i = 0; opts->pam_env[i]; i++)
        free(opts->pam_env[i]);
    free(opts->pam_env);
    opts->pam_env = NULL;
}

static void do_login(struct ui_state *ui, struct backend *backend)
{
    if (ui->username_len <= 0) {
        fprintf(stderr, "ddm: login skipped (empty username)\n");
        fflush(stderr);
        return;
    }

    if (ui->session_count <= 0) {
        fprintf(stderr, "ddm: login skipped (no session found)\n");
        fflush(stderr);
        snprintf(ui->message, sizeof(ui->message),
                 "No session found — install a desktop environment");
        ui->field_dirty = 1;
        return;
    }

    fprintf(stderr, "ddm: authenticating '%s'...\n", ui->username);
    fflush(stderr);

    struct ddm_session *sess = auth_login(ui->username, ui->password);
    ui->password_len = 0;
    memset(ui->password, 0, sizeof(ui->password));

    if (!sess) {
        fprintf(stderr, "ddm: login failed for '%s'\n", ui->username);
        fflush(stderr);
        snprintf(ui->message, sizeof(ui->message), "Authentication failed");
        ui->input_mode = INPUT_PASSWORD;
        ui->field_dirty = 1;
        return;
    }

    const char *cmd = ui->sessions[ui->selected_session].exec;
    fprintf(stderr, "ddm: login ok for '%s', launching '%s'\n",
            ui->username, cmd);
    fflush(stderr);
    state_save(ui->username, ui->sessions[ui->selected_session].name);
    struct session_opts opts = {
        .desktop_name = ui->sessions[ui->selected_session].name,
        .vt_nr = DDM_SESSION_VT,
    };

    /* Release DRM master + restore tty1 first. Prepare tty7 in graphics mode
     * before activating it so startup output never appears as a text console. */
    session_pre_fork(backend, opts.vt_nr);
    if (backend->is_drm && session_prepare_vt(&opts) < 0) {
        fprintf(stderr, "ddm: failed to prepare tty%d for session\n",
                opts.vt_nr);
        auth_close(sess);
        _exit(1);
    }
    if (auth_open_session(sess, opts.vt_nr, opts.desktop_name) < 0) {
        fprintf(stderr, "ddm: PAM session open failed after auth\n");
        auth_close(sess);
        _exit(1);
    }
    opts.pam_env = auth_get_env(sess);
    session_activate_vt(backend, opts.vt_nr);
    session_launch(ui->username, cmd, &opts);

    fprintf(stderr, "ddm: session launch failed\n");
    auth_close(sess);
    session_free_opts(&opts);
    _exit(1);
}

static void drm_cleanup_vt(void)
{
    if (vt_fd >= 0) {
        vt_set_text(vt_fd);
        vt_give_control(vt_fd);
    }
}

static int init_drm(struct ddm_renderer **renderer, struct backend *backend,
                    int *screen_w, int *screen_h)
{
    vt_fd = vt_open();
    if (vt_fd < 0) {
        fprintf(stderr, "main: DRM mode needs root on a bare TTY (e.g. via systemd on tty1)\n");
        return -1;
    }
    vt_take_control(vt_fd);
    vt_set_graphics(vt_fd);
    vt_scrub(vt_fd);

    struct ddm_output *output = NULL;
    drm_fd = drm_find_device_with_output(&output);
    if (drm_fd < 0) {
        drm_cleanup_vt();
        fprintf(stderr, "main: no DRM device with a connected display (need KMS/root and an active connector)\n");
        return -1;
    }

    struct ddm_gbm *gbm = drm_init_gbm(output);
    if (!gbm) {
        close(drm_fd);
        drm_fd = -1;
        free(output);
        drm_cleanup_vt();
        return -1;
    }

    *screen_w = output->width;
    *screen_h = output->height;

    *renderer = renderer_create(gbm->dev, gbm->surface, *screen_w, *screen_h);
    if (!*renderer) {
        drm_destroy(gbm);
        close(drm_fd);
        drm_fd = -1;
        drm_cleanup_vt();
        return -1;
    }

    backend->is_drm = 1;
    backend->gbm = gbm;
    return 0;
}

#ifndef DDM_MINIMAL
static void config_load_mode(struct ddm_config *cfg, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char key[64], val[64];
        if (sscanf(line, " %63s = %63s", key, val) != 2 ||
            strcmp(key, "mode") != 0)
            continue;
        size_t len = strlen(val);
        if (len >= 2 && val[0] == '"' && val[len - 1] == '"') {
            val[len - 1] = '\0';
            memmove(val, val + 1, len - 1);
        }
        strncpy(cfg->mode, val, sizeof(cfg->mode) - 1);
        cfg->mode[sizeof(cfg->mode) - 1] = '\0';
        break;
    }
    fclose(f);
}

static int init_wayland(struct ddm_renderer **renderer, struct backend *backend,
                        int *screen_w, int *screen_h)
{
    struct ddm_wayland *wl = calloc(1, sizeof(struct ddm_wayland));
    if (!wl) return -1;

    if (wayland_connect(wl) < 0) {
        free(wl);
        return -1;
    }

    if (wayland_create_surface(wl) < 0) {
        wayland_destroy(wl);
        free(wl);
        return -1;
    }

    *screen_w = wl->width;
    *screen_h = wl->height;

    *renderer = renderer_create_wl(wl->display, wl->egl_window,
                                   *screen_w, *screen_h);
    if (!*renderer) {
        wayland_destroy(wl);
        free(wl);
        return -1;
    }

    backend->is_drm = 0;
    backend->wl = wl;
    return 0;
}
#endif

static const char *ste2_resolve(const char *explicit)
{
    static const char *defaults[] = {
        "/etc/ddm/theme.ddmt",
        "/etc/ddm/theme.ste2",
        NULL,
    };

    if (explicit && access(explicit, R_OK) == 0)
        return explicit;
    for (int i = 0; defaults[i]; i++) {
        if (access(defaults[i], R_OK) == 0)
            return defaults[i];
    }
    return NULL;
}

static int load_theme(struct ddm_config *config, const char *config_path,
                      const char *ste2_explicit,
                      struct ddm_images *images, struct ddm_font **font,
                      int screen_w, int screen_h)
{
    const char *ste2 = ste2_resolve(ste2_explicit);

#ifdef DDM_MINIMAL
    (void)config_path;
    if (!ste2) {
        fprintf(stderr, "main: STE2 theme required — run: ddmc theme.toml -o theme.ddmt\n");
        return -1;
    }
    config_init_defaults(config);
    if (ste2_load(ste2, config, images, font, screen_w, screen_h) < 0)
        return -1;
    config_load_sessions(config);
    return 0;
#else
    if (ste2) {
        config_init_defaults(config);
        if (ste2_load(ste2, config, images, font, screen_w, screen_h) == 0) {
            config_load_mode(config, config_path);
            config_load_sessions(config);
            return 0;
        }
        fprintf(stderr, "main: STE2 load failed, falling back to TOML\n");
    }

    config_load(config, config_path);
    const char *font_spec = config->theme.font_path[0]
                              ? config->theme.font_path
                              : config->theme.font_name;
    *font = font_load(font_spec, config->theme.font_size);
    if (!*font)
        return -1;
    theme_load_images(images, &config->theme, screen_w, screen_h);
    return 0;
#endif
}

int main(int argc, char *argv[])
{
    const char *config_path = "/etc/ddm/theme.toml";
    const char *ste2_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            printf("DDM %s — stateless login bootstrapper\n", DDM_VERSION);
            printf("A standalone Wayland-era graphical login bootstrapper.\n");
            printf("See README.md for testing and configuration.\n\n");
            printf("Usage: ddm [options]\n\n");
            printf("Options:\n");
            printf("  --ste2 PATH    STE2 theme blob (default: /etc/ddm/theme.ddmt)\n");
#ifndef DDM_MINIMAL
            printf("  --config PATH  TOML fallback (default: /etc/ddm/theme.toml)\n");
            printf("  --help         Show this help and exit\n\n");
            printf("Dev backend (theme.toml mode = \"wayland\"):\n");
            printf("  wayland  Overlay via zwlr_layer_shell_v1\n");
#else
            printf("  --help         Show this help and exit\n");
#endif
            printf("\nProduction: DRM/KMS + precompiled STE2 theme (ddmc)\n");
            return 0;
        }
        if (strcmp(argv[i], "--ste2") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ddm: --ste2 requires a path\n");
                return 1;
            }
            ste2_path = argv[++i];
            continue;
        }
#ifndef DDM_MINIMAL
        if (strcmp(argv[i], "--config") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "ddm: --config requires a path\n");
                return 1;
            }
            config_path = argv[++i];
            continue;
        }
#endif
        fprintf(stderr, "ddm: unknown option '%s' (try --help)\n", argv[i]);
        return 1;
    }

    signal(SIGUSR1, sigusr1_handler);
    signal(SIGINT, SIG_IGN);
    signal(SIGTERM, sigterm_handler);
    setlinebuf(stderr);

    struct ddm_config config;
    config_init_defaults(&config);

#ifndef DDM_MINIMAL
    config_load_mode(&config, config_path);
    int is_wayland = strcmp(config.mode, "wayland") == 0;
#else
    int is_wayland = 0;
#endif

    struct ddm_renderer *renderer = NULL;
    struct backend backend = {0};
    int screen_w = 0, screen_h = 0;

#ifndef DDM_MINIMAL
    if (is_wayland) {
        if (init_wayland(&renderer, &backend, &screen_w, &screen_h) < 0) {
            fprintf(stderr, "main: Wayland init failed, falling back to DRM\n");
            is_wayland = 0;
        }
    }
#endif

    if (!is_wayland) {
        if (init_drm(&renderer, &backend, &screen_w, &screen_h) < 0) {
            fprintf(stderr, "main: DRM init failed\n");
#ifndef DDM_MINIMAL
            fprintf(stderr, "hint: dev overlay — mode = \"wayland\" in %s\n",
                    config_path);
#endif
            return 1;
        }
    }

    struct ddm_font *font   = NULL;
    struct ddm_images images = {0};

    if (load_theme(&config, config_path, ste2_path, &images, &font,
                   screen_w, screen_h) < 0) {
        ddm_images_free(&images);
        renderer_destroy(renderer);
        if (backend.is_drm) drm_destroy(backend.gbm);
#ifndef DDM_MINIMAL
        else { wayland_destroy(backend.wl); free(backend.wl); }
#endif
        if (!is_wayland) { vt_set_text(vt_fd); vt_give_control(vt_fd); }
        return 1;
    }

    struct ddm_state state;
    state_load(&state);
    if (state.session[0])
        strncpy(config.default_session, state.session,
                sizeof(config.default_session) - 1);

    struct ui_state ui;
    ui_init(&ui, &config, &images, font);
    ui.screen_w = screen_w;
    ui.screen_h = screen_h;
    ui.pointer_x = screen_w / 2.0;
    ui.pointer_y = screen_h / 2.0;

    if (!config.autologin_user[0] && state.username[0]) {
        strncpy(ui.username, state.username, sizeof(ui.username) - 1);
        ui.username[sizeof(ui.username) - 1] = '\0';
        ui.username_len = strlen(ui.username);
        ui.input_mode = INPUT_USER_PICK;
        ui.field_dirty = 1;
    }

    fprintf(stderr, "ddm: %s %dx%d\n",
            is_wayland ? "wayland" : "drm", screen_w, screen_h);

    ui_init_fbo(&ui, renderer);

    struct ddm_cursor mouse_cursor;
    cursor_load(&mouse_cursor);
    ui.mouse_cursor = &mouse_cursor;

    int input_fd = -1;
    struct ddm_input input;
#ifndef DDM_MINIMAL
    if (is_wayland) {
        input_fd = wayland_get_fd(backend.wl);
    } else
#endif
    {
        if (input_init(&input, config.enable_numlock) < 0) {
            fprintf(stderr, "main: input init failed\n");
            ddm_images_free(&images);
            font_destroy(font);
            renderer_destroy(renderer);
            drm_destroy(backend.gbm);
            vt_set_text(vt_fd); vt_give_control(vt_fd);
            return 1;
        }
        input_fd = input_get_fd(&input);
    }

    timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (timer_fd < 0) {
        fprintf(stderr, "main: timerfd_create failed\n");
        if (!is_wayland) input_destroy(&input);
        font_destroy(font);
        renderer_destroy(renderer);
        if (backend.is_drm) drm_destroy(backend.gbm);
#ifndef DDM_MINIMAL
        else { wayland_destroy(backend.wl); free(backend.wl); }
#endif
        if (!is_wayland) { vt_set_text(vt_fd); vt_give_control(vt_fd); }
        return 1;
    }

    int epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd < 0) {
        fprintf(stderr, "main: epoll_create1 failed\n");
        close(timer_fd);
        if (!is_wayland) input_destroy(&input);
        font_destroy(font);
        renderer_destroy(renderer);
        if (backend.is_drm) drm_destroy(backend.gbm);
#ifndef DDM_MINIMAL
        else { wayland_destroy(backend.wl); free(backend.wl); }
#endif
        if (!is_wayland) { vt_set_text(vt_fd); vt_give_control(vt_fd); }
        return 1;
    }

    struct epoll_event ev_input = {
        .events = EPOLLIN,
        .data = { .fd = input_fd },
    };
    struct epoll_event ev_timer = {
        .events = EPOLLIN,
        .data = { .fd = timer_fd },
    };

    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, input_fd, &ev_input);
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, timer_fd, &ev_timer);

    if (ui.autologin_active)
        set_autologin_timer();

    do_render(renderer, &ui, &backend);
    set_cursor_timer();

    while (running) {
        struct epoll_event events[MAX_EVENTS];
        int nfds = epoll_wait(epoll_fd, events, MAX_EVENTS, -1);
        if (nfds < 0) {
            if (errno == EINTR) continue;
            break;
        }

        for (int i = 0; i < nfds; i++) {
            if (events[i].data.fd == input_fd) {
#ifndef DDM_MINIMAL
                if (is_wayland) {
                    wl_display_dispatch(backend.wl->display);
                    struct ddm_wayland_event wev;
                    int dirty = 0;
                    while (wayland_dispatch(backend.wl, &wev)) {
                        enum ui_action act = UI_NONE;
                        if (wev.type == 0) {
                            act = ui_key(&ui, wev.key_sym,
                                         wev.key_pressed, wev.utf8);
                            set_cursor_timer();
                        } else if (wev.type == 1) {
                            act = ui_pointer_absolute(&ui, wev.cursor_x,
                                                      wev.cursor_y);
                        } else if (wev.type == 2) {
                            act = ui_pointer_button(&ui, wev.button,
                                                    wev.button_pressed);
                        } else if (wev.type == 3) {
                            ui_pointer_absolute(&ui, wev.cursor_x,
                                                wev.cursor_y);
                            act = ui_pointer_button(&ui, wev.button,
                                                    wev.button_pressed);
                        }
                        dirty = 1;
                        handle_ui_action(act, &ui, &backend);
                    }
                    /* Coalesce: a single mouse-motion burst can queue many
                     * events per epoll wake. Rendering (and swapping/
                     * flushing) after every one of them made the cursor
                     * lag behind real input — one render per drained
                     * batch is enough and stays perceptually instant. */
                    if (dirty)
                        do_render(renderer, &ui, &backend);
                } else
#endif
                {
                    struct ddm_input_event ev;
                    int dirty = 0;
                    while (input_dispatch(&input, &ev)) {
                        enum ui_action act = UI_NONE;
                        if (ev.type == DDM_INPUT_KEY) {
                            act = ui_key(&ui, ev.key_sym, ev.key_pressed, ev.utf8);
                            set_cursor_timer();
                        } else if (ev.type == DDM_INPUT_POINTER_MOTION) {
                            act = ui_pointer_motion(&ui, ev.delta_x, ev.delta_y);
                        } else if (ev.type == DDM_INPUT_POINTER_BUTTON) {
                            act = ui_pointer_button(&ui, ev.button, ev.button_pressed);
                        } else if (ev.type == DDM_INPUT_TOUCH_BUTTON) {
                            ui_pointer_absolute(&ui,
                                                ev.cursor_x * ui.screen_w,
                                                ev.cursor_y * ui.screen_h);
                            act = ui_pointer_button(&ui, ev.button,
                                                    ev.button_pressed);
                        } else if (ev.type == DDM_INPUT_TOUCH_MOTION) {
                            act = ui_pointer_absolute(&ui,
                                                      ev.cursor_x * ui.screen_w,
                                                      ev.cursor_y * ui.screen_h);
                        } else if (ev.type == DDM_INPUT_VT_SWITCH) {
                            ui.autologin_active = 0;
                            if (drm_switch_vt(&input, &input_fd, epoll_fd,
                                              ev.vt_nr, config.enable_numlock,
                                              renderer, &ui, &backend) < 0)
                                running = 0;
                            dirty = 1;
                            break;
                        }
                        dirty = 1;
                        handle_ui_action(act, &ui, &backend);
                    }
                    if (dirty)
                        do_render(renderer, &ui, &backend);
                }
            }

            if (events[i].data.fd == timer_fd) {
                uint64_t exp;
                ssize_t nr = read(timer_fd, &exp, sizeof(exp));
                (void)nr;

                ui.cursor_visible = !ui.cursor_visible;
                ui.cursor_toggle++;

                if (ui.autologin_active) {
                    struct timespec now;
                    clock_gettime(CLOCK_MONOTONIC, &now);
                    long elapsed = now.tv_sec - ui.autologin_start.tv_sec;
                    if (elapsed >= ui.autologin_delay) {
                        ui.autologin_active = 0;
                        clear_timer();

                        if (ui.session_count <= 0) {
                            fprintf(stderr, "ddm: autologin skipped (no session found)\n");
                            continue;
                        }

                        struct ddm_session *sess =
                            auth_autologin(ui.username);
                        if (!sess) continue;

                        const char *cmd = ui.sessions[ui.selected_session].exec;
                        state_save(ui.username,
                                   ui.sessions[ui.selected_session].name);
                        struct session_opts opts = {
                            .desktop_name = ui.sessions[ui.selected_session].name,
                            .vt_nr = DDM_SESSION_VT,
                        };

                        /* Release tty1 first, prepare tty7 in graphics mode,
                         * then switch to it without exposing the text console. */
                        session_pre_fork(&backend, opts.vt_nr);
                        if (backend.is_drm && session_prepare_vt(&opts) < 0) {
                            fprintf(stderr, "ddm: failed to prepare tty%d for session\n",
                                    opts.vt_nr);
                            auth_close(sess);
                            _exit(1);
                        }
                        if (auth_open_session(sess, opts.vt_nr,
                                              opts.desktop_name) < 0) {
                            fprintf(stderr, "ddm: PAM session open failed after auth\n");
                            auth_close(sess);
                            _exit(1);
                        }
                        opts.pam_env = auth_get_env(sess);
                        session_activate_vt(&backend, opts.vt_nr);
                        session_launch(ui.username, cmd, &opts);

                        auth_close(sess);
                        session_free_opts(&opts);
                        _exit(1);
                    }
                }

                do_render(renderer, &ui, &backend);
            }
        }
    }

    close(epoll_fd);
    close(timer_fd);
    if (!is_wayland) input_destroy(&input);
    ui_destroy_fbo(&ui);
    ddm_images_free(&images);
    font_destroy(font);
    renderer_destroy(renderer);
    if (backend.is_drm) {
        drm_destroy(backend.gbm);
        if (drm_fd >= 0)
            close(drm_fd);
        drm_cleanup_vt();
        close(vt_fd);
        vt_fd = -1;
        drm_fd = -1;
    }
#ifndef DDM_MINIMAL
    else {
        wayland_destroy(backend.wl);
        free(backend.wl);
    }
#endif

    return 0;
}
