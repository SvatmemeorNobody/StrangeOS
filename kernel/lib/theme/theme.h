#ifndef THEME_H
#define THEME_H

#include "../efi.h"

#define THEME_NAME_MAX 32

typedef struct {
     
    char name[THEME_NAME_MAX];

    /* Wallpaper */
    int    wall_style;     
    UINT32 wall_a, wall_b, wall_c;
    UINT32 wall_bloom;

    /* Taskbar */
    int    taskbar_style;    
    UINT32 taskbar_bg;
    UINT32 taskbar_bd;
    UINT32 taskbar_icon;
    UINT32 taskbar_text;

    /* Panels (start menu, dialogs) */
    UINT32 panel_bg;
    UINT32 panel_bd;
    UINT32 panel_text;
    UINT32 panel_text_dim;
    UINT32 accent;

    /* Tiles */
    UINT32 tile_bg;
    UINT32 tile_focus;

    /* Window chrome */
    UINT32 win_bg;
    UINT32 win_title_bg;
    UINT32 win_border;
    UINT32 win_text;
    UINT32 win_text_dim;
    UINT32 win_title_text;    

     
    int    shadow_on;
    int    shadow_x, shadow_y;    
    int    shadow_blur;           
    UINT32 shadow_col;

     
    int    border_size;           
    int    btn_style;             
    int    title_ticks;           
    UINT32 danger;                

    /* Taskbar extras */
    int    taskbar_h;            /* 0 = style default (48 / 40) */
    int    taskbar_bh;           /* top border thickness; 0 = 1 */
    UINT32 taskbar_entry;         

     
    int    wall_grid;            /* px spacing, 0 = off */
    UINT32 wall_grid_col;
    int    wall_grid_a;          /* 0..255 */
    int    wall_crease;          /* folded-sheet centre line */

    /* Layout */
    int    corner_radius;
    int    titlebar_height;

     
    UINT32 login_bg;           
    UINT32 login_bg2;         /* gradient secondary */
    UINT32 login_panel_bg;    /* login box/card background */
    UINT32 login_panel_border;
    UINT32 login_text;        /* primary text */
    UINT32 login_text_dim;    /* secondary/hint text */
    UINT32 login_input_bg;
    UINT32 login_input_border;
    UINT32 login_accent;      /* button/highlight/accent */
    char   login_title[48];   /* title/branding text */
    char   login_subtitle[64];
    int    login_style;       /* 0=centered card, 1=side panel */

     
    int    cursor_style;       
    int    cursor_size;       /* base radius/scale, px */
    UINT32 cursor_color;      /* primary fill */
    UINT32 cursor_outline;    /* outline/border */
    UINT32 cursor_accent;     /* center/accent */
    int    cursor_anim;        
    int    cursor_anim_speed;  
#define CURSOR_CMD_MAX 32
    struct { UINT8 type; INT16 x1,y1,x2,y2,x3,y3; UINT8 color; } cursor_cmds[CURSOR_CMD_MAX];
    int    cursor_cmd_n;

     
    int    login_card_radius;
    int    login_field_radius;
    int    login_button_radius;

     
    char        super_login_reveal[80];  
    const void *super_login_anim;       /* loaded SuperAnim*, or NULL */

     
    const void *sth;
} Theme;

extern const Theme theme_win11;
extern const Theme theme_ubuntu;
extern const Theme theme_dark;

const Theme *theme_current(void);
void         theme_set(const Theme *t);
int          theme_count(void);
const Theme *theme_at(int i);

 
int theme_load_sth(void);

#endif
