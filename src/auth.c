#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <security/pam_appl.h>
#include <security/pam_misc.h>
#include "auth.h"

static int conv_cb(int num_msg, const struct pam_message **msg,
                   struct pam_response **resp, void *appdata_ptr)
{
    struct ddm_session *sess = appdata_ptr;
    *resp = calloc(num_msg, sizeof(struct pam_response));
    if (!*resp) return PAM_CONV_ERR;

    for (int i = 0; i < num_msg; i++) {
        switch (msg[i]->msg_style) {
        case PAM_PROMPT_ECHO_OFF:
            (*resp)[i].resp = sess ? strdup(sess->password) : strdup("");
            if (!(*resp)[i].resp) goto fail;
            break;
        case PAM_PROMPT_ECHO_ON:
            (*resp)[i].resp = sess ? strdup(sess->username) : strdup("");
            if (!(*resp)[i].resp) goto fail;
            break;
        case PAM_ERROR_MSG:
        case PAM_TEXT_INFO:
            fprintf(stderr, "conv_cb: %s: %s\n",
                    msg[i]->msg_style == PAM_ERROR_MSG ? "ERROR" : "INFO",
                    msg[i]->msg);
            (*resp)[i].resp = NULL;
            break;
        }
    }
    return PAM_SUCCESS;

fail:
    for (int i = 0; i < num_msg; i++)
        free((*resp)[i].resp);
    free(*resp);
    *resp = NULL;
    return PAM_CONV_ERR;
}

struct ddm_session *auth_login(const char *username, const char *password)
{
    struct ddm_session *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    snprintf(s->username, sizeof(s->username), "%s", username ? username : "");
    snprintf(s->password, sizeof(s->password), "%s", password ? password : "");

    struct pam_conv conv = { conv_cb, s };

    pam_handle_t *pamh = NULL;
    int ret = pam_start("ddm", username, &conv, &pamh);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: pam_start failed: %s\n", pam_strerror(pamh, ret));
        free(s);
        return NULL;
    }
    s->pamh = pamh;

    ret = pam_authenticate(pamh, 0);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: authenticate failed: %s\n", pam_strerror(pamh, ret));
        pam_end(pamh, ret);
        free(s);
        return NULL;
    }

    ret = pam_acct_mgmt(pamh, 0);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: acct_mgmt failed: %s\n", pam_strerror(pamh, ret));
        pam_end(pamh, ret);
        free(s);
        return NULL;
    }

    ret = pam_setcred(pamh, PAM_ESTABLISH_CRED);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: setcred failed: %s\n", pam_strerror(pamh, ret));
        pam_end(pamh, ret);
        free(s);
        return NULL;
    }

    return s;
}

struct ddm_session *auth_autologin(const char *username)
{
    struct ddm_session *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    snprintf(s->username, sizeof(s->username), "%s", username ? username : "");

    struct pam_conv conv = { conv_cb, s };

    pam_handle_t *pamh = NULL;
    int ret = pam_start("ddm", username, &conv, &pamh);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: pam_start failed: %s\n", pam_strerror(pamh, ret));
        free(s);
        return NULL;
    }
    s->pamh = pamh;

    ret = pam_acct_mgmt(pamh, 0);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: acct_mgmt failed: %s\n", pam_strerror(pamh, ret));
        pam_end(pamh, ret);
        free(s);
        return NULL;
    }

    ret = pam_setcred(pamh, PAM_ESTABLISH_CRED);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: setcred failed: %s\n", pam_strerror(pamh, ret));
        pam_end(pamh, ret);
        free(s);
        return NULL;
    }

    return s;
}

static int auth_putenv(pam_handle_t *pamh, const char *name, const char *value)
{
    char buf[256];
    int ret;

    snprintf(buf, sizeof(buf), "%s=%s", name, value ? value : "");
    ret = pam_putenv(pamh, buf);
    if (ret != PAM_SUCCESS)
        fprintf(stderr, "auth: pam_putenv(%s) failed: %s\n",
                name, pam_strerror(pamh, ret));
    return ret;
}

int auth_open_session(struct ddm_session *s, int vt_nr,
                      const char *desktop_name)
{
    if (!s || !s->pamh)
        return -1;
    if (s->opened)
        return 0;

    char vt[16];
    char tty[32];
    snprintf(vt, sizeof(vt), "%d", vt_nr > 0 ? vt_nr : 1);
    snprintf(tty, sizeof(tty), "tty%d", vt_nr > 0 ? vt_nr : 1);
    int ret = pam_set_item(s->pamh, PAM_TTY, tty);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: pam_set_item(PAM_TTY=%s) failed: %s\n",
                tty, pam_strerror(s->pamh, ret));
        return -1;
    }

    if (auth_putenv(s->pamh, "XDG_SESSION_TYPE", "wayland") != PAM_SUCCESS ||
        auth_putenv(s->pamh, "XDG_SESSION_CLASS", "user") != PAM_SUCCESS ||
        auth_putenv(s->pamh, "XDG_SEAT", "seat0") != PAM_SUCCESS ||
        auth_putenv(s->pamh, "XDG_VTNR", vt) != PAM_SUCCESS)
        return -1;
    if (desktop_name && desktop_name[0]) {
        if (auth_putenv(s->pamh, "XDG_SESSION_DESKTOP", desktop_name) != PAM_SUCCESS ||
            auth_putenv(s->pamh, "XDG_CURRENT_DESKTOP", desktop_name) != PAM_SUCCESS ||
            auth_putenv(s->pamh, "DESKTOP_SESSION", desktop_name) != PAM_SUCCESS)
            return -1;
    }

    ret = pam_open_session(s->pamh, 0);
    if (ret != PAM_SUCCESS) {
        fprintf(stderr, "auth: open_session failed: %s\n",
                pam_strerror(s->pamh, ret));
        return -1;
    }
    s->opened = 1;
    return 0;
}

char **auth_get_env(struct ddm_session *s)
{
    if (!s) return NULL;
    return pam_getenvlist(s->pamh);
}

void auth_close(struct ddm_session *s)
{
    if (!s) return;
    if (s->opened)
        pam_close_session(s->pamh, 0);
    pam_setcred(s->pamh, PAM_DELETE_CRED);
    pam_end(s->pamh, PAM_SUCCESS);
    free(s);
}
