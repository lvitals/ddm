#ifndef DDM_SESSION_H
#define DDM_SESSION_H

struct session_opts {
    const char *desktop_name;
    char **pam_env;
    int vt_nr;
};

int session_prepare_vt(const struct session_opts *opts);
void session_launch(const char *username, const char *cmd,
                    const struct session_opts *opts);

#endif
