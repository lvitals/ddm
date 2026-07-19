#include "config.h"
#include "ste2.h"
#include "exec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <ctype.h>

void theme_set_defaults(struct ddm_theme *t)
{
    memset(t, 0, sizeof(*t));
    t->bg        = (struct ddm_color){0.08, 0.08, 0.10, 1.0};
    t->panel_bg  = (struct ddm_color){0.16, 0.16, 0.18, 0.94};
    t->accent    = (struct ddm_color){0.0, 0.75, 1.0, 1.0};
    t->text      = (struct ddm_color){1.0, 1.0, 1.0, 0.9};
    t->field_bg  = (struct ddm_color){0.20, 0.20, 0.22, 1.0};
    t->field_text = (struct ddm_color){1.0, 1.0, 1.0, 0.9};
    strcpy(t->font_name, "JetBrainsMono Nerd Font");
    t->font_path[0] = '\0';
    t->font_size = 18;
    t->panel_width = 500;
    t->corner_radius = 16;
    t->bg_max_w = STE2_BG_MAX_W;
    t->bg_max_h = STE2_BG_MAX_H;
}

static int parse_color(const char *str, struct ddm_color *c)
{
    if (str[0] != '#') return -1;
    unsigned int r, g, b, a = 255;
    if (strlen(str) == 7)
        sscanf(str + 1, "%02x%02x%02x", &r, &g, &b);
    else if (strlen(str) == 9)
        sscanf(str + 1, "%02x%02x%02x%02x", &r, &g, &b, &a);
    else
        return -1;
    c->r = r / 255.0f;
    c->g = g / 255.0f;
    c->b = b / 255.0f;
    c->a = a / 255.0f;
    return 0;
}

static void strip_inline_comment(char *s)
{
    int in_quote = 0;

    for (char *p = s; *p; p++) {
        if (*p == '"')
            in_quote = !in_quote;
        else if (*p == '#' && !in_quote) {
            *p = '\0';
            break;
        }
    }
}

static void trim(char *s)
{
    char *e = s + strlen(s) - 1;
    while (e >= s && (*e == ' ' || *e == '\t' || *e == '\r' || *e == '\n')) *e-- = '\0';
    char *p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static void strip_quotes(char *s)
{
    size_t len = strlen(s);
    if (len >= 2 && ((s[0] == '"' && s[len-1] == '"') ||
                     (s[0] == '\'' && s[len-1] == '\''))) {
        memmove(s, s + 1, len - 2);
        s[len - 2] = '\0';
    }
}

static void copy_string(char *dst, size_t dst_sz, const char *src)
{
    if (dst_sz == 0)
        return;
    snprintf(dst, dst_sz, "%s", src ? src : "");
}

static int try_logo_id(const char *id, struct ddm_theme *t)
{
    if (!id || !id[0])
        return 0;

    static const char *dirs[] = {
        "logos/",
        "/usr/share/ddm/logos/",
        NULL,
    };
    for (int i = 0; dirs[i]; i++) {
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s%s.png", dirs[i], id);
        if (access(path, R_OK) == 0) {
            copy_string(t->logo_path, sizeof(t->logo_path), path);
            return 1;
        }
    }
    return 0;
}

static int read_os_release(char *id, size_t id_sz, char *id_like, size_t like_sz)
{
    const char *paths[] = { "/etc/os-release", "/usr/lib/os-release", NULL };
    FILE *f = NULL;

    id[0] = id_like[0] = '\0';
    for (int i = 0; paths[i]; i++) {
        f = fopen(paths[i], "r");
        if (f)
            break;
    }
    if (!f)
        return -1;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *val = eq + 1;
        trim(line);
        trim(val);
        strip_quotes(val);
        if (strcmp(line, "ID") == 0)
            copy_string(id, id_sz, val);
        else if (strcmp(line, "ID_LIKE") == 0)
            copy_string(id_like, like_sz, val);
    }
    fclose(f);
    return id[0] ? 0 : -1;
}

int config_pick_logo_id(char *id_out, size_t id_sz)
{
    struct ddm_theme t;
    theme_set_defaults(&t);
    if (!config_pick_logo(&t))
        return -1;

    const char *base = strrchr(t.logo_path, '/');
    base = base ? base + 1 : t.logo_path;
    size_t len = strlen(base);
    if (len < 5 || strcmp(base + len - 4, ".png") != 0)
        return -1;

    len -= 4;
    if (len >= id_sz)
        len = id_sz - 1;
    memcpy(id_out, base, len);
    id_out[len] = '\0';
    return 0;
}

int config_pick_logo(struct ddm_theme *t)
{
    if (t->logo_path[0])
        return 1;

    char id[64] = {0}, id_like[256] = {0};
    if (read_os_release(id, sizeof(id), id_like, sizeof(id_like)) < 0)
        return 0;

    if (try_logo_id(id, t))
        return 1;

    for (char *p = id_like; *p; ) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        char token[64];
        size_t n = 0;
        while (*p && *p != ' ' && *p != '\t' && n + 1 < sizeof(token))
            token[n++] = *p++;
        token[n] = '\0';
        if (token[0] && try_logo_id(token, t))
            return 1;
    }

    return 0;
}

/* Read a "Key=value" line's value into out, bounded by out_sz — the copy
 * length comes from out_sz itself, not a separately-maintained width, so
 * the buffer and the read can't drift out of sync. */
static int desktop_field(const char *line, const char *key,
                         char *out, size_t out_sz)
{
    size_t klen = strlen(key);
    if (strncmp(line, key, klen) != 0)
        return 0;
    size_t vlen = strcspn(line + klen, "\r\n");
    if (vlen >= out_sz)
        vlen = out_sz - 1;
    memcpy(out, line + klen, vlen);
    out[vlen] = '\0';
    return 1;
}

static int desktop_bool_true(const char *line, const char *key)
{
    char val[sizeof("false")];
    return desktop_field(line, key, val, sizeof(val)) &&
           strcmp(val, "true") == 0;
}

/* Same rules GDM applies to [Desktop Entry] session files: a Hidden or
 * NoDisplay entry is never offered, and a TryExec= binary that isn't on
 * PATH means the DE isn't actually installed, so skip it too. Without
 * this, a leftover .desktop for an uninstalled DE shows up as a session
 * that fails the moment someone picks it. */
static int session_try_exec_ok(const char *tryexec)
{
    if (!tryexec[0])
        return 1;
    if (tryexec[0] == '/')
        return access(tryexec, X_OK) == 0;

    const char *path = getenv("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin";

    char buf[512];
    const char *p = path;
    while (*p) {
        const char *sep = strchr(p, ':');
        size_t len = sep ? (size_t)(sep - p) : strlen(p);
        if (len > 0 && len + 1 + strlen(tryexec) < sizeof(buf)) {
            memcpy(buf, p, len);
            buf[len] = '/';
            strcpy(buf + len + 1, tryexec);
            if (access(buf, X_OK) == 0)
                return 1;
        }
        if (!sep) break;
        p = sep + 1;
    }
    return 0;
}

static int session_name_cmp(const void *a, const void *b)
{
    return strcmp(((const struct session_entry *)a)->name,
                  ((const struct session_entry *)b)->name);
}

/* GDM lists sessions alphabetically; readdir() order is filesystem-dependent
 * and would otherwise reshuffle the dropdown across reboots. */
static void sort_sessions(struct ddm_config *cfg)
{
    qsort(cfg->sessions, cfg->session_count, sizeof(struct session_entry),
          session_name_cmp);
}

static int session_exists(struct ddm_config *cfg, const char *name,
                          const char *exec)
{
    for (int i = 0; i < cfg->session_count; i++) {
        if (strcmp(cfg->sessions[i].name, name) == 0 &&
            strcmp(cfg->sessions[i].exec, exec) == 0)
            return 1;
    }
    return 0;
}

void scan_sessions(struct ddm_config *cfg, const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;

    struct dirent *e;
    while ((e = readdir(d)) && cfg->session_count < MAX_SESSIONS) {
        char *dot = strrchr(e->d_name, '.');
        if (!dot || strcmp(dot, ".desktop") != 0) continue;

        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);

        FILE *f = fopen(path, "r");
        if (!f) continue;

        char line[256];
        struct session_entry entry = {0};
        char tryexec[MAX_PATH] = {0};
        int hidden = 0;
        while (fgets(line, sizeof(line), f)) {
            if (desktop_field(line, "Name=", entry.name, sizeof(entry.name)))
                continue;
            if (desktop_field(line, "Exec=", entry.exec, sizeof(entry.exec)))
                continue;
            if (desktop_field(line, "TryExec=", tryexec, sizeof(tryexec)))
                continue;
            if (desktop_bool_true(line, "Hidden="))    { hidden = 1; continue; }
            if (desktop_bool_true(line, "NoDisplay=")) { hidden = 1; continue; }
        }
        fclose(f);

        if (entry.name[0] && entry.exec[0] && !hidden &&
            session_try_exec_ok(tryexec)) {
            exec_sanitize_desktop(entry.exec);
            if (!session_exists(cfg, entry.name, entry.exec)) {
                cfg->sessions[cfg->session_count] = entry;
                cfg->session_count++;
            }
        }
    }
    closedir(d);
}

static void scan_xdg_wayland_sessions(struct ddm_config *cfg)
{
    const char *data_dirs = getenv("XDG_DATA_DIRS");
    if (!data_dirs || !data_dirs[0])
        data_dirs = "/usr/local/share:/usr/share";

    char dirs[1024];
    strncpy(dirs, data_dirs, sizeof(dirs) - 1);
    dirs[sizeof(dirs) - 1] = '\0';

    for (char *dir = strtok(dirs, ":");
         dir && cfg->session_count < MAX_SESSIONS;
         dir = strtok(NULL, ":")) {
        if (!dir[0])
            continue;
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s/wayland-sessions", dir);
        scan_sessions(cfg, path);
    }
}

int config_load(struct ddm_config *cfg, const char *path)
{
    memset(cfg, 0, sizeof(*cfg));
    theme_set_defaults(&cfg->theme);
    strcpy(cfg->mode, "drm");

    FILE *f = fopen(path, "r");
    if (!f) goto done;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\0') continue;
        p[strcspn(p, "\r\n")] = '\0';

        char key[64], val[256];
        if (sscanf(p, "%63s = %255[^\n]", key, val) < 2) continue;
        strip_inline_comment(val);
        trim(val);
        strip_quotes(val);
        trim(val);

        struct ddm_theme *t = &cfg->theme;

        if      (strcmp(key, "background_color") == 0)   parse_color(val, &t->bg);
        else if (strcmp(key, "panel_bg_color") == 0)     parse_color(val, &t->panel_bg);
        else if (strcmp(key, "accent_color") == 0)       parse_color(val, &t->accent);
        else if (strcmp(key, "text_color") == 0)         parse_color(val, &t->text);
        else if (strcmp(key, "field_bg_color") == 0)     parse_color(val, &t->field_bg);
        else if (strcmp(key, "field_text_color") == 0)   parse_color(val, &t->field_text);
        else if (strcmp(key, "font") == 0)               copy_string(t->font_name, sizeof(t->font_name), val);
        else if (strcmp(key, "font_path") == 0)          copy_string(t->font_path, sizeof(t->font_path), val);
        else if (strcmp(key, "font_size") == 0)          t->font_size = atoi(val);
        else if (strcmp(key, "panel_width") == 0)        t->panel_width = atoi(val);
        else if (strcmp(key, "corner_radius") == 0)      t->corner_radius = atoi(val);
        else if (strcmp(key, "background_image") == 0)   copy_string(t->bg_image, sizeof(t->bg_image), val);
        else if (strcmp(key, "logo_path") == 0)          copy_string(t->logo_path, sizeof(t->logo_path), val);
        else if (strcmp(key, "bg_max_width") == 0)       t->bg_max_w = atoi(val);
        else if (strcmp(key, "bg_max_height") == 0)      t->bg_max_h = atoi(val);
        else if (strcmp(key, "default_session") == 0)    copy_string(cfg->default_session, sizeof(cfg->default_session), val);
        else if (strcmp(key, "autologin_user") == 0)     copy_string(cfg->autologin_user, sizeof(cfg->autologin_user), val);
        else if (strcmp(key, "autologin_delay") == 0)    cfg->autologin_delay = atoi(val);
        else if (strcmp(key, "numlock") == 0)            cfg->enable_numlock = (strcmp(val, "true") == 0 || strcmp(val, "1") == 0);
        else if (strcmp(key, "mode") == 0)               copy_string(cfg->mode, sizeof(cfg->mode), val);
        else if (strcmp(key, "sessions_dir") == 0)       copy_string(cfg->sessions_dir, sizeof(cfg->sessions_dir), val);
        else if (strcmp(key, "session") == 0) {
            char *sep = strchr(val, '|');
            if (sep) {
                *sep = '\0';
                if (cfg->session_count < MAX_SESSIONS) {
                    copy_string(cfg->sessions[cfg->session_count].name,
                                sizeof(cfg->sessions[cfg->session_count].name),
                                val);
                    copy_string(cfg->sessions[cfg->session_count].exec,
                                sizeof(cfg->sessions[cfg->session_count].exec),
                                sep + 1);
                    cfg->session_count++;
                }
            }
        }
    }
    fclose(f);

done:
    if (cfg->session_count == 0) {
        if (cfg->sessions_dir[0])
            scan_sessions(cfg, cfg->sessions_dir);
        scan_xdg_wayland_sessions(cfg);
        sort_sessions(cfg);
    }

    /* No fabricated fallback session: if nothing was found, session_count
     * stays 0 and the UI/login path is responsible for saying so instead
     * of offering a session that doesn't exist on this machine. */
    return 0;
}

void config_init_defaults(struct ddm_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    theme_set_defaults(&cfg->theme);
    strcpy(cfg->mode, "drm");
}

void config_load_sessions(struct ddm_config *cfg)
{
    if (cfg->session_count > 0) return;
    if (cfg->sessions_dir[0])
        scan_sessions(cfg, cfg->sessions_dir);
    scan_xdg_wayland_sessions(cfg);
    sort_sessions(cfg);
}
