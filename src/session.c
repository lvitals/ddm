#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <pwd.h>
#include <grp.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include "session.h"
#include "exec.h"

static int session_detach_ctty(void)
{
    int tty_fd = open("/dev/tty", O_RDWR | O_NOCTTY);
    if (tty_fd < 0) {
        if (errno == ENXIO || errno == ENODEV)
            return 0;
        ddm_log("session: open controlling tty failed: %s", strerror(errno));
        return -1;
    }

    if (ioctl(tty_fd, TIOCNOTTY, 0) < 0) {
        ddm_log("session: TIOCNOTTY failed: %s", strerror(errno));
        close(tty_fd);
        return -1;
    }

    close(tty_fd);
    return 0;
}

int session_prepare_vt(const struct session_opts *opts)
{
    char tty_path[32];
    int tty_fd;
    int vt_nr = opts && opts->vt_nr > 0 ? opts->vt_nr : 1;

    snprintf(tty_path, sizeof(tty_path), "/dev/tty%d", vt_nr);

    signal(SIGHUP, SIG_IGN);

    if (setsid() < 0) {
        if (errno == EPERM && getsid(0) == getpid()) {
            if (session_detach_ctty() < 0)
                ddm_log("session: continuing with existing tty session");
        } else if (errno == EPERM) {
            ddm_log("session: setsid unavailable, continuing: %s",
                    strerror(errno));
        } else {
            ddm_log("session: setsid failed: %s", strerror(errno));
            return -1;
        }
    }

    tty_fd = open(tty_path, O_RDWR | O_NOCTTY);
    if (tty_fd < 0) {
        ddm_log("session: open %s failed: %s", tty_path, strerror(errno));
        return -1;
    }

    if (dup2(tty_fd, STDIN_FILENO) < 0 ||
        dup2(tty_fd, STDOUT_FILENO) < 0 ||
        dup2(tty_fd, STDERR_FILENO) < 0) {
        ddm_log("session: dup stdio to %s failed: %s",
                tty_path, strerror(errno));
        close(tty_fd);
        return -1;
    }

    if (ioctl(STDIN_FILENO, TIOCSCTTY, 0) < 0 &&
        ioctl(STDIN_FILENO, TIOCSCTTY, 1) < 0) {
        ddm_log("session: TIOCSCTTY %s failed, continuing: %s",
                tty_path, strerror(errno));
    }

    if (tty_fd > STDERR_FILENO)
        close(tty_fd);

    return 0;
}

static void session_setup_user_env(const char *username, struct passwd *pw,
                                   const struct session_opts *opts, int vt_nr)
{
    setenv("HOME", pw->pw_dir, 1);
    setenv("USER", username, 1);
    setenv("LOGNAME", username, 1);
    setenv("SHELL", pw->pw_shell, 1);
    setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("XDG_SESSION_CLASS", "user", 1);
    setenv("XDG_SEAT", "seat0", 1);
    if (!getenv("XDG_DATA_DIRS"))
        setenv("XDG_DATA_DIRS", "/usr/local/share:/usr/share", 1);
    if (!getenv("XDG_CONFIG_DIRS"))
        setenv("XDG_CONFIG_DIRS", "/etc/xdg", 1);

    char vtn[16];
    snprintf(vtn, sizeof(vtn), "%d", vt_nr > 0 ? vt_nr : 1);
    setenv("XDG_VTNR", vtn, 1);

    if (opts->desktop_name && opts->desktop_name[0])
        setenv("XDG_CURRENT_DESKTOP", opts->desktop_name, 1);
    if (opts->desktop_name && opts->desktop_name[0]) {
        setenv("XDG_SESSION_DESKTOP", opts->desktop_name, 1);
        setenv("DESKTOP_SESSION", opts->desktop_name, 1);
    }

    char rt[64];
    snprintf(rt, sizeof(rt), "/run/user/%d", pw->pw_uid);
    setenv("XDG_RUNTIME_DIR", rt, 0);

    if (opts->pam_env) {
        for (int i = 0; opts->pam_env[i]; i++)
            putenv(opts->pam_env[i]);
    }

    if (!getenv("DBUS_SESSION_BUS_ADDRESS")) {
        char dbus[128];
        snprintf(dbus, sizeof(dbus), "unix:path=/run/user/%d/bus", pw->pw_uid);
        setenv("DBUS_SESSION_BUS_ADDRESS", dbus, 1);
    }
}

static int unix_socket_ready(const char *path)
{
    struct sockaddr_un addr = {0};
    int fd;
    int ok = 0;

    if (!path || strlen(path) >= sizeof(addr.sun_path))
        return 0;

    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return 0;

    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0)
        ok = 1;

    close(fd);
    return ok;
}

static void session_wait_user_ready(uid_t uid)
{
    char bus[128];
    char systemd_private[128];
    struct timespec delay = { .tv_sec = 0, .tv_nsec = 100000000 };

    snprintf(bus, sizeof(bus), "/run/user/%d/bus", (int)uid);
    snprintf(systemd_private, sizeof(systemd_private),
             "/run/user/%d/systemd/private", (int)uid);

    for (int i = 0; i < 150; i++) {
        if (unix_socket_ready(bus) && unix_socket_ready(systemd_private))
            return;
        nanosleep(&delay, NULL);
    }

    ddm_log("session: user bus not fully ready after 15s; continuing");
}

static void session_import_user_env(void)
{
    pid_t pid = fork();

    if (pid < 0) {
        ddm_log("session: env import fork failed: %s", strerror(errno));
        return;
    }

    if (pid == 0) {
        exec_close_inherited_fds();
        execl("/usr/bin/dbus-update-activation-environment",
              "dbus-update-activation-environment",
              "--systemd",
              "DBUS_SESSION_BUS_ADDRESS",
              "DESKTOP_SESSION",
              "XDG_CONFIG_DIRS",
              "XDG_CURRENT_DESKTOP",
              "XDG_DATA_DIRS",
              "XDG_RUNTIME_DIR",
              "XDG_SEAT",
              "XDG_SESSION_CLASS",
              "XDG_SESSION_DESKTOP",
              "XDG_SESSION_TYPE",
              "XDG_VTNR",
              (char *)NULL);
        _exit(127);
    }

    int status = 0;
    pid_t got;
    do {
        got = waitpid(pid, &status, 0);
    } while (got < 0 && errno == EINTR);

    if (got < 0) {
        ddm_log("session: env import wait failed: %s", strerror(errno));
        return;
    }

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        ddm_log("session: dbus/systemd environment import failed");
}

void session_launch(const char *username, const char *cmd,
                    const struct session_opts *opts)
{
    struct passwd *pw = getpwnam(username);
    if (!pw) {
        ddm_log("session: getpwnam(%s) failed", username);
        _exit(1);
    }

    char cmdbuf[256];
    strncpy(cmdbuf, cmd, sizeof(cmdbuf) - 1);
    cmdbuf[sizeof(cmdbuf) - 1] = '\0';

    ddm_log("session: pid %d exec '%s' as %s", getpid(), cmdbuf, username);

    /*
     * No fork, no reaper: the greeter process *becomes* the compositor. systemd
     * is the supervisor — ddm.service is Restart=always, so when the compositor
     * exits (logout) systemd starts a fresh greeter. Benefits over the old reaper:
     *   - zero lingering ddm process during the session (the point of ddm);
     *   - exec closes ddm's O_CLOEXEC DRM/input fds, so no leftover DRM client
     *     can stall the compositor's first modeset (the NVIDIA freeze).
     */
    signal(SIGHUP, SIG_IGN);

    if (initgroups(username, pw->pw_gid) < 0 ||
        setgid(pw->pw_gid) < 0 ||
        setuid(pw->pw_uid) < 0) {
        ddm_log("session: drop privileges failed: %s", strerror(errno));
        _exit(1);
    }

    if (chdir(pw->pw_dir) < 0) {
        int rc = chdir("/");
        (void)rc;
    }

    signal(SIGINT, SIG_DFL);
    signal(SIGUSR1, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);

    session_setup_user_env(username, pw, opts, opts->vt_nr);
    session_wait_user_ready(pw->pw_uid);
    session_import_user_env();

    /* Guarantee no greeter fd (DRM/render/input/epoll/VT) survives into the
     * compositor, regardless of O_CLOEXEC. stdio already points at the session
     * VT when DDM runs on bare DRM. */
    exec_close_inherited_fds();

    exec_sanitize_desktop(cmdbuf);
    execl("/bin/sh", "sh", "-c", cmdbuf, (char *)NULL);

    /* Only reached if exec failed — exit non-zero so systemd respawns the greeter. */
    ddm_log("session: exec '%s' failed: %s", cmdbuf, strerror(errno));
    _exit(127);
}
