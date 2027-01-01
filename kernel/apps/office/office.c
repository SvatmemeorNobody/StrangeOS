#include "office.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/i18n/i18n.h"
#include "../../gui/wm.h"
#include "../../gui/icons.h"
#include "../../fs/fat32.h"
#include "../../lib/img/img.h"
#include "../../lib/libc/string.h"
#include "../app.h"

extern Fat32 *g_root_fs;
extern void *kmalloc(UINTN size);
extern void kfree(void *p);

#define ED_MAX (64*1024)

typedef struct {
    char path[96];
    char *buf; UINT32 len; UINT32 cap;
    int cur; int scroll; int col0;
    int page; int pages; int zoom;
    Img img; int img_ok;
    char msg[96];
    int mode; /* 0=doc 1=sheet 2=slides 3=pdf/image */
    int dirty;
    int menu; /* 0 none, 1 file 2 edit 3 view 4 insert 5 format 6 help */
    int font_sz;
    int dialog; /* 0 none, 1 open, 2 saveas, 3 find, 4 about, 5 print */
    char input[64];
    int input_len;
    char files[12][32];
    int file_count;
    int file_sel;
    int bold; int italic; int underline;
    int sel_r; int sel_c;
    int col_w[8];
    int drag_col; int drag_x;
    char cell_edit[64]; int cell_edit_len; int editing_cell;
} ODoc;

static void o_setmsg(ODoc *d,const char*s){ int i=0; if(!s)s=""; while(s[i]&&i<95){d->msg[i]=s[i];i++;} d->msg[i]=0; }
static int ends_ci(const char *s,const char *suf){ int sl=0,tl=0; while(s[sl])sl++; while(suf[tl])tl++; if(tl>sl) return 0; for(int i=0;i<tl;i++){ char a=s[sl-tl+i],b=suf[i]; if(a>='a'&&a<='z')a-=32; if(b>='a'&&b<='z')b-=32; if(a!=b) return 0;} return 1; }
static int is_mail(const App *a){ return a && a->name && a->name[0]=='M' && a->name[1]=='a'; }

static void buf_ensure(ODoc *d, UINT32 need){
    if(need <= d->cap) return;
    UINT32 ncap = d->cap ? d->cap*2 : 4096;
    while(ncap < need) ncap *= 2;
    if(ncap > ED_MAX) ncap = ED_MAX;
    char *nb=(char*)kmalloc(ncap); if(!nb) return;
    for(UINT32 i=0;i<d->len && i<ncap;i++) nb[i]=d->buf?d->buf[i]:0;
    if(d->buf) kfree(d->buf); d->buf=nb; d->cap=ncap;
}
static void buf_ins(ODoc *d, char c){
    if(!d || d->len+2 >= ED_MAX) return;
    buf_ensure(d, d->len+2); if(!d->buf) return;
    if(d->cur < 0) d->cur=0; if(d->cur > (int)d->len) d->cur=(int)d->len;
    for(int i=(int)d->len;i>d->cur;i--) d->buf[i]=d->buf[i-1];
    d->buf[d->cur++]=c; d->len++; d->buf[d->len]=0; d->dirty=1;
}
static void buf_bs(ODoc *d){
    if(!d || !d->buf || d->cur<=0) return;
    for(UINT32 i=(UINT32)d->cur-1;i+1<d->len;i++) d->buf[i]=d->buf[i+1];
    d->cur--; d->len--; d->buf[d->len]=0; d->dirty=1;
}

static int read_file_path(const char *path, char **out, UINT32 *out_len){
    *out=0; *out_len=0; if(!g_root_fs||!path||!path[0]) return -1;
    const char *p=path; if(p[0]=='/') p++;
    UINT32 dir=g_root_fs->root_cluster; char leaf[64]; leaf[0]=0;
    char tmp[96]; int i=0; while(p[i]&&i<95){tmp[i]=p[i];i++;} tmp[i]=0;
    char *seg=tmp;
    while(*seg){
        char *sl=seg; while(*sl&&*sl!='/') sl++; char c=*sl; *sl=0;
        if(c=='/' && sl[1]){ UINT32 nxt=fat32_lookup(g_root_fs,dir,seg); if(!nxt) return -2; dir=nxt; seg=sl+1; continue; }
        { int j=0; while(seg[j]&&j<63){leaf[j]=seg[j];j++;} leaf[j]=0; } break;
    }
    if(!leaf[0]) return -3;
    Fat32Entry *ents=(Fat32Entry*)kmalloc(sizeof(Fat32Entry)*32); if(!ents) return -4;
    int cnt=fat32_list(g_root_fs,dir,ents,32);
    for(i=0;i<cnt;i++){
        const char *a=ents[i].name,*b=leaf; int ok=1; while(*a||*b){ char ca=*a,cb=*b; if(ca>='a'&&ca<='z')ca-=32; if(cb>='a'&&cb<='z')cb-=32; if(ca!=cb){ok=0;break;} if(*a)a++; if(*b)b++; }
        if(!ok || (ents[i].attr&0x10)) continue;
        char *buf=(char*)kmalloc(ents[i].size+1); if(!buf){ kfree(ents); return -4; }
        UINTN rd=0; if(fat32_read_file(g_root_fs,ents[i].first_cluster,ents[i].size,buf,ents[i].size,&rd)!=0){kfree(buf); kfree(ents); return -5;}
        buf[rd]=0; *out=buf; *out_len=(UINT32)rd; kfree(ents); return 0;
    }
    kfree(ents); return -6;
}

static int save_file_path(const char *path, const char *buf, UINT32 len){
    if(!g_root_fs||!path||!*path) return -1;
    const char *p=path; if(p[0]=='/') p++;
    UINT32 dir=g_root_fs->root_cluster; char leaf[64]; leaf[0]=0;
    char tmp[96]; int i=0; while(p[i]&&i<95){tmp[i]=p[i];i++;} tmp[i]=0;
    char *seg=tmp;
    while(*seg){
        char *sl=seg; while(*sl&&*sl!='/') sl++; char c=*sl; *sl=0;
        if(c=='/' && sl[1]){ UINT32 nxt=fat32_lookup(g_root_fs,dir,seg); if(!nxt){ fat32_mkdir(g_root_fs,dir,seg); nxt=fat32_lookup(g_root_fs,dir,seg); } if(!nxt) return -2; dir=nxt; seg=sl+1; continue; }
        { int j=0; while(seg[j]&&j<63){leaf[j]=seg[j];j++;} leaf[j]=0; } break;
    }
    if(!leaf[0]) return -3;
    /* delete then write */
    fat32_delete(g_root_fs,dir,leaf);
    if(fat32_write_file(g_root_fs,dir,leaf,buf,len)!=0) return -4;
    return 0;
}

static int pdf_count_pages(const char *buf, UINT32 len){
    int pages=0; for(UINT32 i=0;i+10<len;i++){
        if(buf[i]=='/'&&buf[i+1]=='T'&&buf[i+2]=='y'&&buf[i+3]=='p'&&buf[i+4]=='e'&&buf[i+5]==' '&&buf[i+6]=='/'&&buf[i+7]=='P'&&buf[i+8]=='a'&&buf[i+9]=='g'&&buf[i+10]=='e'){
            char n=buf[i+11]; if(n!='s') pages++;
        }
    }
    if(pages==0) pages=1; return pages;
}

static void do_save(ODoc *d);
static void list_files(ODoc *d){
    d->file_count=0; d->file_sel=0; if(!g_root_fs) return;
    Fat32Entry *ents=(Fat32Entry*)kmalloc(sizeof(Fat32Entry)*64); if(!ents) return;
    int cnt=fat32_list(g_root_fs,g_root_fs->root_cluster,ents,64);
    for(int i=0;i<cnt && d->file_count<12;i++){
        if(ents[i].attr&0x10) continue;
        const char *nm=ents[i].name;
        if(ends_ci(nm,".txt")||ends_ci(nm,".csv")||ends_ci(nm,".tsv")||ends_ci(nm,".sld")||ends_ci(nm,".pdf")||ends_ci(nm,".png")||ends_ci(nm,".jpg")||ends_ci(nm,".bmp")||ends_ci(nm,".md")){
            int j=0; while(nm[j] && j<31){ d->files[d->file_count][j]=nm[j]; j++; } d->files[d->file_count][j]=0; d->file_count++;
        }
    }
    kfree(ents);
}

static void do_save_as(ODoc *d){
    if(!d->input_len){ o_setmsg(d,"Type a file name."); return; }
    char path[96]; int n=0; path[n++]='/'; for(int i=0;i<d->input_len && n<95;i++) path[n++]=d->input[i]; path[n]=0;
    /* add extension if missing */
    int hasDot=0; for(int i=0;i<n;i++) if(path[i]=='.') hasDot=1;
    if(!hasDot){ const char *ext=d->mode==1?".CSV":d->mode==2?".SLD":".TXT"; int j=0; while(ext[j]&&n<95) path[n++]=ext[j++]; path[n]=0; }
    int k=0; while(path[k]&&k<95){d->path[k]=path[k];k++;} d->path[k]=0;
    do_save(d); d->dialog=0;
}

static void set_mode_from_path(ODoc *d){
    if(!d||!d->path[0]) return;
    if(ends_ci(d->path,".csv")||ends_ci(d->path,".tsv")) d->mode=1;
    else if(ends_ci(d->path,".sld")||ends_ci(d->path,".slides")||ends_ci(d->path,".ppt")||ends_ci(d->path,".pptx")) d->mode=2;
    else if(ends_ci(d->path,".pdf")||ends_ci(d->path,".png")||ends_ci(d->path,".jpg")||ends_ci(d->path,".jpeg")||ends_ci(d->path,".bmp")) d->mode=3;
    else d->mode=0;
}

static void load_into_doc(ODoc *d, const char *path){
    char *buf=0; UINT32 len=0;
    int i=0; d->path[0]=0; while(path[i]&&i<95){d->path[i]=path[i];i++;} d->path[i]=0;
    if(read_file_path(d->path,&buf,&len)!=0){ o_setmsg(d,"Could not open file."); return; }
    if(d->buf) kfree(d->buf); d->buf=buf; d->len=len; d->cap=len+1; d->cur=0; d->scroll=0; d->dirty=0;
    if(d->img_ok){ img_free(&d->img); d->img_ok=0; }
    set_mode_from_path(d);
    if(d->mode==3 && (ends_ci(d->path,".png")||ends_ci(d->path,".jpg")||ends_ci(d->path,".jpeg")||ends_ci(d->path,".bmp"))){
        d->img.px=0; d->img_ok=(img_decode(d->buf,(int)d->len,&d->img)==0 && d->img.px);
        if(!d->img_ok) o_setmsg(d,"Image decode failed (PNG/JPG/BMP only)."); else o_setmsg(d,"Image loaded.");
    } else if(d->mode==3 && ends_ci(d->path,".pdf")) {
        d->pages=pdf_count_pages(d->buf,d->len); d->page=0; o_setmsg(d,"PDF loaded (preview). [ / ] pages, +/- zoom, P print.");
    } else if(d->mode==1) {
        int rows=1, cols=1, curc=0; for(UINT32 k=0;k<d->len;k++){ char c=d->buf[k]; if(c=='\n'){rows++; if(curc+1>cols)cols=curc+1; curc=0;} else if(c==','||c=='\t'||c==';') curc++; }
        if(curc+1>cols) cols=curc+1; (void)rows; (void)cols; o_setmsg(d,"Sheet loaded. Edit as CSV text. Ctrl+S save.");
    } else if(d->mode==2) {
        int pgs=1; for(UINT32 k=0;k+3<d->len;k++){ if(d->buf[k]=='\n'&&d->buf[k+1]=='-'&&d->buf[k+2]=='-'&&d->buf[k+3]=='-') pgs++; } d->pages=pgs; o_setmsg(d,"Slides loaded. Edit text, '---' separates slides.");
    } else {
        o_setmsg(d,"Document loaded. Ctrl+S save.");
    }
}

static void o_open(Window *w){
    ODoc *d=(ODoc*)kmalloc(sizeof(ODoc)); if(!d) return;
    memset(d,0,sizeof(*d)); d->zoom=100; d->page=0; d->pages=1; w->state=d;
    d->font_sz=11; for(int i=0;i<8;i++) d->col_w[i]=96; d->sel_r=0; d->sel_c=0; d->drag_col=-1; d->editing_cell=0; d->cell_edit_len=0; d->cell_edit[0]=0;
    if(is_mail(w->app)){ o_setmsg(d,"Choose a mail service to get started."); return; }
    char hand[APP_HANDOFF_MAX]; if(app_handoff_take(hand,sizeof(hand)) && hand[0]){ load_into_doc(d,hand); return; }
    /* new empty doc */
    d->mode=0; d->buf=(char*)kmalloc(4096); if(d->buf){ d->cap=4096; d->buf[0]=0; d->len=0; }
    o_setmsg(d,"New document. Type to edit. Ctrl+S save.");
}
static void o_close(Window *w){ ODoc *d=(ODoc*)w->state; if(!d) return; if(d->buf) kfree(d->buf); if(d->img_ok) img_free(&d->img); kfree(d); w->state=0; }
static void o_tick(Window *w){ (void)w; }

static void draw_toolbar(Window *w, ODoc *d, int cx,int cy,int cw){
    (void)w;
    gfx_fill_rect(cx,cy,cw,24,RGB(31,78,121));
    const char *menus[]={"File","Edit","View","Insert","Format","Help"};
    int mxp=cx+10;
    for(int i=0;i<6;i++){
        int mw=54;
        if(d && d->menu==i+1) gfx_fill_rect(mxp-4,cy+3,mw,18,RGB(55,105,155));
        gfx_draw_string(menus[i], mxp, cy+8, RGB(235,242,250));
        mxp += mw;
    }
    gfx_draw_string("StrangeOffice Enterprise-ready", cx+cw-240, cy+8, RGB(190,215,235));
    /* ribbon */
    gfx_fill_rect(cx,cy+24,cw,56,RGB(245,247,250));
    gfx_draw_rect(cx,cy+79,cw,1,RGB(205,210,218));
    const char *btns[] = {"New","Open","Save","Print","Doc","Sheet","Slide","PDF"};
    int bx=cx+10;
    for(int i=0;i<8;i++){
        int bw = 52;
        gfx_fill_rounded_rect(bx,cy+32,bw,24,5,RGB(255,255,255));
        gfx_draw_rect(bx,cy+32,bw,24,RGB(198,204,212));
        gfx_draw_string(btns[i], bx+8, cy+39, RGB(35,40,55));
        bx += bw+6;
    }
    /* formatting controls */
    gfx_fill_rounded_rect(cx+10,cy+60,110,14,3,RGB(255,255,255)); gfx_draw_rect(cx+10,cy+60,110,14,RGB(198,204,212));
    gfx_draw_string("Font: 8x8", cx+14, cy+63, RGB(60,60,70)); gfx_draw_string("v", cx+104, cy+63, RGB(90,90,90));
    gfx_fill_rounded_rect(cx+126,cy+60,40,14,3,RGB(255,255,255)); gfx_draw_rect(cx+126,cy+60,40,14,RGB(198,204,212));
    { char sz[8]; int n=0; int v=d?d->font_sz:11; char t[8]; int tn=0; if(v==0)t[tn++]='0'; while(v>0){t[tn++]=(char)('0'+v%10);v/=10;} while(tn--) sz[n++]=t[tn]; sz[n]=0; gfx_draw_string(sz,cx+132,cy+63,RGB(60,60,70)); gfx_draw_string("v",cx+154,cy+63,RGB(90,90,90)); }
    /* style buttons */
    const char *sty[]={"B","I","U","L","C","R","*","1."};
    int sx=cx+176;
    for(int i=0;i<8;i++){ gfx_fill_rounded_rect(sx,cy+58,22,18,4,RGB(255,255,255)); gfx_draw_rect(sx,cy+58,22,18,RGB(198,204,212)); gfx_draw_string(sty[i],sx+7,cy+63,RGB(50,55,70)); sx+=26; }
    if(d){
        const char *m = d->mode==1?"SHEET":d->mode==2?"SLIDES":d->mode==3?"PDF/IMG":"DOCUMENT";
        gfx_draw_string(m, cx+cw-220, cy+39, RGB(45,85,150));
        if(d->dirty) gfx_draw_string("* Unsaved", cx+cw-120, cy+39, RGB(180,80,40)); else gfx_draw_string("Saved", cx+cw-120, cy+39, RGB(70,130,70));
        gfx_draw_string(d->path[0]?d->path:"Untitled", cx+cw-430, cy+63, RGB(90,95,110));
    }
}

static void draw_dialog(Window *w, ODoc *d, int cx,int cy,int cw,int ch){
    (void)w; if(!d || !d->dialog) return;
    /* dim */
    gfx_fill_rect(cx,cy+24,cw,ch-24,RGB(20,20,24));
    /* simple dim by overlaying semi look (solid) */
    gfx_fill_rect(cx,cy+24,cw,ch-24,RGB(80,84,92));
    int dw=520, dh=340; int dx=cx+(cw-dw)/2, dy=cy+(ch-dh)/2;
    gfx_fill_rect(dx+4,dy+4,dw,dh,RGB(60,60,65));
    gfx_fill_rect(dx,dy,dw,dh,RGB(250,251,253));
    gfx_draw_rect(dx,dy,dw,dh,RGB(70,110,170));
    gfx_fill_rect(dx,dy,dw,34,RGB(31,78,121));
    const char *title = d->dialog==1?"Open File":d->dialog==2?"Save As":d->dialog==3?"Find":"About / Print";
    gfx_draw_string(title, dx+12, dy+12, RGB(240,245,250));
    gfx_draw_string("X", dx+dw-20, dy+12, RGB(240,245,250));
    if(d->dialog==1){
        gfx_draw_string("Select a file from root:", dx+16, dy+50, RGB(50,55,65));
        if(d->file_count==0) gfx_draw_string("No supported files found.", dx+16, dy+74, RGB(120,90,80));
        for(int i=0;i<d->file_count;i++){
            int yy=dy+74+i*20; if(yy>dy+dh-60) break;
            if(i==d->file_sel) gfx_fill_rect(dx+14,yy-2,dw-28,18,RGB(220,234,250));
            gfx_draw_string(d->files[i], dx+20, yy, RGB(30,35,45));
        }
        gfx_draw_string("Enter: open   Up/Down: select   Esc: cancel", dx+16, dy+dh-28, RGB(100,100,110));
    } else if(d->dialog==2){
        gfx_draw_string("File name:", dx+16, dy+56, RGB(50,55,65));
        gfx_fill_rect(dx+16,dy+74,dw-32,28,RGB(255,255,255)); gfx_draw_rect(dx+16,dy+74,dw-32,28,RGB(150,160,180));
        gfx_draw_string(d->input, dx+22, dy+84, RGB(30,30,35));
        gfx_draw_string("Enter: save   Esc: cancel   (extension auto-added)", dx+16, dy+120, RGB(100,100,110));
        gfx_draw_string("Tip: DOC.TXT / SHEET.CSV / SLIDES.SLD", dx+16, dy+140, RGB(110,110,120));
    } else if(d->dialog==3){
        gfx_draw_string("Find text:", dx+16, dy+56, RGB(50,55,65));
        gfx_fill_rect(dx+16,dy+74,dw-32,28,RGB(255,255,255)); gfx_draw_rect(dx+16,dy+74,dw-32,28,RGB(150,160,180));
        gfx_draw_string(d->input, dx+22, dy+84, RGB(30,30,35));
        gfx_draw_string("Enter: find next   Esc: cancel", dx+16, dy+120, RGB(100,100,110));
    } else if(d->dialog==5){
        gfx_draw_string("Print Preview", dx+16, dy+56, RGB(30,35,45));
        gfx_draw_string("Printer: StrangeOS Virtual Printer (not connected)", dx+16, dy+78, RGB(70,70,80));
        gfx_draw_string("Copies: 1   Pages: All   Orientation: Portrait", dx+16, dy+98, RGB(70,70,80));
        /* mini preview */
        gfx_fill_rect(dx+20,dy+124,180,150,RGB(255,255,255)); gfx_draw_rect(dx+20,dy+124,180,150,RGB(170,175,185));
        gfx_draw_string(d->path[0]?d->path:"Untitled", dx+30, dy+136, RGB(60,60,70));
        gfx_fill_rect(dx+30,dy+152,140,2,RGB(200,200,200)); gfx_fill_rect(dx+30,dy+160,120,2,RGB(210,210,210)); gfx_fill_rect(dx+30,dy+168,130,2,RGB(210,210,210));
        gfx_draw_string("Status: Driver pipeline ready in 0.6 / EN 0.35.", dx+220, dy+140, RGB(140,80,50));
        gfx_draw_string("EN gets early print/PDF export (paid advantage).", dx+220, dy+160, RGB(90,90,100));
        gfx_fill_rounded_rect(dx+dw-120,dy+dh-44,100,28,6,RGB(45,110,190)); gfx_draw_string("Print (soon)", dx+dw-104, dy+dh-36, RGB(255,255,255));
        gfx_draw_string("Esc: close", dx+16, dy+dh-28, RGB(100,100,110));
    } else {
        gfx_draw_string("StrangeOffice Free", dx+16, dy+56, RGB(30,35,45));
        gfx_draw_string("Editor + Viewer for DOC/TXT/CSV/SLD/PDF/PNG/JPG/BMP", dx+16, dy+78, RGB(70,70,80));
        gfx_draw_string("Ctrl+S save  Ctrl+P print  F1/F2/F3 modes  [ ] pages", dx+16, dy+100, RGB(70,70,80));
        gfx_draw_string("Enterprise adds full formats, teams, sync, policies, fonts.", dx+16, dy+122, RGB(90,90,100));
        gfx_draw_string("Esc: close", dx+16, dy+dh-28, RGB(100,100,110));
    }
}

static void draw_dropdown(Window *w, ODoc *d, int cx,int cy){
    (void)w; if(!d || d->menu==0) return;
    const char *items[8]; int n=0; int titlex=cx+10; const char *title="";
    if(d->menu==1){ title="File"; titlex=cx+10; items[n++]="New"; items[n++]="Open from Files"; items[n++]="Save (Ctrl+S)"; items[n++]="Save As /DOC.TXT"; items[n++]="Print (Ctrl+P)"; items[n++]="Close"; }
    else if(d->menu==2){ title="Edit"; titlex=cx+64; items[n++]="Undo (stub)"; items[n++]="Redo (stub)"; items[n++]="Cut (stub)"; items[n++]="Copy (stub)"; items[n++]="Paste (stub)"; items[n++]="Select All (stub)"; }
    else if(d->menu==3){ title="View"; titlex=cx+118; items[n++]="Document mode"; items[n++]="Sheet mode"; items[n++]="Slides mode"; items[n++]="Zoom +"; items[n++]="Zoom -"; }
    else if(d->menu==4){ title="Insert"; titlex=cx+172; items[n++]="Text line"; items[n++]="Table (CSV)"; items[n++]="Slide break ---"; items[n++]="Image (PNG/JPG/BMP)"; }
    else if(d->menu==5){ title="Format"; titlex=cx+226; items[n++]="Bold (visual)"; items[n++]="Italic (visual)"; items[n++]="Underline (visual)"; items[n++]="Bulleted list"; items[n++]="Numbered list"; }
    else if(d->menu==6){ title="Help"; titlex=cx+280; items[n++]="About StrangeOffice"; items[n++]="Shortcuts"; }
    (void)title;
    int x=titlex-6; int y=cy+24; int w_=210; int h=n*26+10;
    gfx_fill_rect(x+3,y+3,w_,h,RGB(120,125,130));
    gfx_fill_rect(x,y,w_,h,RGB(252,252,253));
    gfx_draw_rect(x,y,w_,h,RGB(170,175,185));
    for(int i=0;i<n;i++){
        gfx_fill_rect(x+4, y+5+i*26, w_-8, 22, RGB(252,252,253));
        gfx_draw_string(items[i], x+14, y+11+i*26, RGB(35,40,50));
    }
}

static void draw_mail_home(Window *w, ODoc *d, int cx,int cy,int cw,int ch){
    (void)w;
    gfx_fill_rect(cx,cy,cw,ch,RGB(244,247,251));
    gfx_draw_string_scaled("StrangeMail", cx+30, cy+24, 2, RGB(25,35,55));
    gfx_draw_string("Get started with StrangeOS Mail app!", cx+30, cy+58, RGB(50,90,160));
    gfx_draw_string("Choose a service to connect (setup stub):", cx+30, cy+92, RGB(70,80,100));
    const char *sv[] = {"Gmail","Mail.ru","Yandex Mail","Other mail service"};
    const char *ds[] = {"Google account","Mail.ru inbox","Yandex mailbox","IMAP/SMTP setup"};
    for(int i=0;i<4;i++){
        int bx=cx+30; int by=cy+120 + i*58;
        gfx_fill_rounded_rect(bx,by,cw-60,46,10,RGB(255,255,255));
        gfx_draw_rect(bx,by,cw-60,46,RGB(210,215,225));
        gfx_fill_rounded_rect(bx+12,by+9,28,28,6,RGB(50,120,210));
        gfx_draw_string(sv[i], bx+52, by+10, RGB(30,35,50));
        gfx_draw_string(ds[i], bx+52, by+26, RGB(95,100,115));
    }
    gfx_draw_string("No inbox connected yet. Enterprise will add policies/sync/admin controls.", cx+30, cy+ch-28, RGB(120,110,120));
    if(d && d->msg[0]) gfx_draw_string(d->msg, cx+30, cy+ch-44, RGB(90,90,110));
}

static void draw_editor(ODoc *d, int cx,int cy,int cw,int ch){
    gfx_fill_rect(cx,cy,cw,ch,RGB(220,224,230));
    /* ruler */
    gfx_fill_rect(cx,cy,cw,20,RGB(242,244,247)); gfx_draw_rect(cx,cy+19,cw,1,RGB(205,210,218));
    for(int rx=cx+60; rx<cx+cw-60; rx+=40){ gfx_fill_rect(rx, cy+10, 1, 8, RGB(170,175,185)); }
    /* page */
    int pw = cw-120; if(pw<420) pw=cw-40; if(pw>760) pw=760;
    int px = cx + (cw-pw)/2; int py = cy+30; int ph = ch-74;
    gfx_fill_rect(px+4,py+4,pw,ph,RGB(170,175,182));
    gfx_fill_rect(px,py,pw,ph,RGB(255,255,255));
    gfx_draw_rect(px,py,pw,ph,RGB(190,195,202));
    /* title */
    gfx_draw_string(d->path[0]?d->path:"Untitled - StrangeOffice Document", px+28, py+18, RGB(120,120,130));
    gfx_draw_rect(px+28, py+32, pw-56, 1, RGB(225,228,232));
    int x0=px+36, y0=py+44, maxy=py+ph-24;
    int x=x0,y=y0; int idx=0; int curx=x0, cury=y0, drewCur=0;
    int line=0; int skipLines=d->scroll;
    int passIdx=0; int passLine=0; while(passIdx < (int)d->len && passLine < skipLines){ if(d->buf[passIdx]=='\n') passLine++; passIdx++; }
    idx=passIdx; x=x0; y=y0;
    if(d->buf){
        while(idx <= (int)d->len && y < maxy){
            if(idx == d->cur){ curx=x; cury=y; drewCur=1; }
            if(idx == (int)d->len) break;
            char c=d->buf[idx++];
            if(c=='\n'){ x=x0; y+=14; line++; if(line>500) break; continue; }
            if(c=='\r') continue;
            if(c=='\t'){ x+=32; continue; }
            char s[2]; s[0]=c; s[1]=0; gfx_draw_string(s,x,y,RGB(25,25,30)); x+=8;
            if(x > px+pw-36){ x=x0; y+=14; line++; }
        }
    }
    if(!drewCur){ curx=x; cury=y; }
    gfx_fill_rect(curx, cury-1, 2, 12, RGB(40,90,220));
    /* status bar */
    gfx_fill_rect(cx,cy+ch-22,cw,22,RGB(242,244,247)); gfx_draw_rect(cx,cy+ch-22,cw,1,RGB(200,205,212));
    char st[128]; int n=0; const char *a="Page 1  Words: "; while(*a) st[n++]=*a++;
    int words=0,inw=0; for(int i=0;i<(int)d->len;i++){ char c=d->buf?d->buf[i]:0; if(c==' '||c=='\n'||c=='\t'||c=='\r'){inw=0;} else if(!inw){inw=1; words++;} }
    int v=words; char t[12]; int tn=0; if(v==0)t[tn++]='0'; while(v>0){t[tn++]=(char)('0'+v%10);v/=10;} while(tn--) st[n++]=t[tn];
    a="  Ln "; while(*a) st[n++]=*a++;
    int ln=1; for(int i=0;i<d->cur && i<(int)d->len;i++) if(d->buf && d->buf[i]=='\n') ln++;
    v=ln; tn=0; if(v==0)t[tn++]='0'; while(v>0){t[tn++]=(char)('0'+v%10);v/=10;} while(tn--) st[n++]=t[tn];
    a="  UTF-8  Ctrl+S Save  Ctrl+P Print"; while(*a) st[n++]=*a++; st[n]=0;
    gfx_draw_string(st, cx+10, cy+ch-15, RGB(85,90,100));
    if(d->msg[0]) gfx_draw_string(d->msg, cx+cw-340, cy+ch-15, RGB(130,80,50));
}

static int csv_get_cell_raw(ODoc *d,int rr,int cc,char *out,int outn){
    out[0]=0; if(!d->buf) return 0; int r=0,c=0,n=0; for(UINT32 i=0;i<=d->len;i++){
        char ch=(i<d->len)?d->buf[i]:'\n';
        if(ch=='\r') continue;
        if(r==rr && c==cc && ch!=',' && ch!=';' && ch!='\t' && ch!='\n'){ if(n<outn-1) out[n++]=ch; }
        if(ch==','||ch==';'||ch=='\t'){ if(r==rr && c==cc){ out[n]=0; return 1; } c++; continue; }
        if(ch=='\n'){ if(r==rr && c==cc){ out[n]=0; return 1; } r++; c=0; n=0; if(r>rr) break; continue; }
    }
    out[n]=0; return (r==rr && c==cc);
}
static int csv_parse_num(const char *s,int *ok){ *ok=0; int sign=1,i=0,val=0,any=0; if(s[i]=='-'){sign=-1;i++;} while(s[i]>='0'&&s[i]<='9'){any=1; val=val*10+(s[i]-'0'); i++; } if(!any) return 0; *ok=1; return sign*val; }
static int csv_eval(ODoc *d,int rr,int cc,char *out,int outn,int depth);
static int csv_cell_num(ODoc *d,int rr,int cc,int depth,int *ok){ char v[64]; v[0]=0; csv_eval(d,rr,cc,v,sizeof(v),depth+1); return csv_parse_num(v,ok); }
static int csv_eval(ODoc *d,int rr,int cc,char *out,int outn,int depth){
    char raw[64]; raw[0]=0; csv_get_cell_raw(d,rr,cc,raw,sizeof(raw));
    if(depth>4 || raw[0] != '='){ int i=0; while(raw[i]&&i<outn-1){out[i]=raw[i];i++;} out[i]=0; return 1; }
    const char *f=raw+1; int ok=0;
    /* =SUM(A1:A3) */
    if((f[0]=='S'||f[0]=='s')&&(f[1]=='U'||f[1]=='u')&&(f[2]=='M'||f[2]=='m')&&f[3]=='('){
        int c1=f[4]-'A'; int r1=0; int i=5; while(f[i]>='0'&&f[i]<='9'){ r1=r1*10+(f[i]-'0'); i++; } r1--; if(f[i]==':') i++; int c2=f[i]-'A'; i++; int r2=0; while(f[i]>='0'&&f[i]<='9'){ r2=r2*10+(f[i]-'0'); i++; } r2--;
        if(c1<0)c1=0; if(c2<0)c2=0; if(r1<0)r1=0; if(r2<0)r2=0; int sum=0; for(int r=r1;r<=r2;r++) for(int c=c1;c<=c2;c++){ int v=csv_cell_num(d,r,c,depth,&ok); if(ok) sum+=v; }
        /* write sum */
        char tmp[16]; int n=0; int v=sum; if(v<0){ out[n++]='-'; v=-v; } char tt[16]; int tn=0; if(v==0) tt[tn++]='0'; while(v>0){tt[tn++]=(char)('0'+v%10); v/=10;} while(tn-- && n<outn-1) out[n++]=tt[tn]; out[n]=0; return 1;
    }
    /* =A1+B1 or =A1-B1 */
    if(f[0]>='A'&&f[0]<='Z'){
        int c1=f[0]-'A'; int r1=0; int i=1; while(f[i]>='0'&&f[i]<='9'){ r1=r1*10+(f[i]-'0'); i++; } r1--; char op=f[i++]; int c2=f[i++]-'A'; int r2=0; while(f[i]>='0'&&f[i]<='9'){ r2=r2*10+(f[i]-'0'); i++; } r2--;
        int a=csv_cell_num(d,r1,c1,depth,&ok); int b=csv_cell_num(d,r2,c2,depth,&ok); int v=(op=='+')?(a+b):(a-b);
        char tmp[16]; int n=0; int vv=v; if(vv<0){ out[n++]='-'; vv=-vv; } char tt[16]; int tn=0; if(vv==0) tt[tn++]='0'; while(vv>0){tt[tn++]=(char)('0'+vv%10); vv/=10;} while(tn-- && n<outn-1) out[n++]=tt[tn]; out[n]=0; return 1;
    }
    { int i=0; while(raw[i]&&i<outn-1){out[i]=raw[i];i++;} out[i]=0; } return 1;
}
static int csv_get_cell(ODoc *d,int rr,int cc,char *out,int outn){ return csv_eval(d,rr,cc,out,outn,0); }
static void csv_set_cell(ODoc *d,int rr,int cc,const char *val){
    /* rebuild CSV */
    char *nb=(char*)kmalloc(ED_MAX); if(!nb) return; int n=0;
    int maxr=rr, maxc=cc;
    /* determine size */
    int r=0,c=0; for(UINT32 i=0;i<d->len;i++){ char ch=d->buf[i]; if(ch=='\n'){ if(c>maxc)maxc=c; r++; c=0; } else if(ch==','||ch==';'||ch=='\t') c++; }
    if(r>maxr) maxr=r; if(c>maxc) maxc=c;
    for(int ri=0; ri<=maxr && n<ED_MAX-2; ri++){
        for(int ci=0; ci<=maxc && n<ED_MAX-2; ci++){
            char cell[64]; cell[0]=0;
            if(ri==rr && ci==cc){ int j=0; while(val[j] && j<63){cell[j]=val[j];j++;} cell[j]=0; }
            else csv_get_cell_raw(d,ri,ci,cell,sizeof(cell));
            for(int j=0; cell[j] && n<ED_MAX-2; j++) nb[n++]=cell[j];
            if(ci<maxc) nb[n++]=',';
        }
        nb[n++]='\n';
    }
    nb[n]=0;
    if(d->buf) kfree(d->buf); d->buf=nb; d->len=n; d->cap=ED_MAX; d->dirty=1;
}

static void draw_csv(Window *w, ODoc *d, int cx,int cy,int cw,int ch){
    (void)w; gfx_fill_rect(cx,cy,cw,ch,RGB(232,236,241));
    if(!d->buf){ gfx_draw_string("Empty sheet.",cx+12,cy+12,RGB(80,80,90)); return; }
    gfx_fill_rect(cx,cy,cw,28,RGB(248,249,251)); gfx_draw_rect(cx,cy+27,cw,1,RGB(200,205,212));
    char cellRef[16]; int rn=0; cellRef[rn++]=(char)('A'+(d->sel_c%26)); int rv=d->sel_r+1; char t[8]; int tn=0; if(rv==0)t[tn++]='0'; while(rv>0){t[tn++]=(char)('0'+rv%10);rv/=10;} while(tn--) cellRef[rn++]=t[tn]; cellRef[rn]=0;
    gfx_draw_string(cellRef, cx+10, cy+9, RGB(40,70,140));
    gfx_fill_rect(cx+60,cy+4,cw-80,20,RGB(255,255,255)); gfx_draw_rect(cx+60,cy+4,cw-80,20,RGB(185,190,200));
    char curVal[64]; if(d->editing_cell){ int j=0; while(j<d->cell_edit_len && j<63){curVal[j]=d->cell_edit[j];j++;} curVal[j]=0; } else csv_get_cell(d,d->sel_r,d->sel_c,curVal,sizeof(curVal));
    gfx_draw_string(curVal, cx+66, cy+9, RGB(30,30,35));
    int rowh=22; int x0=cx+30; int y0=cy+40; int maxcols=8; int maxrows=(ch-100)/rowh; if(maxrows<1) maxrows=1;
    int hx=x0; for(int c=0;c<maxcols;c++){ int cwth=d->col_w[c]; gfx_fill_rect(hx,y0,cwth,rowh,RGB(225,232,244)); gfx_draw_rect(hx,y0,cwth,rowh,RGB(190,195,202)); char h[2]; h[0]=(char)('A'+c); h[1]=0; gfx_draw_string(h,hx+cwth/2-3,y0+6,RGB(50,60,80)); hx+=cwth; }
    for(int rr=0; rr<maxrows; rr++){
        int ry = y0 + rowh + rr*rowh;
        gfx_fill_rect(cx,ry,30,rowh,RGB(236,239,243)); gfx_draw_rect(cx,ry,30,rowh,RGB(200,205,212));
        char rn2[8]; int nn=0; int vv=rr+1+d->scroll; char tt[8]; int tnn=0; if(vv==0)tt[tnn++]='0'; while(vv>0){tt[tnn++]=(char)('0'+vv%10);vv/=10;} while(tnn--) rn2[nn++]=tt[tnn]; rn2[nn]=0; gfx_draw_string(rn2,cx+8,ry+6,RGB(80,85,95));
        int cxp=x0; int dataR = rr + d->scroll;
        for(int cc=0; cc<maxcols; cc++){
            int cwth=d->col_w[cc]; UINT32 bg=(dataR==d->sel_r && cc==d->sel_c)?RGB(220,236,255):RGB(255,255,255);
            gfx_fill_rect(cxp,ry,cwth,rowh,bg); gfx_draw_rect(cxp,ry,cwth,rowh,(dataR==d->sel_r && cc==d->sel_c)?RGB(60,120,220):RGB(210,214,220));
            char cell[48]; cell[0]=0; if(dataR==d->sel_r && cc==d->sel_c && d->editing_cell){ int j=0; while(j<d->cell_edit_len && j<47){cell[j]=d->cell_edit[j];j++;} cell[j]=0; } else csv_get_cell(d,dataR,cc,cell,sizeof(cell));
            gfx_draw_string(cell,cxp+4,ry+6,RGB(30,30,35));
            if(dataR==d->sel_r && cc==d->sel_c) gfx_fill_rect(cxp+cwth-4,ry+rowh-4,4,4,RGB(40,110,220));
            cxp+=cwth;
        }
    }
    int ty=cy+ch-26; gfx_fill_rect(cx,ty,cw,26,RGB(240,242,246)); gfx_draw_rect(cx,ty,cw,1,RGB(200,205,212));
    gfx_fill_rounded_rect(cx+10,ty+3,80,20,4,RGB(255,255,255)); gfx_draw_rect(cx+10,ty+3,80,20,RGB(70,130,200)); gfx_draw_string("Sheet1", cx+28, ty+8, RGB(40,90,160));
    gfx_draw_string(d->editing_cell?"Enter=commit  Esc=cancel":"Click cell to edit. Drag column border to resize. Ctrl+S save.", cx+110, ty+8, RGB(100,100,110));
}

static void draw_slides(Window *w, ODoc *d, int cx,int cy,int cw,int ch){
    (void)w; gfx_fill_rect(cx,cy,cw,ch,RGB(45,50,65));
    if(!d->buf){ gfx_draw_string("Empty slides.",cx+20,cy+20,RGB(230,230,235)); return; }
    int split = ch*2/3;
    /* preview */
    int cur=0; UINT32 i=0,start=0; while(i<d->len && cur<d->page){ if(d->buf[i]=='\n' && i+3<d->len && d->buf[i+1]=='-'&&d->buf[i+2]=='-'&&d->buf[i+3]=='-'){ cur++; i+=4; start=i; while(start<d->len && (d->buf[start]=='\n'||d->buf[start]=='\r')) start++; continue; } i++; }
    UINT32 end=start; while(end<d->len){ if(d->buf[end]=='\n' && end+3<d->len && d->buf[end+1]=='-'&&d->buf[end+2]=='-'&&d->buf[end+3]=='-') break; end++; }
    int sx=cx+40, sy=cy+20, sw=cw-80, sh=split-40; gfx_fill_rect(sx,sy,sw,sh,RGB(252,252,253)); gfx_draw_rect(sx,sy,sw,sh,RGB(180,180,190));
    UINT32 p=start; int y=sy+20; int first=1; while(p<end && y<sy+sh-16){ char linebuf[120]; int n=0; while(p<end && d->buf[p]!='\n' && n<119){ char c=d->buf[p++]; if(c=='\r') continue; linebuf[n++]=c; } linebuf[n]=0; if(p<end && d->buf[p]=='\n') p++; if(first && linebuf[0]){ gfx_draw_string_scaled(linebuf,sx+20,y,2,RGB(25,30,45)); y+=30; first=0; } else { gfx_draw_string(linebuf,sx+20,y,RGB(45,45,55)); y+=12; } }
    char info[64]; int n=0; const char *a="Slide "; while(*a) info[n++]=*a++; int v=d->page+1; char t[12]; int tn=0; if(v==0)t[tn++]='0'; while(v>0){t[tn++]=(char)('0'+v%10);v/=10;} while(tn--) info[n++]=t[tn]; a="/"; while(*a) info[n++]=*a++; v=d->pages; tn=0; if(v==0)t[tn++]='0'; while(v>0){t[tn++]=(char)('0'+v%10);v/=10;} while(tn--) info[n++]=t[tn]; info[n]=0; gfx_draw_string(info,cx+20,cy+split-14,RGB(220,220,225));
    /* source editor */
    gfx_fill_rect(cx,cy+split,cw,ch-split,RGB(255,255,255));
    gfx_draw_string("Slide source (--- separates slides):", cx+10, cy+split+6, RGB(70,70,90));
    int ex0=cx+10, ey0=cy+split+24, maxy=cy+ch-18; int x=ex0,yy=ey0,idx=0,curx=ex0,cury=ey0,drew=0;
    while(idx <= (int)d->len && yy<maxy){ if(idx==d->cur){curx=x;cury=yy;drew=1;} if(idx==(int)d->len) break; char c=d->buf[idx++]; if(c=='\n'){x=ex0;yy+=12;continue;} if(c=='\r') continue; char s[2]; s[0]=c;s[1]=0; gfx_draw_string(s,x,yy,RGB(30,30,35)); x+=8; if(x>cx+cw-16){x=ex0;yy+=12;} }
    if(!drew){curx=x;cury=yy;} gfx_fill_rect(curx,cury-1,2,10,RGB(40,90,220));
}

static void draw_pdf(Window *w, ODoc *d, int cx,int cy,int cw,int ch){
    (void)w; gfx_fill_rect(cx,cy,cw,ch,RGB(238,238,240));
    if(d->img_ok && d->img.px){
        int dw=d->img.w*d->zoom/100, dh=d->img.h*d->zoom/100; int maxw=cw-20, maxh=ch-40; if(dw>maxw){ dh=dh*maxw/dw; dw=maxw; } if(dh>maxh){ dw=dw*maxh/dh; dh=maxh; }
        int ox=cx+(cw-dw)/2, oy=cy+10;
        for(int yy=0; yy<dh; yy++){ int syy=yy*d->img.h/dh; for(int xx=0; xx<dw; xx++){ int sxx=xx*d->img.w/dw; UINT32 px=d->img.px[syy*d->img.w+sxx]; UINT8 aa=(px>>24)&0xFF; if(aa<8) continue; gfx_put_pixel(ox+xx,oy+yy, px&0x00FFFFFF);} }
        gfx_draw_string("[+/-] zoom  [P] Print stub (0.6 / EN 0.35)", cx+12, cy+ch-18, RGB(90,90,100));
        return;
    }
    if(!d->buf){ gfx_draw_string("No PDF loaded.",cx+12,cy+12,RGB(80,80,90)); return; }
    gfx_fill_rect(cx+20,cy+10,cw-40,ch-50,RGB(255,255,255)); gfx_draw_rect(cx+20,cy+10,cw-40,ch-50,RGB(190,190,195));
    char hdr[120]; int n=0; const char *a="PDF preview  Page "; while(*a) hdr[n++]=*a++; int v=d->page+1; char t[12]; int tn=0; if(v==0)t[tn++]='0'; while(v>0){t[tn++]=(char)('0'+v%10);v/=10;} while(tn--) hdr[n++]=t[tn]; a="/"; while(*a) hdr[n++]=*a++; v=d->pages; tn=0; if(v==0)t[tn++]='0'; while(v>0){t[tn++]=(char)('0'+v%10);v/=10;} while(tn--) hdr[n++]=t[tn]; a="  [ / ] page  [+/-] zoom  P print"; while(*a) hdr[n++]=*a++; hdr[n]=0;
    gfx_draw_string(hdr,cx+28,cy+18,RGB(50,50,60));
    int x=cx+28,y=cy+40,maxy=cy+ch-48; UINT32 chunk = d->len / (UINT32)(d->pages?d->pages:1); UINT32 i = chunk * (UINT32)d->page; UINT32 endi = i + chunk; if(endi>d->len) endi=d->len; int lines=0;
    while(i<endi && y<maxy && lines<60){ while(i<endi && ((unsigned char)d->buf[i]<32 || (unsigned char)d->buf[i]>126)) i++; if(i>=endi) break; char linebuf[110]; int ln=0; while(i<endi && ln<109 && (unsigned char)d->buf[i]>=32 && (unsigned char)d->buf[i]<=126){ linebuf[ln++]=d->buf[i++]; } linebuf[ln]=0; if(ln>3){ gfx_draw_string(linebuf,x,y,RGB(40,40,45)); y+=10; lines++; } }
    if(lines==0) gfx_draw_string("(No extractable text on this page preview.)",x,y,RGB(100,100,110));
    gfx_draw_string("Print: coming in 0.6 / EN 0.35 (paid early).",cx+28,cy+ch-34,RGB(120,80,60));
}

static void o_draw(Window *w, int cx, int cy, int cw, int ch) {
    ODoc *d=(ODoc*)w->state;
    if(is_mail(w->app)){ draw_mail_home(w,d,cx,cy,cw,ch); return; }
    draw_toolbar(w,d,cx,cy,cw);
    int y=cy+80; int hh=ch-80;
    if(!d){ gfx_fill_rect(cx,y,cw,hh,RGB(250,250,252)); return; }
    if(d->mode==1) draw_csv(w,d,cx,y,cw,hh);
    else if(d->mode==2) draw_slides(w,d,cx,y,cw,hh);
    else if(d->mode==3) draw_pdf(w,d,cx,y,cw,hh);
    else draw_editor(d,cx,y,cw,hh);
    draw_dropdown(w,d,cx,cy);
    draw_dialog(w,d,cx,cy,cw,ch);
}

static void do_save(ODoc *d){
    if(!d) return;
    if(!d->path[0]){
        /* default name */
        const char *def = d->mode==1?"/SHEET.CSV":d->mode==2?"/SLIDES.SLD":"/DOC.TXT";
        int i=0; while(def[i]&&i<95){d->path[i]=def[i];i++;} d->path[i]=0;
    }
    if(save_file_path(d->path, d->buf?d->buf:"", d->len)==0){ d->dirty=0; o_setmsg(d,"Saved."); }
    else o_setmsg(d,"Save failed.");
}

static int o_key(Window *w, EFI_INPUT_KEY *key){
    ODoc *d=(ODoc*)w->state;
    if(!d) { if(KEY_IS_ESC(key)){ wm_close(w); return 1; } return 0; }
    if(d->dialog){
        if(KEY_IS_ESC(key)){ d->dialog=0; return 1; }
        char c=key->UnicodeChar;
        if(d->dialog==1){
            if(key->ScanCode==0x01 && d->file_sel < d->file_count-1){ d->file_sel++; return 1; }
            if(key->ScanCode==0x02 && d->file_sel>0){ d->file_sel--; return 1; }
            if(c=='\r' || c=='\n'){ if(d->file_count>0){ char path[40]; int n=0; path[n++]='/'; int j=0; while(d->files[d->file_sel][j] && n<38) path[n++]=d->files[d->file_sel][j++]; path[n]=0; load_into_doc(d,path); d->dialog=0; } return 1; }
            return 1;
        }
        if(d->dialog==2 || d->dialog==3){
            if(key->ScanCode==0x08 || c==8){ if(d->input_len>0) d->input[--d->input_len]=0; return 1; }
            if(c=='\r' || c=='\n'){
                if(d->dialog==2){ do_save_as(d); return 1; }
                /* find */
                if(d->input_len>0 && d->buf){ for(int i=d->cur+1;i<(int)d->len;i++){ int m=1; for(int j=0;j<d->input_len && i+j<(int)d->len;j++){ if(d->buf[i+j]!=d->input[j]){m=0;break;} } if(m){ d->cur=i; o_setmsg(d,"Found."); d->dialog=0; return 1; } } o_setmsg(d,"Not found."); }
                return 1;
            }
            if(c>=32 && c<127 && d->input_len < 60){ d->input[d->input_len++]=c; d->input[d->input_len]=0; return 1; }
            return 1;
        }
        d->dialog=0; return 1;
    }
    if(KEY_IS_ESC(key)){ wm_close(w); return 1; }
    if(is_mail(w->app)) return 0;
    char c=key->UnicodeChar;
    /* Ctrl+S */
    if((key->UnicodeChar == 19) || (c=='s' && (key->ScanCode==0))){ /* fallback */ }
    if(key->UnicodeChar == 19){ do_save(d); return 1; } /* Ctrl+S */
    if(key->UnicodeChar == 15){ d->dialog=1; list_files(d); return 1; } /* Ctrl+O */
    if(key->UnicodeChar == 6){ d->dialog=3; d->input[0]=0; d->input_len=0; return 1; } /* Ctrl+F */
    if(key->UnicodeChar == 14){ if(d->buf){d->len=0;d->buf[0]=0;d->cur=0;d->dirty=0;} d->path[0]=0; d->mode=0; o_setmsg(d,"New document."); return 1; } /* Ctrl+N */
    if(c==16){ o_setmsg(d,"Print: coming in 0.6 / EN 0.35 (paid early)."); return 1; } /* Ctrl+P */
    /* mode switching hotkeys: F1 doc F2 sheet F3 slides */
    if(key->ScanCode==0x0B){ d->mode=0; o_setmsg(d,"Document mode."); return 1; } /* F1 */
    if(key->ScanCode==0x0C){ d->mode=1; o_setmsg(d,"Sheet mode."); return 1; } /* F2 */
    if(key->ScanCode==0x0D){ d->mode=2; o_setmsg(d,"Slides mode."); return 1; } /* F3 */

    if(d->mode==3){
        if(c=='[' || key->ScanCode==0x04){ if(d->page>0) d->page--; return 1; }
        if(c==']' || key->ScanCode==0x03){ if(d->page+1<d->pages) d->page++; return 1; }
        if(c=='+' || c=='='){ if(d->zoom<300) d->zoom+=10; return 1; }
        if(c=='-' || c=='_'){ if(d->zoom>30) d->zoom-=10; return 1; }
        if(c=='p'){ o_setmsg(d,"Print: coming in 0.6 / EN 0.35 (paid early)."); return 1; }
        return 0;
    }
    if(d->mode==1){
        if(d->editing_cell){
            if(key->ScanCode==0x08 || c==8){ if(d->cell_edit_len>0) d->cell_edit[--d->cell_edit_len]=0; return 1; }
            if(c=='\r' || c=='\n'){ csv_set_cell(d,d->sel_r,d->sel_c,d->cell_edit); d->editing_cell=0; d->sel_r++; return 1; }
            if(c=='	'){ csv_set_cell(d,d->sel_r,d->sel_c,d->cell_edit); d->editing_cell=0; d->sel_c++; if(d->sel_c>7)d->sel_c=7; return 1; }
            if(c>=32 && c<127 && d->cell_edit_len<60){ d->cell_edit[d->cell_edit_len++]=c; d->cell_edit[d->cell_edit_len]=0; return 1; }
            if(key->ScanCode==0x17){ d->editing_cell=0; return 1; } /* esc cancels */
            return 0;
        }
        if(key->ScanCode==0x01){ d->sel_r++; return 1; }
        if(key->ScanCode==0x02){ if(d->sel_r>0) d->sel_r--; return 1; }
        if(key->ScanCode==0x04){ if(d->sel_c>0) d->sel_c--; return 1; }
        if(key->ScanCode==0x03){ if(d->sel_c<7) d->sel_c++; return 1; }
        if(c=='\r' || c=='\n'){ d->editing_cell=1; csv_get_cell(d,d->sel_r,d->sel_c,d->cell_edit,sizeof(d->cell_edit)); d->cell_edit_len=0; while(d->cell_edit[d->cell_edit_len]) d->cell_edit_len++; return 1; }
        if(c>=32 && c<127){ d->editing_cell=1; d->cell_edit[0]=c; d->cell_edit[1]=0; d->cell_edit_len=1; return 1; }
        return 0;
    }

    /* editor keys */
    if(key->ScanCode==0x04){ if(d->cur>0) d->cur--; return 1; } /* left */
    if(key->ScanCode==0x03){ if(d->cur < (int)d->len) d->cur++; return 1; } /* right */
    if(key->ScanCode==0x01){ /* down - move to next line */
        int i=d->cur; while(i<(int)d->len && d->buf[i]!='\n') i++; if(i<(int)d->len) d->cur=i+1; return 1; }
    if(key->ScanCode==0x02){ /* up */
        int i=d->cur-1; while(i>0 && d->buf[i-1]!='\n') i--; if(i>=0) d->cur=i; return 1; }
    if(key->ScanCode==0x08 || c==8){ buf_bs(d); return 1; } /* backspace */
    if(c=='\r' || c=='\n'){ buf_ins(d,'\n'); return 1; }
    if(c=='\t'){ buf_ins(d,'\t'); return 1; }
    if(c>=32 && c<127){ buf_ins(d,c); return 1; }
    /* Ctrl+S sometimes comes as 0x13 */
    if(c==19){ do_save(d); return 1; }
    return 0;
}

static void o_mouse(Window *w, int mx, int my, int kind){
    ODoc *d=(ODoc*)w->state; if(!d) return;
    int cx=0, cy=0, cw=w->w, ch=w->h;
    if(kind==2 || kind==0){ /* move/hover */
        if(d->drag_col>=0 && kind==2){ int delta=mx-d->drag_x; int nw=d->col_w[d->drag_col]+delta; if(nw<40) nw=40; if(nw>220) nw=220; d->col_w[d->drag_col]=nw; d->drag_x=mx; return; }
        return;
    }
    if(kind==3){ d->drag_col=-1; return; }
    if(kind!=1) return;
    if(is_mail(w->app)){
        const char *sv[] = {"Gmail selected (setup stub).","Mail.ru selected (setup stub).","Yandex Mail selected (setup stub).","Other IMAP/SMTP selected (setup stub)."};
        for(int i=0;i<4;i++){ int bx=cx+30; int by=cy+120 + i*58; if(mx>=bx && mx<bx+cw-60 && my>=by && my<by+46){ o_setmsg(d, sv[i]); return; } }
        return;
    }
    /* dialog */
    if(d->dialog){
        int dw=520, dh=340; int dx=cx+(cw-dw)/2, dy=cy+(ch-dh)/2;
        if(mx>=dx+dw-28 && mx<=dx+dw-4 && my>=dy+6 && my<=dy+28){ d->dialog=0; return; }
        if(d->dialog==1){
            for(int i=0;i<d->file_count;i++){ int yy=dy+74+i*20; if(mx>=dx+14 && mx<dx+dw-14 && my>=yy-2 && my<yy+18){ char path[40]; int n=0; path[n++]='/'; int j=0; while(d->files[i][j] && n<38) path[n++]=d->files[i][j++]; path[n]=0; load_into_doc(d,path); d->dialog=0; return; } }
        }
        return;
    }
    /* menu bar */
    if(my>=cy+3 && my<=cy+22){
        int mxp=cx+10; for(int i=0;i<6;i++){ int mw=54; if(mx>=mxp-4 && mx<mxp+mw){ d->menu = (d->menu==i+1)?0:(i+1); return; } mxp+=mw; }
    }
    /* dropdown click */
    if(d->menu){
        int n=0, titlex=cx+10; if(d->menu==1){n=6;titlex=cx+10;} else if(d->menu==2){n=6;titlex=cx+64;} else if(d->menu==3){n=5;titlex=cx+118;} else if(d->menu==4){n=4;titlex=cx+172;} else if(d->menu==5){n=5;titlex=cx+226;} else if(d->menu==6){n=2;titlex=cx+280;}
        int dx=titlex-6, dy=cy+24, dw=210, dh=n*26+10;
        if(mx>=dx && mx<dx+dw && my>=dy && my<dy+dh){
            int item=(my - (dy+5))/26; if(item<0) item=0; if(item>=n) item=n-1;
            if(d->menu==1){ if(item==0){ if(d->buf){d->len=0; d->buf[0]=0; d->cur=0; d->dirty=0;} d->path[0]=0; d->mode=0; d->img_ok=0; o_setmsg(d,"New document."); }
                if(item==1){ d->dialog=1; list_files(d); d->menu=0; return; }
                if(item==2) do_save(d);
                if(item==3){ d->dialog=2; d->input[0]=0; d->input_len=0; d->menu=0; return; }
                if(item==4){ d->dialog=5; d->menu=0; return; }
                if(item==5) wm_close(w);
            }
            if(d->menu==2){ if(item==0||item==1||item==2||item==3||item==4) o_setmsg(d,"Edit action (basic build)."); if(item==5) o_setmsg(d,"Select All (stub)."); }
            if(d->menu==3){ if(item==0) d->mode=0; if(item==1) d->mode=1; if(item==2) d->mode=2; if(item==3) d->zoom+=10; if(item==4 && d->zoom>20) d->zoom-=10; o_setmsg(d,"View updated."); }
            if(d->menu==4){ if(item==0) buf_ins(d,'\n'); if(item==1){ d->mode=1; o_setmsg(d,"Table mode (CSV)."); } if(item==2){ const char *s="\n---\nNew slide\n"; for(int k=0;s[k];k++) buf_ins(d,s[k]); d->pages++; o_setmsg(d,"Slide break inserted."); } if(item==3) o_setmsg(d,"Image insert: use Files (PNG/JPG/BMP)."); }
            if(d->menu==5){ if(item==3){ const char *s="\n- "; for(int k=0;s[k];k++) buf_ins(d,s[k]); } if(item==4){ const char *s="\n1. "; for(int k=0;s[k];k++) buf_ins(d,s[k]); } o_setmsg(d,"Format applied (basic)."); }
            if(d->menu==6){ d->dialog=4; d->menu=0; return; }
            d->menu=0; return;
        }
        d->menu=0; /* click outside closes */
    }
    /* ribbon buttons */
    if(my>=cy+32 && my<=cy+56){
        int bx=cx+10; for(int i=0;i<8;i++){ int bw=52; if(mx>=bx && mx<bx+bw){
            if(i==0){ if(d->buf) {d->len=0; d->buf[0]=0; d->cur=0; d->dirty=0;} d->path[0]=0; d->mode=0; d->img_ok=0; o_setmsg(d,"New document."); }
            if(i==1){ d->dialog=1; list_files(d); return; }
            if(i==2) do_save(d);
            if(i==3){ d->dialog=5; return; }
            if(i==4) { d->mode=0; o_setmsg(d,"Document mode."); }
            if(i==5) { d->mode=1; o_setmsg(d,"Sheet mode (CSV)."); }
            if(i==6) { d->mode=2; o_setmsg(d,"Slides mode (--- separator)."); }
            if(i==7) { load_into_doc(d, "/TEST.PDF"); }
            return;
        } bx+=bw+6; }
    }
    /* sheet interaction */
    if(d->mode==1 && d->buf){
        int by0=cy+80; int y0=by0+40; int rowh=22; int x0=cx+30; int maxcols=8;
        /* drag border */
        int hx=x0; for(int c=0;c<maxcols;c++){ int edge=x0; for(int k=0;k<=c;k++) edge+=d->col_w[k]; if(mx>=edge-3 && mx<=edge+3 && my>=y0 && my<y0+rowh*(1+20)){ d->drag_col=c; d->drag_x=mx; return; } hx+=d->col_w[c]; }
        /* click cell */
        if(my>=y0+rowh){
            int rr = (my - (y0+rowh))/rowh + d->scroll; int cxp=x0; int cc=-1;
            for(int c=0;c<maxcols;c++){ if(mx>=cxp && mx<cxp+d->col_w[c]){ cc=c; break; } cxp+=d->col_w[c]; }
            if(cc>=0 && rr>=0){ if(d->editing_cell && (rr!=d->sel_r || cc!=d->sel_c)){ csv_set_cell(d,d->sel_r,d->sel_c,d->cell_edit); d->editing_cell=0; }
                d->sel_r=rr; d->sel_c=cc; d->editing_cell=1; csv_get_cell(d,rr,cc,d->cell_edit,sizeof(d->cell_edit)); d->cell_edit_len=0; while(d->cell_edit[d->cell_edit_len]) d->cell_edit_len++; return; }
        }
        /* formula bar click */
        if(my>=by0+4 && my<=by0+24 && mx>=cx+60){ d->editing_cell=1; csv_get_cell(d,d->sel_r,d->sel_c,d->cell_edit,sizeof(d->cell_edit)); d->cell_edit_len=0; while(d->cell_edit[d->cell_edit_len]) d->cell_edit_len++; return; }
    }
    /* home cards */
    if((!d->buf || (d->buf && d->len==0)) && !d->img_ok){
        int by0=cy+80;
        for(int i=0;i<4;i++){
            int bx=cx+30 + (i%2)*260; int by=by0+100 + (i/2)*90;
            if(mx>=bx && mx<bx+240 && my>=by && my<by+72){
                if(i==0){ d->mode=0; if(!d->buf){d->buf=(char*)kmalloc(4096); d->cap=4096;} d->len=0; d->buf[0]=0; d->cur=0; d->path[0]=0; o_setmsg(d,"New document. Start typing."); }
                if(i==1){ d->mode=1; if(!d->buf){d->buf=(char*)kmalloc(4096); d->cap=4096;} const char *t="Name,Role,Hours\nAlice,Engineer,40\nBob,Designer,32\n"; int k=0; while(t[k]){d->buf[k]=t[k];k++;} d->buf[k]=0; d->len=k; d->cur=k; d->path[0]=0; o_setmsg(d,"New sheet (CSV). Edit directly."); }
                if(i==2){ d->mode=2; if(!d->buf){d->buf=(char*)kmalloc(4096); d->cap=4096;} const char *t="Title slide\nSubtitle\n---\nSlide 2\n- Point one\n- Point two\n"; int k=0; while(t[k]){d->buf[k]=t[k];k++;} d->buf[k]=0; d->len=k; d->cur=k; d->pages=2; d->path[0]=0; o_setmsg(d,"New slides. Use --- for new slide."); }
                if(i==3){ load_into_doc(d, "/TEST.PDF"); }
                return;
            }
        }
    }
}

const App app_office   = {"StrangeOffice", ICON_DOC, 0, 960, 640, o_open, o_draw, o_key, o_tick, o_close, o_mouse, 0, 0};
const App app_mail     = {"Mail",           ICON_CIRCLE, 0, 900, 560, o_open, o_draw, o_key, o_tick, o_close, o_mouse, 0, 0};
/* legacy names kept for compatibility */
const App app_writer   = {"Writer",     ICON_DOC, 0, 760, 480, o_open, o_draw, o_key, o_tick, o_close, o_mouse, 0, 0};
const App app_sheets   = {"Sheets",     ICON_DOC, 0, 900, 560, o_open, o_draw, o_key, o_tick, o_close, o_mouse, 0, 0};
const App app_slides   = {"Slides",     ICON_DOC, 0, 920, 580, o_open, o_draw, o_key, o_tick, o_close, o_mouse, 0, 0};
const App app_notes    = {"Notes",      ICON_DOC, 0, 700, 460, o_open, o_draw, o_key, o_tick, o_close, o_mouse, 0, 0};
const App app_pdf      = {"PDF Viewer", ICON_DOC, 0, 920, 620, o_open, o_draw, o_key, o_tick, o_close, o_mouse, 0, 0};
const App app_calendar = {"Calendar",   ICON_CIRCLE, 0, 900, 560, o_open, o_draw, o_key, o_tick, o_close, o_mouse, 0, 0};
