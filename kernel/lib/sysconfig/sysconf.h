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

 
int sysconf_login_required(void);
int sysconf_login_check(const char *user, const char *pass);

#endif