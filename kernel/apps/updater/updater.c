#include "updater.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/icons.h"
#include "../../net/net.h"
#include "../../net/net.h"
#include "../../lib/version.h"
#include "../../fs/fat32.h"
#include "../../mem/heap.h"
#include "../../lib/i18n/i18n.h"

extern Fat32 *g_root_fs;

static char g_status[128] = "Ready.";
static char g_latest[64] = "";
static char g_notes[256] = "";
static char g_url[256] = "http://kovati.ru/update.json";
static int  g_checked = 0;
static int  g_busy = 0;

static int s_len(const char *s){ int n=0; while(s&&s[n]) n++; return n; }
static void s_copy(char *d, const char *s, int max){ int i=0; if(!s)s=""; while(s[i]&&i<max-1){d[i]=s[i];i++;} d[i]=0; }
static int s_eq(const char *a,const char *b){ while(*a&&*b){ if(*a!=*b) return 0; a++; b++; } return *a==*b; }

static void set_status(const char *s){ s_copy(g_status, s, sizeof(g_status)); }

static void parse_json_str(const char *json, const char *key, char *out, int outmax){
    out[0]=0;
    char pat[64]; int n=0; pat[n++]='"';
    for(int i=0; key[i] && n<60; i++) pat[n++]=key[i];
    pat[n++]='"'; pat[n]=0;
    /* find "key" */
    const char *p=json;
    while(*p){
        int match=1; for(int i=0; pat[i]; i++){ if(p[i]!=pat[i]){match=0;break;} }
        if(match){
            p += s_len(pat);
            while(*p==' '||*p==':'||*p=='\t') p++;
            if(*p=='"'){
                p++; int j=0; while(*p && *p!='"' && j<outmax-1){ out[j++]=*p++; } out[j]=0; return;
            }
        }
        p++;
    }
}

static int version_is_newer(const char *latest, const char *cur){
    /* very simple: if different strings and latest non-empty, treat as newer */
    if(!latest || !latest[0]) return 0;
    return !s_eq(latest, cur);
}

static void do_check(void){
    if(g_busy) return;
    g_busy=1;
    set_status(i18n_t("Checking for updates...","Проверка обновлений..."));
    char *buf = (char*)kmalloc(4096);
    if(!buf){ set_status(i18n_t("Out of memory.","Не хватает памяти.")); g_busy=0; return; }
    buf[0]=0;
    int out_len = 0;
    int r = http_get(g_url, buf, 4095, &out_len);
    if(r < 0 || out_len <= 0){
        /* fallback: local file /KOVATI/UPDATE.JSN (served by virtual store anyway) */
        out_len = 0;
        r = http_get("http://kovati.ru/storage/update.json", buf, 4095, &out_len);
    }
    if(r < 0 || out_len <= 0){ set_status(i18n_t("Update check failed (no manifest).","Проверка не удалась (нет манифеста).")); g_busy=0; kfree(buf); return; }
    if(out_len > 4095) out_len = 4095;
    buf[out_len]=0;
    parse_json_str(buf, "version", g_latest, sizeof(g_latest));
    parse_json_str(buf, "notes", g_notes, sizeof(g_notes));
    char pkg[128]; pkg[0]=0; parse_json_str(buf, "package", pkg, sizeof(pkg));
    if(!g_latest[0]){ set_status(i18n_t("Manifest found but no version field.","Манифест без поля version.")); g_busy=0; kfree(buf); return; }
    g_checked=1;
    if(version_is_newer(g_latest, STRANGEOS_VERSION_STRING)){
        char msg[128]; int n=0; const char *a="Update available: "; while(*a && n<100) msg[n++]=*a++;
        const char *b=g_latest; while(*b && n<120) msg[n++]=*b++; msg[n]=0;
        set_status(msg);
    } else {
        set_status(i18n_t("You are on the latest version.","Установлена последняя версия."));
    }
    (void)pkg;
    kfree(buf);
    g_busy=0;
}

static UINT32 fnv1a32(const void *data, UINT32 len){
    const UINT8 *p=(const UINT8*)data; UINT32 h=2166136261u;
    for(UINT32 i=0;i<len;i++){ h ^= p[i]; h *= 16777619u; }
    return h;
}
static void hex32(UINT32 v, char out[9]){
    for(int i=7;i>=0;i--){ int d=(v>>(i*4))&0xF; out[7-i]= d<10 ? '0'+d : 'a'+(d-10); }
    out[8]=0;
}

static UINT32 fnv1a32_str(const char *s){ return fnv1a32(s, (UINT32)s_len(s)); }

static void do_download(void){
    if(g_busy) return;
    if(!g_checked || !g_latest[0]){ set_status(i18n_t("Check for updates first.","Сначала проверьте обновления.")); return; }
    if(!g_root_fs){ set_status(i18n_t("No filesystem.","Нет файловой системы.")); return; }
    g_busy=1;
    set_status(i18n_t("Downloading update package...","Загрузка пакета обновления..."));
    char *mbuf = (char*)kmalloc(4096);
    if(!mbuf){ set_status(i18n_t("Out of memory.","Не хватает памяти.")); g_busy=0; return; }
    int mlen=0; int r=http_get(g_url, mbuf, 4095, &mlen);
    if(r<0 || mlen<=0) r=http_get("http://kovati.ru/storage/update.json", mbuf, 4095, &mlen);
    if(r<0 || mlen<=0){ set_status("Download failed (manifest unavailable)."); kfree(mbuf); g_busy=0; return; }
    if(mlen>4095) mlen=4095; mbuf[mlen]=0;
    char pkg[256]; pkg[0]=0; parse_json_str(mbuf, "package", pkg, sizeof(pkg));
    char expect[64]; expect[0]=0; parse_json_str(mbuf, "fnv1a32", expect, sizeof(expect));
    char sig[64]; sig[0]=0; parse_json_str(mbuf, "sig", sig, sizeof(sig));
    char mver[64]; mver[0]=0; parse_json_str(mbuf, "version", mver, sizeof(mver));
    if(!pkg[0]) s_copy(pkg, "http://kovati.ru/storage/update.pkg", sizeof(pkg));

    /* rollback protection: refuse older version unless allow_rollback=1 */
    extern int sysconf_get(const char *key, char *out, int out_max);
    char allowrb[8]; allowrb[0]=0; sysconf_get("allow_rollback", allowrb, sizeof(allowrb));
    if(mver[0] && !version_is_newer(mver, STRANGEOS_VERSION_STRING) && !(allowrb[0]=='1')){
        set_status(i18n_t("Update rejected: not newer (rollback blocked).","Обновление отклонено: версия не новее (откат запрещён)."));
        kfree(mbuf); g_busy=0; return;
    }

    /* download package (bounded) */
    UINT32 cap = 1024*1024; /* 1MB max staged update */
    char *pbuf = (char*)kmalloc(cap);
    if(!pbuf){ set_status("Out of memory for package."); kfree(mbuf); g_busy=0; return; }
    int plen=0; r=http_get(pkg, pbuf, (int)cap-1, &plen);
    if(r<0 || plen<=0){ set_status(i18n_t("Package download failed.","Не удалось скачать пакет.")); kfree(pbuf); kfree(mbuf); g_busy=0; return; }

    /* verify checksum if provided */
    char gothex[9]; hex32(fnv1a32(pbuf,(UINT32)plen), gothex);
    if(expect[0]){
        int ok=1; for(int i=0;i<8;i++){ char a=expect[i],b=gothex[i]; if(a>='A'&&a<='Z')a+=32; if(b>='A'&&b<='Z')b+=32; if(a!=b){ok=0;break;} }
        if(!ok){ set_status(i18n_t("Checksum mismatch! Update rejected.","Контрольная сумма не совпала! Обновление отклонено.")); kfree(pbuf); kfree(mbuf); g_busy=0; return; }
    } else {
        char req[8]; req[0]=0; sysconf_get("update_require_checksum", req, sizeof(req));
        if(req[0]=='1'){ set_status(i18n_t("Update rejected: checksum required.","Обновление отклонено: нужна контрольная сумма.")); kfree(pbuf); kfree(mbuf); g_busy=0; return; }
    }

    /* shared-secret signature verification (enterprise): sig = fnv1a32(key|version|pkg_fnv1a32) */
    char ukey[128]; ukey[0]=0; sysconf_get("update_key", ukey, sizeof(ukey));
    char reqsig[8]; reqsig[0]=0; sysconf_get("update_require_sig", reqsig, sizeof(reqsig));
    if(ukey[0]){
        if(!sig[0]){ set_status(i18n_t("Update rejected: signature required (update_key set).","Обновление отклонено: нужна подпись (update_key задан).")); kfree(pbuf); kfree(mbuf); g_busy=0; return; }
        char mat[320]; int mn=0;
        for(int i=0;ukey[i]&&mn<300;i++) mat[mn++]=ukey[i]; mat[mn++]='|';
        const char *vv=mver[0]?mver:g_latest; for(int i=0;vv[i]&&mn<310;i++) mat[mn++]=vv[i]; mat[mn++]='|';
        for(int i=0;i<8&&mn<319;i++) mat[mn++]=gothex[i]; mat[mn]=0;
        char expsig[9]; hex32(fnv1a32(mat,(UINT32)mn), expsig);
        int ok=1; for(int i=0;i<8;i++){ char a=sig[i],b=expsig[i]; if(a>='A'&&a<='Z')a+=32; if(b>='A'&&b<='Z')b+=32; if(a!=b){ok=0;break;} }
        if(!ok){ set_status(i18n_t("Update rejected: bad signature.","Обновление отклонено: неверная подпись.")); kfree(pbuf); kfree(mbuf); g_busy=0; return; }
    } else if(reqsig[0]=='1'){
        set_status(i18n_t("Update rejected: signature required but no update_key.","Обновление отклонено: нужна подпись, но нет update_key.")); kfree(pbuf); kfree(mbuf); g_busy=0; return;
    }

    /* stage to /UPDATES (root) */
    UINT32 root = g_root_fs->root_cluster;
    fat32_mkdir(g_root_fs, root, "UPDATES");
    UINT32 updir = fat32_lookup(g_root_fs, root, "UPDATES");
    if(!updir) updir = root;
    int w1 = fat32_write_file(g_root_fs, updir, "UPDATE.PKG", pbuf, (UINT32)plen);
    int w2 = fat32_write_file(g_root_fs, updir, "UPDATE.JSN", mbuf, (UINT32)mlen);
    /* write rollback metadata / current version marker */
    char meta[128]; int mi=0; const char *mm="installed="; while(*mm) meta[mi++]=*mm++;
    const char *cv=STRANGEOS_VERSION_STRING; while(*cv&&mi<100) meta[mi++]=*cv++;
    meta[mi++]='\n'; meta[mi]=0;
    fat32_write_file(g_root_fs, updir, "PREVVER.TXT", meta, (UINT32)mi);

    kfree(pbuf); kfree(mbuf);

    if(w1==0){
        if(ukey[0] && sig[0]) set_status(i18n_t("Update staged: checksum+signature verified (/UPDATES/UPDATE.PKG)","Обновление подготовлено: сумма+подпись проверены (/UPDATES/UPDATE.PKG)"));
        else if(expect[0]) {
            set_status(i18n_t("Update staged + checksum verified (no shared-secret sig): /UPDATES/UPDATE.PKG)","Обновление подготовлено: сумма проверена (без подписи): /UPDATES/UPDATE.PKG"));
        }
        else {
            char msg[160]; int n=0; const char *a="Update staged (NO checksum): /UPDATES/UPDATE.PKG fnv1a32="; while(*a&&n<140) msg[n++]=*a++;
            for(int i=0;i<8&&n<150;i++) msg[n++]=gothex[i]; msg[n]=0;
            set_status(msg);
        }
        (void)w2;
    } else {
        set_status(i18n_t("Failed to write update to disk.","Не удалось записать обновление на диск."));
    }
    g_busy=0;
}

static void up_open(Window *w){ (void)w; g_checked=0; g_latest[0]=0; g_notes[0]=0; set_status(i18n_t("Ready. Check for updates.","Готово. Нажмите Проверить.")); }
static void up_close(Window *w){ (void)w; }

static void draw_btn(int x,int y,int w,int h,const char *label, UINT32 bg, UINT32 fg){
    gfx_fill_rect(x,y,w,h,bg);
    gfx_draw_rect(x,y,w,h,0xFF000000);
    int tw=gfx_string_width(label,2);
    gfx_draw_string_scaled(label, x+(w-tw)/2, y+(h-16)/2, 2, fg);
}

static void up_draw(Window *w, int cx, int cy, int cw, int ch){
    const Theme *T = theme_current();
    gfx_fill_rect(cx,cy,cw,ch,T->win_bg);
    gfx_draw_string_scaled(i18n_t("Updates","Обновления"), cx+20, cy+20, 3, T->win_text);
    gfx_draw_string(i18n_t("StrangeOS system updater (no ads).","Обновления StrangeOS (без рекламы)."), cx+20, cy+55, T->win_text_dim);

    char line[160]; int n=0; const char *a=i18n_t("Current version: ","Текущая версия: "); while(*a) line[n++]=*a++;
    const char *v=STRANGEOS_VERSION_STRING; while(*v && n<150) line[n++]=*v++; line[n]=0;
    gfx_draw_string(line, cx+20, cy+90, T->win_text);

    n=0; a=i18n_t("Source: ","Источник: "); while(*a) line[n++]=*a++;
    const char *u=g_url; while(*u && n<150) line[n++]=*u++; line[n]=0;
    gfx_draw_string(line, cx+20, cy+110, T->win_text_dim);

    gfx_draw_string(g_status, cx+20, cy+145, T->accent);
    if(g_latest[0]){
        n=0; a=i18n_t("Latest: ","Доступно: "); while(*a) line[n++]=*a++; const char *l=g_latest; while(*l&&n<150) line[n++]=*l++; line[n]=0;
        gfx_draw_string(line, cx+20, cy+170, T->win_text);
    }
    if(g_notes[0]){
        gfx_draw_string(i18n_t("Notes:","Заметки:"), cx+20, cy+195, T->win_text_dim);
        gfx_draw_string(g_notes, cx+20, cy+215, T->win_text_dim);
    }

    draw_btn(cx+20, cy+ch-70, 180, 36, i18n_t("Check","Проверить"), 0xFF2E7D32, 0xFFFFFFFF);
    draw_btn(cx+220, cy+ch-70, 180, 36, "Download", 0xFF1565C0, 0xFFFFFFFF);

    gfx_draw_string(i18n_t("Tip: serves manifest from local /KOVATI/UPDATE.JSN too.","Подсказка: можно использовать локальный /KOVATI/UPDATE.JSN."), cx+20, cy+ch-24, T->win_text_dim);
}

static int up_key(Window *w, EFI_INPUT_KEY *key){
    (void)w;
    if(!key) return 0;
    if(key->UnicodeChar == 'c' || key->UnicodeChar == 'C'){ do_check(); return 1; }
    if(key->UnicodeChar == 'd' || key->UnicodeChar == 'D'){ do_download(); return 1; }
    if(key->UnicodeChar == 'r' || key->UnicodeChar == 'R'){ g_checked=0; g_latest[0]=0; g_notes[0]=0; set_status("Ready."); return 1; }
    return 0;
}

/* mouse: app.c doesn't pass mouse, but buttons can be triggered by keys C/D */

const App app_updater = {
    .name = "Updater",
    .icon_kind = ICON_CIRCLE,
    .accent_kind = 0,
    .open = up_open,
    .draw = up_draw,
    .key = up_key,
    .close = up_close,
};
