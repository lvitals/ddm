#ifndef DDM_AUTH_H
#define DDM_AUTH_H

#include <security/pam_appl.h>

struct ddm_session {
    pam_handle_t *pamh;
    int opened;
    char username[64];
    char password[64];
};

struct ddm_session *auth_login(const char *username, const char *password);
struct ddm_session *auth_autologin(const char *username);
int auth_open_session(struct ddm_session *s, int vt_nr,
                      const char *desktop_name);
char **auth_get_env(struct ddm_session *s);
void auth_close(struct ddm_session *s);

#endif
