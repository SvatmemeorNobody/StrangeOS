#ifndef SETTINGS_H
#define SETTINGS_H

#include "../app.h"

extern const App app_settings;

 
#define SETTINGS_TAB_PERSONALIZE 0
#define SETTINGS_TAB_SYSTEM      1
#define SETTINGS_TAB_ABOUT       2

void settings_want_tab(int tab);
int  settings_want_tab_get(void);

typedef void (*ThemeApplyFn)(const char *name);
void settings_set_theme_apply(ThemeApplyFn fn);

#endif
