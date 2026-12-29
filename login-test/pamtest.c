/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 * Signs in through PAM as LightDM does, and shows what each step says. */
#include <security/pam_appl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const char *pw;
static int conv(int n, const struct pam_message **m, struct pam_response **r, void *d) {
	*r = calloc(n, sizeof **r);
	for (int i = 0; i < n; i++) {
		printf("asks: %s\n", (*m)[i].msg);
		if ((*m)[i].msg_style == PAM_PROMPT_ECHO_OFF) (*r)[i].resp = strdup(pw);
	}
	return PAM_SUCCESS;
}
int main(int c, char **v) {
	struct pam_conv pc = { conv, NULL }; pam_handle_t *h; int r;
	pw = v[2];
	r = pam_start("lightdm", v[1], &pc, &h); printf("start %d\n", r);
	pam_set_item(h, PAM_TTY, "/dev/vt/7");
	r = pam_authenticate(h, PAM_DISALLOW_NULL_AUTHTOK); printf("authenticate %d %s\n", r, pam_strerror(h, r));
	r = pam_acct_mgmt(h, PAM_DISALLOW_NULL_AUTHTOK); printf("account %d %s\n", r, pam_strerror(h, r));
	r = pam_setcred(h, PAM_ESTABLISH_CRED); printf("setcred %d %s\n", r, pam_strerror(h, r));
	r = pam_open_session(h, 0); printf("session %d %s\n", r, pam_strerror(h, r));
	for (char **e = pam_getenvlist(h); e && *e; e++) printf("env %s\n", *e);
	pam_end(h, 0);
	return 0;
}
