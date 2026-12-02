#ifndef ICONS_H
#define ICONS_H

#include "../lib/efi.h"

typedef enum {
    ICON_PC = 0,
    ICON_RECYCLE,
    ICON_EDGE,
    ICON_FOLDER,
    ICON_SEARCH,
    ICON_SETTINGS,
    ICON_VIEW,
    ICON_STORE,
    ICON_SHELL,
    ICON_SUN,
    ICON_VOLUME,
    ICON_BATTERY,
    ICON_MYSTI,
    ICON_POWER,
    ICON_DOC,
    ICON_CIRCLE,
} IconKind;

void icon_draw(IconKind kind, int cx, int cy, int s, UINT32 color, UINT32 accent);

#endif
