#include "app.h"

extern const App app_mysti;   /* defined in apps/mysti/mysti.c */
extern const App app_appempire;
extern const App app_selfwin;
extern const App app_updater;
extern const App app_office;
extern const App app_mail;
extern const App app_writer;
extern const App app_sheets;
extern const App app_slides;
extern const App app_notes;
extern const App app_pdf;
extern const App app_calendar;

static const App *g_registry[] = {
    &app_strangeshell,
    &app_settings,
    &app_updater,
    &app_lemumgr,
    &app_layermgr,
    &app_appempire,
    &app_editor,
    &app_files,
    &app_installer,
    &app_mysti,
    &app_selfwin,
    &app_office,
    &app_mail,
    &app_writer,
    &app_sheets,
    &app_slides,
    &app_notes,
    &app_pdf,
    &app_calendar,
};
static const int g_registry_n = sizeof(g_registry) / sizeof(g_registry[0]);

static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}

const App *app_find(const char *name) {
    for (int i = 0; i < g_registry_n; i++) {
        if (str_eq(g_registry[i]->name, name)) return g_registry[i];
    }
    return 0;
}

 
static char g_handoff[APP_HANDOFF_MAX];
static int  g_handoff_set;

void app_handoff_set(const char *path) {
    int i = 0;
    if (!path) { g_handoff_set = 0; return; }
    for (; path[i] && i < APP_HANDOFF_MAX - 1; i++) g_handoff[i] = path[i];
    g_handoff[i] = 0;
    g_handoff_set = (i > 0);
}

int app_handoff_take(char *dst, int max) {
    if (!g_handoff_set || max <= 0) return 0;
    int i = 0;
    for (; g_handoff[i] && i < max - 1; i++) dst[i] = g_handoff[i];
    dst[i] = 0;
    g_handoff[0] = 0;
    g_handoff_set = 0;
    return 1;
}
