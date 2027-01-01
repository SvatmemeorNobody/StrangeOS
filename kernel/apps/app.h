#ifndef APP_H
#define APP_H

#include "../lib/efi.h"

struct Window;

#define WM_MOUSE_HOVER   0
#define WM_MOUSE_PRESS   1
#define WM_MOUSE_RELEASE 2
#define WM_MOUSE_LEAVE   3
 
#define WM_MOUSE_RIGHT   4

 
#define KEY_IS_ESC(k)  ((k)->UnicodeChar == 0 && (k)->ScanCode == 0x17)

typedef struct { int x, y, w, h, id; } Rect;

static inline int rect_hit(Rect r, int mx, int my) {
    return mx >= r.x && mx < r.x + r.w &&
           my >= r.y && my < r.y + r.h;
}
typedef struct App {
    const char *name;
    int         icon_kind;
    int         accent_kind;
     
    int         default_w;
    int         default_h;

    void (*open) (struct Window *w);
    void (*draw) (struct Window *w, int cx, int cy, int cw, int ch);
     
    int  (*key)  (struct Window *w, EFI_INPUT_KEY *key);
    void (*tick) (struct Window *w);
    void (*close)(struct Window *w);
    void (*mouse)(struct Window *w, int mx, int my, int kind);
     
    void (*wheel)(struct Window *w, int dy, int dx);
    /* app-owned right-click menu: called instead of mouse(WM_MOUSE_RIGHT)
     * when set. `mx,my` are window-content relative. */
    void (*context_menu)(struct Window *w, int mx, int my);
} App;

typedef struct Window {
    int         x, y, w, h;
    const App  *app;
    void       *state;
    int         focused;
    int         minimized;
    char        title[64];
} Window;

const App *app_find(const char *name);

 
#define APP_HANDOFF_MAX 128
void app_handoff_set(const char *path);
 
int  app_handoff_take(char *dst, int max);

extern const App app_strangeshell;
extern const App app_settings;
extern const App app_updater;
extern const App app_lemumgr;
extern const App app_layermgr;
extern const App app_appempire;
extern const App app_editor;
extern const App app_files;
extern const App app_installer;
extern const App app_selfwin;

#endif
