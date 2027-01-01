#include "installer_gui.h"
#include "lib/i18n/i18n.h"
#include "instlist.h"
#include "../../hw/port.h"
#include "installer.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/icons.h"
#include "../../gui/logo.h"
#include "../../gui/wm.h"
#include "../../hw/kbd.h"
#include "../../lib/sysconfig/sysconf.h"

static const char *L(const char *en, const char *ru){ return sysconf_lang_ru() ? ru : en; }

 

 
enum { PH_CHOOSE = 0, PH_CONFIRM, PH_DONE };

 
#define INST_BTN_N 4

typedef struct {
    PartInfo pi[PART_MAX];
    int      pn;
    int      sel;          /* index into pi, or -1                        */
    int      phase;
    int      rc;            
    int      hover;        /* -1 none, 0..2 the buttons                    */
    int      focus_row;     
     
    Rect btn[INST_BTN_N];
    Rect list;         
    Rect sbar;         

     
    InstList list_state;
} InstState;

 
static int row_h_of(InstState *st, int i) { return il_row_h(&st->list_state, i); }
static int list_content_h(InstState *st) { return il_content_h(&st->list_state); }
static void list_clamp_scroll(InstState *st, int want) {
    st->list_state.scroll = il_clamp(&st->list_state, want);
}
static int list_scroll_to_row(InstState *st, int i) {
    st->list_state.scroll = il_scroll_to_row(&st->list_state, i);
    return st->list_state.scroll;
}
static int list_hit(InstState *st, int my) { return il_hit(&st->list_state, my); }
#define SBAR_W 8

#define B_INSTALL 0
#define B_CREATE  1
#define B_CLOSE   2
#define B_RESTART 3

static int g_armed;

void installer_gui_arm(void)   { g_armed = 1; }
int  installer_gui_armed(void){ return g_armed; }
void installer_gui_disarm(void){ g_armed = 0; }

 

static void dec(UINT32 v, char *out) {
    int n = 0;
    if (!v) { out[0] = '0'; out[1] = 0; return; }
    while (v) { out[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) out[i] = (char)(out[n - 1 - i] + 0);
    out[n] = 0;
}

 
static void mbs(UINT64 bytes, char *out) {
    const char *suffix[4] = { "B", "KB", "MB", "GB" };
    UINT64 v = bytes;
    int si = 0;
     
    while (v >= 1024 && si < 3) { v /= 1024; si++; }
    char n[24];
    dec((UINT32)v, n);
    int i = 0;
    while (n[i] && i < 22) { out[i] = n[i]; i++; }
    out[i++] = ' ';
    int j = 0;
    while (suffix[si][j] && i < 23) { out[i++] = suffix[si][j]; j++; }
    out[i] = 0;
}

 
static int row_ok(const InstState *st, int i) {
    return i >= 0 && i < st->pn && !st->pi[i].is_esp;
}

static void rescan(InstState *st) {
    AtaDevice *dev = ata_get(0);
    st->pn = part_scan(dev, st->pi, PART_MAX);
     
    st->sel = -1;
    for (int i = 0; i < st->pn; i++) if (row_ok(st, i)) { st->sel = i; break; }
    st->focus_row = st->sel;
     
    st->list_state.scroll    = 0;
    st->list_state.expanded  = 0;
    st->list_state.content_h = 0;
}

 

static void inst_open(Window *w) {
    InstState *st = (InstState *)w->state;
    st->phase = PH_CHOOSE;
    st->rc = 0;
    st->hover = -1;
    rescan(st);
}

static void inst_close(Window *w) { (void)w; }

 

 
static void do_action(Window *w, int which) {
    InstState *st = (InstState *)w->state;
    AtaDevice *dev = ata_get(0);

    if (which == B_CLOSE) { wm_close(w); return; }

     
    if (which == B_RESTART) {
        wm_close(w);
        hw_reboot();
        return;
    }

    if (which == B_CREATE) {
         
        st->rc = installer_create_target(dev, st->sel, 0, 0);
        st->phase = PH_DONE;
        return;
    }

    if (!row_ok(st, st->sel)) {
        st->rc = -1;
        st->phase = PH_DONE;
        return;
    }

     
    st->rc = installer_write_record(st->pi[st->sel].first_lba, "mbr", 0);
    st->phase = PH_DONE;
}

 

 

 
static void list_move(InstState *st, int delta) {
    if (st->pn <= 0) return;
    int i = st->focus_row + delta;
    if (i < 0) i = 0;
    if (i > st->pn - 1) i = st->pn - 1;
    st->focus_row = i;
    list_scroll_to_row(st, i);
    if (row_ok(st, i)) {
        st->sel = i;
        st->phase = PH_CONFIRM;
    } else {
        st->sel = -1;
        st->phase = PH_CHOOSE;
    }
}

static int inst_key(Window *w, EFI_INPUT_KEY *key) {
    InstState *st = (InstState *)w->state;

    if (st->phase == PH_DONE) {
        if (KEY_IS_ESC(key) || key->UnicodeChar == '\r') {
             
            st->phase = PH_CHOOSE;
            return 1;
        }
        return 0;
    }

    if (KEY_IS_ESC(key)) {
        if (st->phase == PH_CONFIRM) { st->phase = PH_CHOOSE; return 1; }
        wm_close(w);
        return 1;
    }

     
    switch (key->ScanCode) {
        case 0x01: list_move(st, -1); return 1;              /* Up    */
        case 0x02: list_move(st, +1); return 1;              /* Down  */
        case 0x06: list_move(st,  st->pn - 1 - st->focus_row); return 1; /* End */
        case 0x05: list_move(st, -st->focus_row); return 1;  /* Home  */
        case 0x08: {                                          /* PgUp  */
            int n = st->list_state.view_h / IL_ROW_H;
            list_move(st, -(n > 0 ? n : 1));
            return 1;
        }
        case 0x07: {                                          /* PgDn  */
            int n = st->list_state.view_h / IL_ROW_H;
            list_move(st, (n > 0 ? n : 1));
            return 1;
        }
        case 0x04: case 0x03:                                 /* Left / Right */
            if (st->focus_row >= 0 && st->focus_row < st->pn) {
                if (key->ScanCode == 0x03)
                    st->list_state.expanded |=  (1 << st->focus_row);
                else
                    st->list_state.expanded &= ~(1 << st->focus_row);
                st->list_state.content_h = list_content_h(st);
                list_scroll_to_row(st, st->focus_row);
            }
            return 1;
    }

     
    if ((key->UnicodeChar == 'r' || key->UnicodeChar == 'R') &&
        st->phase == PH_DONE && st->rc == 0) {
        do_action(w, B_RESTART);
        return 1;
    }

    if (key->UnicodeChar == '\t') {
        if (st->phase == PH_CHOOSE) st->phase = PH_CONFIRM;
        else                        st->phase = PH_CHOOSE;
        return 1;
    }

    if (key->UnicodeChar == '\r') {
         
        do_action(w, B_INSTALL);
        return 1;
    }

    return 0;
}

static void inst_mouse(Window *w, int mx, int my, int kind) {
    InstState *st = (InstState *)w->state;
    if (kind == WM_MOUSE_LEAVE) { st->hover = -1; return; }
     
    int vy = my - st->list.y;

    if (kind == WM_MOUSE_HOVER) {
        st->hover = -1;
        for (int i = 0; i < INST_BTN_N; i++) if (rect_hit(st->btn[i], mx, my)) st->hover = i;
        return;
    }
    if (kind != WM_MOUSE_PRESS) return;

    for (int i = 0; i < INST_BTN_N; i++) {
         
        if (rect_hit(st->btn[i], mx, my)) {
            if (i == B_RESTART && !(st->phase == PH_DONE && st->rc == 0)) return;
            do_action(w, i);
            return;
        }
    }

     
    if (st->sbar.w > 0 && rect_hit(st->sbar, mx, my)) {
         
        list_clamp_scroll(st,
            il_scroll_from_track(&st->list_state, vy,
                                 st->sbar.h));
        return;
    }

    if (rect_hit(st->list, mx, my) && st->phase != PH_DONE) {
        int row = list_hit(st, vy);
        if (row < 0) return;
         
        int tx = st->list.x + st->list.w - 28;
        if (mx >= tx) {
            st->list_state.expanded ^= (1 << row);
            st->list_state.content_h = list_content_h(st);
            list_clamp_scroll(st, st->list_state.scroll);
            return;
        }
         
        if (row_ok(st, row)) {
            st->sel = row;
            st->focus_row = row;
            st->phase = PH_CONFIRM;
            list_scroll_to_row(st, row);
        } else {
            st->focus_row = row;
            list_scroll_to_row(st, row);
        }
    }
}

 

 
static void button(const Theme *T, Rect r, const char *label, int on,
                   int danger) {
    UINT32 bg, fg, bd;
    if (!on)        { bg = T->tile_bg; fg = T->win_text_dim; bd = T->win_border; }
    else if (danger){ bg = T->accent;  fg = RGB(255,255,255); bd = T->accent; }
    else            { bg = T->tile_bg; fg = T->win_text;     bd = T->accent; }

    gfx_fill_rounded_rect(r.x, r.y, r.w, r.h, 6, bg);
    gfx_draw_rect(r.x, r.y, r.w, r.h, bd);
    int tw = gfx_string_width(label, 1);
    gfx_draw_string(label, r.x + (r.w - tw) / 2, r.y + (r.h - 8) / 2, fg);
}

 
static int btn_w(const char *label) {
    int w = gfx_string_width(label, 1) + 28;
    return w < 96 ? 96 : w;
}

static void inst_draw(Window *w, int cx, int cy, int cw, int ch) {
    const Theme *T = theme_current();
    InstState *st = (InstState *)w->state;

    gfx_fill_rect(cx, cy, cw, ch, T->win_bg);
    int pad = 20;
    int x = cx + pad;
    int y = cy + 18;

     
    logo_draw_tile(x, y + 14, 28, T->tile_bg, T->win_text, T->accent);
    gfx_draw_string_scaled(L("Install StrangeOS","Установка StrangeOS"), x + 44, y + 4, 2, T->win_text);
    y += 48;
    gfx_draw_string(L("Choose a partition for StrangeOS. Smooth, simple, safe.","Выберите раздел для StrangeOS. Просто и аккуратно."),
                    x, y, T->win_text_dim);
    y += 24;

     
    int used = y - cy;

     
    st->list_state.content_h = list_content_h(st);

    int list_h = st->list_state.content_h + IL_PAD * 2;
    int room   = ch - used - 150;
    if (list_h > room) list_h = room;
    if (list_h < 40) list_h = 40;
    st->list = (Rect){ x, y, cw - pad * 2, list_h };
    st->list_state.view_h = list_h - IL_PAD * 2;
    if (st->list_state.view_h < 0) st->list_state.view_h = 0;

     
    gfx_fill_rounded_rect(x, y, st->list.w, st->list.h, 6, T->tile_bg);

    if (st->pn <= 0) {
        gfx_draw_string(L("No partitions found on this disk.","Разделы на диске не найдены."), x + 12, y + 14,
                        T->win_text_dim);
    }

    for (int i = 0; i < st->pn; i++) {
        int row_h = row_h_of(st, i);
        int ry = y + IL_PAD + il_row_top(&st->list_state, i);
         
        if (ry + row_h <= y + IL_PAD || ry >= y + list_h - IL_PAD) continue;
        int on = row_ok(st, i);
        int sel = (i == st->sel);
        int foc = (i == st->focus_row);

        UINT32 bg = sel ? T->tile_focus : T->tile_bg;
        gfx_fill_rounded_rect(x + 4, ry, st->list.w - 8, row_h - 4, 5, bg);
        if (sel && on && st->phase == PH_CONFIRM)
            gfx_draw_rect(x + 4, ry, st->list.w - 8, row_h - 4, T->accent);

        UINT32 fg = on ? T->win_text : T->win_text_dim;
        int tx = x + 14;

         
        gfx_draw_circle(tx + 10, ry + (row_h - 4) / 2 - 1, 10,
                        on ? T->accent : T->win_border);
        int bn = 1;
        char b[2] = { (char)('1' + i), 0 };
        gfx_draw_string(b, tx + 10 - (bn ? 3 : 0), ry + (row_h - 4) / 2 - 5,
                        on ? RGB(255, 255, 255) : T->win_text_dim);
        tx += 30;

        /* LBA */
        char lba[16];
        dec(st->pi[i].first_lba, lba);
        gfx_draw_string("LBA", tx, ry + 6, T->win_text_dim);
        gfx_draw_string(lba, tx + 32, ry + 6, fg);

        /* role / filesystem / size */
        int cx2 = tx + 150;
        gfx_draw_string(st->pi[i].is_esp ? "ESP" : L("data","данные"), cx2, ry + 6, fg);
        gfx_draw_string(part_fs_name(st->pi[i].fs),
                        cx2 + 46, ry + 6, T->win_text_dim);
        char sz[24];
        mbs(st->pi[i].bytes, sz);
        int sw = gfx_string_width(sz, 1);
        gfx_draw_string(sz, x + st->list.w - 16 - sw, ry + 6, T->win_text_dim);

        if (!on) {
             
            int mw = gfx_string_width("the firmware boots from this partition", 1);
            if (sw + mw + 40 < st->list.w) {
                gfx_draw_string(L("firmware boots from this partition","с этого раздела загружается прошивка"),
                                x + st->list.w - 16 - mw - sw - 40, ry + 16,
                                T->win_text_dim);
            }
        }

         
        if (foc && !sel)
            gfx_draw_rect(x + 4, ry, st->list.w - 8, row_h - 4, T->win_border);

         
        {
            int cxr = x + st->list.w - 16;
            int cyr = ry + (row_h - 4) / 2;
            int d = (st->list_state.expanded & (1 << i)) ? 1 : 0;   /* down or right */
            for (int k = 0; k < 4; k++) {
                if (d) gfx_draw_rect(cxr - k, cyr - k + 3, 1, 1, T->win_text_dim);
                else   gfx_draw_rect(cxr - 3, cyr - 3 + k, 1, 1, T->win_text_dim);
            }
        }

         
        if (st->list_state.expanded & (1 << i)) {
            int dy = ry + row_h - 6;
            gfx_draw_rect(x + 14, dy - 2, st->list.w - 40, 1, T->win_border);
            dy += 4;
            gfx_draw_string(L("type:","тип:"), x + 18, dy, T->win_text_dim);
            gfx_draw_string(st->pi[i].is_esp ? L("EFI System Partition","Системный раздел EFI")
                                             : L("StrangeOS data","Данные StrangeOS"),
                            x + 66, dy, fg);
            dy += 14;
            gfx_draw_string(L("contents:","содержимое:"), x + 18, dy, T->win_text_dim);
            if (st->pi[i].is_esp)
                gfx_draw_string(L("bootloader (BOOTX64.EFI) and install record","загрузчик (BOOTX64.EFI) и запись установки"),
                                x + 92, dy, fg);
            else if (st->pi[i].is_fat32)
                gfx_draw_string(L("FAT32 volume; the installed system goes here","том FAT32; сюда будет установлена система"),
                                x + 92, dy, fg);
            else if (st->pi[i].fs == PART_FS_NONE)
                gfx_draw_string(L("no filesystem -- not installable yet","нет файловой системы — пока нельзя установить"),
                                x + 92, dy, T->win_text_dim);
            else {
                 
                static char fsline[64];
                int o = 0;
                const char *pre = "a ";
                while (*pre && o < 60) fsline[o++] = *pre++;
                const char *nm = part_fs_name(st->pi[i].fs);
                while (*nm && o < 60) fsline[o++] = *nm++;
                const char *suf = " volume; not a format target";
                while (*suf && o < 60) fsline[o++] = *suf++;
                fsline[o] = 0;
                gfx_draw_string(fsline, x + 92, dy, T->win_text_dim);
            }
        }
    }

     
    if (st->list_state.content_h > st->list_state.view_h && st->list_state.view_h > 0) {
        int track_h = list_h - IL_PAD * 2;
        st->sbar = (Rect){ x + st->list.w - SBAR_W - 2, y + IL_PAD, SBAR_W, track_h };
        gfx_fill_rect(st->sbar.x, st->sbar.y, st->sbar.w, st->sbar.h, T->win_bg);
        int thumb_h = (int)((long)st->list_state.view_h * track_h / st->list_state.content_h);
        if (thumb_h < 16) thumb_h = 16;
        int max = st->list_state.content_h - st->list_state.view_h;
        int ty = st->sbar.y + (max > 0 ? (int)((long)st->list_state.scroll * (track_h - thumb_h) / max) : 0);
        gfx_fill_rounded_rect(st->sbar.x, ty, st->sbar.w, thumb_h, 4, T->accent);
    } else {
        st->sbar = (Rect){ 0, 0, 0, 0 };
    }

    y += list_h + 14;

    /* ---- status line ---- */
    if (st->phase == PH_DONE) {
        UINT32 col = (st->rc == 0) ? T->accent : RGB(200, 80, 80);
        gfx_draw_string(st->rc == 0
            ? L("Install complete. Reboot to boot the installed partition.","Установка завершена. Перезагрузитесь для запуска установленной системы.")
            : L("Install did not complete. Nothing on the target was changed.","Установка не завершена. Данные на целевом разделе не изменены."),
            x, y, col);
    } else if (st->pn <= 0) {
        gfx_draw_string(L("Nothing to install onto.","Нет подходящего раздела для установки."), x, y, T->win_text_dim);
    } else if (!row_ok(st, st->sel)) {
        gfx_draw_string(L("Select a data partition. The ESP cannot be the root.","Выберите раздел с данными. ESP нельзя использовать как корневой."),
                        x, y, T->win_text_dim);
    } else if (st->phase == PH_CONFIRM) {
        gfx_draw_string(L("Ready? Press Install to continue.","Готово? Нажмите «Установить» для продолжения."), x, y, T->accent);
    } else {
        gfx_draw_string(L("Partition selected. Press Enter or Install.","Раздел выбран. Нажмите Enter или «Установить»."), x, y, T->win_text_dim);
    }
    y += 26;

     
    {
        int bh = 32, gap = 8;
        int wI = btn_w(L(i18n_t("Install","Установить"),"Установить"));
        int wC = btn_w(L("Create partitions","Создать разделы"));
        int wX = btn_w(L(i18n_t("Close","Закрыть"),"Закрыть"));
        int wR = btn_w(L(i18n_t("Restart","Перезапуск"),"Перезагрузка"));
        int by = cy + ch - pad - bh;
        if (by < y) by = y;

         
        int done = (st->phase == PH_DONE && st->rc == 0);
        int total = wI + gap + wC + gap + wX + (done ? gap + wR : 0);
        int bx = cx + cw - pad - total;
        if (bx < cx + pad) bx = cx + pad;

        int can = row_ok(st, st->sel) && st->phase != PH_DONE;

        int rx = bx + wI + gap + wC + gap + wX;
        st->btn[B_INSTALL] = (Rect){ bx,                        by, wI, bh, B_INSTALL };
        st->btn[B_CREATE]  = (Rect){ bx + wI + gap,             by, wC, bh, B_CREATE };
        st->btn[B_CLOSE]   = (Rect){ rx,                        by, wX, bh, B_CLOSE };
        if (done) st->btn[B_RESTART] = (Rect){ rx + wX + gap, by, wR, bh, B_RESTART };
        else      st->btn[B_RESTART] = (Rect){ 0, 0, 0, 0, B_RESTART };

        button(T, st->btn[B_INSTALL], L(i18n_t("Install","Установить"),"Установить"), can, 0);
        button(T, st->btn[B_CREATE],  L("Create partitions","Создать разделы"), can, 1);
        button(T, st->btn[B_CLOSE],   L(i18n_t("Close","Закрыть"),"Закрыть"), 1, 0);
         
        if (done) button(T, st->btn[B_RESTART], L(i18n_t("Restart","Перезапуск"),"Перезагрузка"), 1, 0);
    }

     
    gfx_draw_string(L("Up/Down select  -  Enter install  -  ESC close  -  R restart",
                    "Вверх/Вниз выбор  -  Enter установить  -  ESC закрыть  -  R перезагрузка"),
                    cx + pad, cy + ch - pad + 2, T->win_text_dim);
}

const App app_installer = {
    .name = "Install",
    .icon_kind = ICON_PC,
    .accent_kind = 1,
     
    .default_w = 760,
    .default_h = 460,
    .open = inst_open,
    .draw = inst_draw,
    .key = inst_key,
    .close = inst_close,
    .mouse = inst_mouse,
};