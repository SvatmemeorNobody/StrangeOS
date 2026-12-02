#ifndef STRANGESHELL_H
#define STRANGESHELL_H

#include "../app.h"

extern const App app_strangeshell;

typedef void (*ThemeApplyFn)(const char *name);

void        strangeshell_set_theme_apply(ThemeApplyFn fn);
ThemeApplyFn strangeshell_get_theme_apply(void);

#endif
