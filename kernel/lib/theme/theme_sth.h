#ifndef THEME_STH_H
#define THEME_STH_H

#include "../efi.h"
#include "theme.h"

 

#define STH_TYPE_WIN11  "win11"
#define STH_TYPE_UBUNTU "ubuntu"
#define STH_TYPE_MAC    "mac"

#define STH_MAX_LINE  200
#define STH_MAX_KEY   32
#define STH_MAX_VAL   96
#define STH_MAX_RULES 128      

 
typedef struct {
    char section[STH_MAX_KEY];
    char key[STH_MAX_KEY];
    char val[STH_MAX_VAL];
} SthEntry;

typedef struct {
    char     name[STH_MAX_KEY];    
    SthEntry e[STH_MAX_RULES];
    int      n;
} SthTheme;

 
int sth_parse(SthTheme *t, const char *text);

const char *sth_get(const SthTheme *t, const char *section, const char *key);
int          sth_get_colour(const SthTheme *t, const char *section,
                            const char *key, UINT32 *out);
 
int          sth_get_colour_alpha(const SthTheme *t, const char *section,
                                  const char *key, UINT32 *out, UINT8 *alpha);
int          sth_get_int(const SthTheme *t, const char *section,
                         const char *key, int dflt);

 
int sth_get_milli(const SthTheme *t, const char *section,
                  const char *key, int dflt_milli);

/* The three window geometries. */
int sth_type_is(const SthTheme *t, const char *type);

/* Wallpaper mode. */
#define STH_WP_GRADIENT 0
#define STH_WP_IMAGE    1
#define STH_WP_SOLID    2
int sth_wallpaper_mode(const SthTheme *t);

/* Widget count and lookup. */
int  sth_widget_count(const SthTheme *t);
const char *sth_widget_type(const SthTheme *t, int idx);
const char *sth_widget_opt(const SthTheme *t, int idx, const char *key);

 
void sth_apply(const SthTheme *t, Theme *out);

 
int         sth_find_rule(const SthTheme *t, const char *class_name);
const char *sth_rule_get(const SthTheme *t, int rule_idx, const char *key);
int         sth_rule_int(const SthTheme *t, int rule_idx,
                         const char *key, int dflt);
int         sth_rule_colour(const SthTheme *t, int rule_idx,
                            const char *key, UINT32 *out);

#endif