#define _GNU_SOURCE
#include "spiral_auth.h"

#include <pwd.h>
#include <security/pam_appl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

static int converse(int count, const struct pam_message **msg,
                    struct pam_response **out, void *data) {
    if (count <= 0 || count > PAM_MAX_NUM_MSG) return PAM_CONV_ERR;
    struct pam_response *res = calloc((size_t)count, sizeof(*res));
    if (!res) return PAM_BUF_ERR;
    for (int i = 0; i < count; i++) {
        if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF ||
            msg[i]->msg_style == PAM_PROMPT_ECHO_ON) {
            res[i].resp = strdup(data);
            if (!res[i].resp) {
                while (i--) free(res[i].resp);
                free(res);
                return PAM_BUF_ERR;
            }
        }
    }
    *out = res;
    return PAM_SUCCESS;
}

int spiral_auth_helper(void) {
    char password[512];
    size_t len = 0;
    ssize_t n;
    prctl(PR_SET_DUMPABLE, 0);
    while (len < sizeof(password) - 1 &&
           (n = read(STDIN_FILENO, password + len, sizeof(password) - 1 - len)) > 0)
        len += (size_t)n;
    password[len] = '\0';

    int rc = PAM_AUTH_ERR;
    struct passwd *pw = getpwuid(getuid());
    if (pw && len) {
        struct pam_conv conv = { converse, password };
        pam_handle_t *pam = NULL;
        const char *service = access("/etc/pam.d/spiral", R_OK) == 0 ? "spiral" : "login";
        if (pam_start(service, pw->pw_name, &conv, &pam) == PAM_SUCCESS) {
            rc = pam_authenticate(pam, 0);
            pam_end(pam, rc);
        }
    }
    explicit_bzero(password, sizeof(password));
    if (rc != PAM_SUCCESS) return 1;
    return write(STDOUT_FILENO, "1", 1) == 1 ? 0 : 1;
}
