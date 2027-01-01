#ifndef SYSCONF_H
#define SYSCONF_H

#include "../efi.h"

 

#define SYSCONF_FILE "SYSCONF.CFG"
#define SYSCONF_MAX  32          /* entries */

 
int sysconf_init(void);
int sysconf_flush(void);

int sysconf_get(const char *key, char *out, int max);
int sysconf_set(const char *key, const char *val);
int sysconf_get_int(const char *key, int dflt);
int sysconf_set_int(const char *key, int val);

 

 
#define SYSCONF_ALLOW_KERNEL_APPS "allow_kernel_apps"
int sysconf_allow_kernel_apps(void);

 
#define SYSCONF_SHOW_VERSION "show_version"
int sysconf_show_version(void);

/* Language: "en" (default) or "ru" */
#define SYSCONF_LANG "lang"
int sysconf_lang_ru(void); /* 1 = Russian */
int sysconf_set_lang(const char *lang);

 
int sysconf_login_required(void);
int sysconf_login_check(const char *user, const char *pass);

/* LEmu mode: full (default) | sandbox | off. Disabling requires password. */
#define SYSCONF_LEMU_SANDBOX "lemu_sandbox"
#define SYSCONF_LEMU_PASS    "lemu_pass_hash"
#define LEMU_MODE_FULL    0
#define LEMU_MODE_SANDBOX 1
#define LEMU_MODE_OFF     2
int  sysconf_lemu_mode(void);        /* LEMU_MODE_* */
int  sysconf_lemu_sandbox(void);     /* non-zero if full or sandbox */
int  sysconf_lemu_set_mode(int mode, const char *password);
int  sysconf_lemu_set_sandbox(int on, const char *password); /* compat */
int  sysconf_lemu_has_password(void);
int  sysconf_lemu_check_password(const char *password);
int  sysconf_lemu_set_password(const char *password);
const char *sysconf_lemu_root(void);
const char *sysconf_lemu_mode_name(void);

#endif