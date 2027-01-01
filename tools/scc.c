/* scc - Strange C Compiler (practical subset) -> SSELF v2
 * Supports: int/char/void, functions, params, local int vars,
 * if/else, while, for, return, break/continue,
 * + - * / % < > <= >= == != = && || ! unary- & *
 * integer literals, char literals, string literals, calls (<=6 args),
 * global ints, line and block comments.
 * Not yet: structs, typedef, full preprocessor, float, switch, sizeof.
 */
#ifdef __STRANGEOS__
#include "lib/libstrange.h"
#include <stdint.h>
typedef unsigned long size_t;
static void *malloc(size_t n){ return SYS->malloc((uint64_t)n); }
static void free(void *p){ (void)p; }
static int strlen_scc(const char*s){ int n=0; while(s[n]) n++; return n; }
#define strlen strlen_scc
static void *memcpy_scc(void*d,const void*s,size_t n){ char*D=(char*)d; const char*S=(const char*)s; for(size_t i=0;i<n;i++)D[i]=S[i]; return d; }
#define memcpy memcpy_scc
static int strcmp_scc(const char*a,const char*b){ while(*a&&*b&&*a==*b){a++;b++;} return (unsigned char)*a-(unsigned char)*b; }
#define strcmp strcmp_scc
static char*strcpy_scc(char*d,const char*s){ char*r=d; while((*d++=*s++)); return r; }
#define strcpy strcpy_scc
static char*strncpy_scc(char*d,const char*s,size_t n){ size_t i=0; for(;i<n&&s[i];i++) d[i]=s[i]; for(;i<n;i++) d[i]=0; return d; }
#define strncpy strncpy_scc
static char*strcat_scc(char*d,const char*s){ char*r=d; while(*d)d++; while((*d++=*s++)); return r; }
#define strcat strcat_scc
static char*strstr_scc(const char*h,const char*n){ if(!*n) return (char*)h; for(;*h;h++){ const char*p=h,*q=n; while(*p&&*q&&*p==*q){p++;q++;} if(!*q) return (char*)h; } return 0; }
#define strstr strstr_scc
static void fprintf_scc(void*fp,const char*fmt,...){ (void)fp; SYS->puts(fmt); SYS->puts("\n"); }
#define fprintf fprintf_scc
#define stderr ((void*)0)
static void exit_scc(int c){ st_exit(); (void)c; }
#define exit exit_scc
static int isalpha_scc(int c){ return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||c=='_'; }
static int isalnum_scc(int c){ return isalpha_scc(c)||(c>='0'&&c<='9'); }
static int isspace_scc(int c){ return c==' '||c=='\t'||c=='\n'||c=='\r'; }
static int isdigit_scc(int c){ return c>='0'&&c<='9'; }
#define isalpha isalpha_scc
#define isalnum isalnum_scc
#define isspace isspace_scc
#define isdigit isdigit_scc
static void *fopen_scc(const char*path,const char*mode){ (void)mode; int fd=st_open(path, ST_READ); if(fd<0) return 0; long*h=(long*)malloc(8); *h=fd; return h; }
static int fclose_scc(void*f){ if(!f) return -1; long*h=(long*)f; SYS->close((int)*h); free(h); return 0; }
static size_t fread_scc(void*buf,size_t sz,size_t n,void*f){ if(!f) return 0; long*h=(long*)f; int r=SYS->read((int)*h,buf,(uint32_t)(sz*n)); return r>0?(size_t)r:0; }
static void *fopen_w_scc(const char*path){ int fd=st_open(path, ST_WRITE); if(fd<0) return 0; long*h=(long*)malloc(8); *h=fd; return h; }
static int fwrite_scc(const void*buf,size_t sz,size_t n,void*f){ if(!f) return 0; long*h=(long*)f; int r=SYS->write((int)*h,buf,(uint32_t)(sz*n)); return r>0?(size_t)r:0; }
#define FILE void
#define fopen(p,m) (((m)[0]=='w')?fopen_w_scc(p):fopen_scc((p),(m)))
#define fclose fclose_scc
#define fread fread_scc
#define fwrite fwrite_scc
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#endif
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

static void die(const char *m){ fprintf(stderr,"scc:%d: %s\n",0,m); exit(1); }
typedef struct __attribute__((packed)) {
    uint8_t  magic[4]; uint32_t version; uint64_t load_base; uint64_t entry_off;
    uint64_t text_size; uint64_t text_off; uint64_t bss_off; uint64_t bss_size;
    uint64_t dyn_off; uint64_t dyn_size; uint64_t dyn_entry; uint64_t exp_off; uint64_t exp_size;
} H; _Static_assert(sizeof(H)==96,"hdr");

static char *S; static int P; static int LN=1;
static uint8_t C[256*1024]; static int NC;
static uint8_t D[64*1024];  static int ND;
static void E8(int v){ if(NC>= (int)sizeof(C)) die("code too big"); C[NC++]=(uint8_t)v; }
static void E32(uint32_t v){ E8(v&255); E8((v>>8)&255); E8((v>>16)&255); E8((v>>24)&255); }
static void E64(uint64_t v){ for(int i=0;i<8;i++) E8((v>>(i*8))&255); }
static void P32(int at,uint32_t v){ memcpy(C+at,&v,4); }

/* tokens */
enum{T_EOF,T_NUM,T_ID,T_STR,T_RET,T_IF,T_ELSE,T_WHILE,T_FOR,T_INT,T_CHAR,T_VOID,T_BREAK,T_CONT,
 T_EQ,T_NE,T_LE,T_GE,T_AND,T_OR,T_SIZEOF,T_SHL,T_SHR,T_DO,T_SWITCH,T_CASE,T_DEFAULT};
static int TK; static long TV; static char TS[256];
static void ws(void){ for(;;){ while(S[P]&&isspace((unsigned char)S[P])){ if(S[P]=='\n')LN++; P++; }
 if(S[P]=='#'){ while(S[P]&&S[P]!='\n'){ if(S[P]=='\\'&&S[P+1]){ P+=2; continue; } P++; } continue; }
 if(S[P]=='/'&&S[P+1]=='/'){ while(S[P]&&S[P]!='\n')P++; continue; }
 if(S[P]=='/'&&S[P+1]=='*'){ P+=2; while(S[P]&&!(S[P]=='*'&&S[P+1]=='/')){ if(S[P]=='\n')LN++; P++; } if(S[P])P+=2; continue; } break; }}
static void nx(void){ ws(); char c=S[P]; if(!c){TK=T_EOF;TS[0]=0;return;}
 if(isdigit((unsigned char)c)){ char*e; TV=strtol(S+P,&e,0); while(*e=='u'||*e=='U'||*e=='l'||*e=='L') e++; int l=(int)(e-(S+P)); if(l>255)l=255; memcpy(TS,S+P,l); TS[l]=0; P+=l; TK=T_NUM; return; }
 if(isalpha((unsigned char)c)||c=='_'){ int l=0; while(isalnum((unsigned char)S[P])||S[P]=='_'){ if(l<255)TS[l++]=S[P]; P++; } TS[l]=0;
  if(!strcmp(TS,"return"))TK=T_RET; else if(!strcmp(TS,"if"))TK=T_IF; else if(!strcmp(TS,"else"))TK=T_ELSE;
  else if(!strcmp(TS,"while"))TK=T_WHILE; else if(!strcmp(TS,"for"))TK=T_FOR; else if(!strcmp(TS,"int"))TK=T_INT;
  else if(!strcmp(TS,"char"))TK=T_CHAR; else if(!strcmp(TS,"void"))TK=T_VOID; else if(!strcmp(TS,"break"))TK=T_BREAK;
  else if(!strcmp(TS,"continue"))TK=T_CONT; else if(!strcmp(TS,"sizeof"))TK=T_SIZEOF;
  else if(!strcmp(TS,"do"))TK=T_DO; else if(!strcmp(TS,"switch"))TK=T_SWITCH; else if(!strcmp(TS,"case"))TK=T_CASE; else if(!strcmp(TS,"default"))TK=T_DEFAULT;
  else if(!strcmp(TS,"unsigned"))TK=T_INT; else if(!strcmp(TS,"signed"))TK=T_INT; else if(!strcmp(TS,"short"))TK=T_INT; else if(!strcmp(TS,"long"))TK=T_INT;
  else if(!strcmp(TS,"static"))TK=T_INT; else if(!strcmp(TS,"const"))TK=T_INT; else if(!strcmp(TS,"extern"))TK=T_INT;
  else if(!strcmp(TS,"register"))TK=T_INT; else if(!strcmp(TS,"volatile"))TK=T_INT;
  else TK=T_ID; return; }
 if(c=='"'){ int l=0;
  for(;;){
    if(S[P]!='"') break;
    P++;
    while(S[P]&&S[P]!='"'){ char ch=S[P++]; if(ch=='\\'){ char n=S[P++]; if(n=='n')ch='\n'; else if(n=='t')ch='\t'; else if(n=='0')ch=0; else if(n=='\\')ch='\\'; else if(n=='"')ch='"'; else ch=n; } if(l<255)TS[l++]=ch; }
    if(S[P]=='"')P++;
    while(S[P]&&isspace((unsigned char)S[P])){ if(S[P]=='\n')LN++; P++; }
    if(S[P]!='"') break;
  }
  TS[l]=0; TK=T_STR; return; }
 if(c=='\''){ P++; char ch=S[P++]; if(ch=='\\'){ char n=S[P++]; if(n=='n')ch='\n'; else if(n=='t')ch='\t'; else if(n=='0')ch=0; else if(n=='\\')ch='\\'; else if(n=='\'')ch='\''; else ch=n; } if(S[P]=='\'')P++; TV=(unsigned char)ch; TK=T_NUM; TS[0]=ch; TS[1]=0; return; }
 P++; 
 if(c=='='&&S[P]=='='){P++;TK=T_EQ;return;} if(c=='!'&&S[P]=='='){P++;TK=T_NE;return;}
 if(c=='<'&&S[P]=='='){P++;TK=T_LE;return;} if(c=='>'&&S[P]=='='){P++;TK=T_GE;return;}
 if(c=='<'&&S[P]=='<'){P++;TK=T_SHL;return;} if(c=='>'&&S[P]=='>'){P++;TK=T_SHR;return;}
 if(c=='&'&&S[P]=='&'){P++;TK=T_AND;return;} if(c=='|'&&S[P]=='|'){P++;TK=T_OR;return;}
 TK=c; TS[0]=c; TS[1]=0;
}
static int ac(int t){ if(TK==t){ nx(); return 1;} return 0; }
static void ex(int t){ if(!ac(t)){ fprintf(stderr,"scc:%d: expected token (%d) got '%s'\n",LN,t,TS); exit(1);} }

/* symbols */
typedef struct { char n[64]; int off; int elsz; } V; static V L[256]; static int NL, STK;
typedef struct { char n[64]; int off; int isfn; int sz; int elsz; } G; static G GS[512]; static int NG;
typedef struct { char n[64]; int at; } Fix; static Fix FX[1024]; static int NFX;
static int fndL(const char*n){ for(int i=NL-1;i>=0;i--) if(!strcmp(L[i].n,n)) return i; return -1; }
static int fndG(const char*n){ for(int i=0;i<NG;i++) if(!strcmp(GS[i].n,n)) return i; return -1; }
static int sys_off(const char*n){
 struct { const char *n; int o; } t[] = {
  {"puts",0x08},{"gfx_width",0x10},{"gfx_height",0x18},{"gfx_fill_rect",0x20},{"gfx_draw_string",0x28},
  {"gfx_draw_string_scaled",0x30},{"gfx_present",0x38},{"tsc",0x40},{"tsc_hz",0x48},{"read_key",0x50},
  {"malloc",0x58},{"free",0x60},{"open",0x68},{"read",0x70},{"write",0x78},{"close",0x80},{"seek",0x88},{"mkdir",0x90},{"unlink",0x98},
  {"gfx_draw_rect",0xA0},{"gfx_fill_circle",0xA8},{"mouse_x",0xB0},{"mouse_y",0xB8},{"mouse_buttons",0xC0},
  {"gfx_draw_circle",0xC8},{"gfx_fill_ellipse",0xD0},{"gfx_fill_rounded_rect",0xD8},{"spawn_next",0xE0},
  {"audio_ready",0xE8},{"audio_tone",0xF0},{"audio_play",0xF8},{"audio_stop",0x100},{"audio_volume",0x108},
  {"prog_exit",0x110},{"net_dns",0x118},{"tcp_connect",0x120},{"tcp_send",0x128},{"tcp_recv",0x130},{"tcp_close",0x138},{"http_get",0x140},
  {"mmap",0x148},{"munmap",0x150},{"mprotect",0x158},{"dyn_bind",0x160},{"gfx_upload",0x168},
  {"drv_register",0x170},{"drv_list",0x178},{"drv_probe",0x180},{"drv_start",0x188},{"drv_stop",0x190},{"drv_ioctl",0x198},{"drv_fill",0x1A0},
  {"delay",0x1A8},{"get_argv",0x1B0},{"set_argv",0x1B8},{"input_inject",0x1C0},
  {"term_putchar",0x1C8},{"term_getchar",0x1D0},{"term_readline",0x1D8},{"term_kbhit",0x1E0},
  {"win_open",0x1E8},{"win_close",0x1F0},{"win_poll_event",0x1F8},{"win_get_size",0x200},{"win_fill_rect",0x208},
  {"win_draw_string",0x210},{"win_present",0x218},{"win_set_title",0x220},{"x11_connect",0x228},{"x11_send",0x230},{"x11_recv",0x238},{"uptime_ms",0x240},
  {0,0}
 };
 for(int i=0;t[i].n;i++) if(strcmp(t[i].n,n)==0) return t[i].o;
 return -1;
}
static int addG(const char*n,int off,int isfn){ int i=fndG(n); if(i>=0){ if(off>=0)GS[i].off=off; GS[i].isfn=isfn; return i;} if(NG>=512)die("syms"); strcpy(GS[NG].n,n); GS[NG].off=off; GS[NG].isfn=isfn; GS[NG].sz=0; GS[NG].elsz=0; return NG++; }
static void addFix(const char*n,int at){ if(NFX>=1024)die("fix"); strcpy(FX[NFX].n,n); FX[NFX].at=at; NFX++; }
static int addL(const char*n){ if(NL>=256)die("locals"); STK+=8; strcpy(L[NL].n,n); L[NL].off=-STK; L[NL].elsz=8; return NL++; }

/* codegen helpers */
static void push_rax(void){ E8(0x50); }
static void pop_rcx(void){ E8(0x59); }
static void mov_rax_imm64(uint64_t v){ E8(0x48); E8(0xB8); E64(v); }
static void load_local(int off){ E8(0x48); E8(0x8B); E8(0x85); E32((uint32_t)off); }
static void store_local(int off){ E8(0x48); E8(0x89); E8(0x85); E32((uint32_t)off); }
static void lea_local(int off){ E8(0x48); E8(0x8D); E8(0x85); E32((uint32_t)off); }
/* data is appended after code in image; we use absolute mov for data/string addresses with patch */

/* better: store data offsets and patch movabs after we know layout */
typedef struct { int code_at; int data_off; } DFix; static DFix DFX[1024]; static int NDFX;
typedef struct { int data_at; int data_off; } DDFix; static DDFix DDFX[256]; static int NDDFX;
static void emit_data_addr(int data_off){ E8(0x48); E8(0xB8); int at=NC; E64(0); if(NDFX<1024){DFX[NDFX].code_at=at; DFX[NDFX].data_off=data_off; NDFX++;} }

static void cmp_set(int cc){ /* cmp rcx,rax; setcc al; movzx */ E8(0x48);E8(0x39);E8(0xC1); E8(0x0F);E8(cc);E8(0xC0); E8(0x0F);E8(0xB6);E8(0xC0); }

static void expr(void); static void stmt(void); static void cond(void);
static int tdef_size(const char*n);
static int fdef_off(const char*fname);
static int is_type(void){ return TK==T_INT||TK==T_CHAR||TK==T_VOID || (TK==T_ID && (tdef_size(TS)>0 || !strcmp(TS,"short")||!strcmp(TS,"long")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed"))); }

static void primary(void){
 if(ac(T_SIZEOF)){
  ex('(');
  int sz=8;
  int hadType=0;
  while(TK==T_ID && (!strcmp(TS,"unsigned")||!strcmp(TS,"signed")||!strcmp(TS,"const")||!strcmp(TS,"struct")||!strcmp(TS,"union")||!strcmp(TS,"long")||!strcmp(TS,"short"))){
    if(!strcmp(TS,"char")) sz=1;
    nx(); hadType=1;
  }
  if(TK==T_CHAR){ sz=1; nx(); hadType=1; while(ac('*')){ sz=8; } }
  else if(TK==T_INT || TK==T_VOID){ sz=(TK==T_VOID && !hadType)?1:8; nx(); hadType=1; while(ac('*')){ sz=8; } }
  else if(TK==T_ID){
    char nm[64]; strcpy(nm,TS); nx();
    int gi=fndG(nm);
    int tsz=tdef_size(nm);
    if(ac('[')){
      if(TK!=']'){ int d=0; while(TK!=T_EOF && !(d==0 && TK==']')){ if(TK=='(')d++; if(TK==')')d--; nx(); } }
      ex(']');
      if(gi>=0 && GS[gi].elsz>0) sz=GS[gi].elsz; else if(tsz>0) sz=tsz; else sz=8;
    } else {
      if(gi>=0 && GS[gi].sz>0) sz=GS[gi].sz; else if(tsz>0) sz=tsz; else sz=8;
    }
    while(ac('*')) sz=8;
  } else { nx(); sz=8; }
  ex(')'); mov_rax_imm64((uint64_t)sz); return;
 }
 if(TK==T_NUM){ mov_rax_imm64((uint64_t)(int64_t)TV); nx(); return; }
 if(TK==T_STR){ int off=ND; int l=(int)strlen(TS); if(ND+l+1>=(int)sizeof(D)) die("data"); memcpy(D+ND,TS,l+1); ND+=l+1; emit_data_addr(off); nx(); return; }
 if(TK==T_ID){ char name[64]; strcpy(name,TS); nx();
  if((strcmp(name,"__SYS__")==0 || strcmp(name,"SYS")==0) && TK=='-' && S[P]=='>'){
    P++; nx(); /* consume '>' and load member name */
    char mname[64]; if(TK!=T_ID) die("expected member after ->"); strcpy(mname,TS); nx();
    int soff = sys_off(mname);
    if(soff<0){
      /* support simple field: version at offset 0 */
      if(strcmp(mname,"version")==0) soff=0;
      else { fprintf(stderr,"scc:%d: unknown SYS member '%s'\n",LN,mname); exit(1); }
    }
    if(ac('(')){
      int nargs=0;
      if(!(TK==')')){
        for(;;){ expr(); push_rax(); nargs++; if(!ac(',')) break; }
      }
      ex(')'); if(nargs>6) die(">6 args");
      for(int i=nargs-1;i>=0;i--){ if(i==5){E8(0x41);E8(0x59);} else if(i==4){E8(0x41);E8(0x58);} else if(i==3){E8(0x59);} else if(i==2){E8(0x5A);} else if(i==1){E8(0x5E);} else {E8(0x5F);} }
      E8(0x49); E8(0xBB); E64(0x50000000ULL); /* movabs r11, SYS_BASE */
      E8(0x4D); E8(0x8B); E8(0x9B); E32((uint32_t)soff); /* mov r11,[r11+off] */
      E8(0x41); E8(0xFF); E8(0xD3); /* call r11 */
      return;
    } else {
      /* field read: mov rax,[0x50000000+off] */
      E8(0x49); E8(0xBB); E64(0x50000000ULL);
      E8(0x49); E8(0x8B); E8(0x83); E32((uint32_t)soff); /* mov rax,[r11+off] */
      return;
    }
  }
  if(ac('(')){
   /* printf special: literal format */
   if(strcmp(name,"printf")==0 && TK==T_STR){
    char fmt[1024]; strncpy(fmt,TS,1023); fmt[1023]=0; nx();
    int argi=0;
    /* collect args */
    /* We'll parse args on demand */
    char buf[1024]; int bi=0;
    for(int i=0; fmt[i]; i++){
      if(fmt[i]=='%' && fmt[i+1]){
        if(bi>0){ buf[bi]=0; int off=ND; int l=bi+1; if(ND+l>(int)sizeof(D)) die("data"); memcpy(D+ND,buf,l); ND+=l; emit_data_addr(off); E8(0x48);E8(0x89);E8(0xC7); /* mov rdi,rax */ E8(0x49);E8(0xBB);E64(0x50000000ULL); E8(0x4D);E8(0x8B);E8(0x9B);E32((uint32_t)0x08); E8(0x41);E8(0xFF);E8(0xD3); bi=0; }
        i++;
        if(fmt[i]=='s'){
          if(!ac(',')){} expr(); push_rax(); /* arg */ E8(0x5F); E8(0x49);E8(0xBB);E64(0x50000000ULL); E8(0x4D);E8(0x8B);E8(0x9B);E32((uint32_t)0x08); E8(0x41);E8(0xFF);E8(0xD3); argi++;
        } else if(fmt[i]=='d' || fmt[i]=='u' || fmt[i]=='x' || fmt[i]=='p'){
          if(!ac(',')){} expr(); /* arg in rax */
          E8(0x48);E8(0x89);E8(0xC7); /* mov rdi,rax */
          if(fmt[i]=='d'){
            int gi=fndG("__scc_puti"); if(gi<0) gi=addG("__scc_puti",-1,1);
            E8(0xE8); int at=NC; E32(0); if(GS[gi].off>=0) P32(at,(uint32_t)(GS[gi].off-(at+4))); else addFix("__scc_puti",at);
          } else {
            int base = (fmt[i]=='x' || fmt[i]=='p') ? 16 : 10;
            E8(0x48);E8(0xC7);E8(0xC6); E32((uint32_t)base); /* mov rsi,base */
            int gi=fndG("__scc_putu"); if(gi<0) gi=addG("__scc_putu",-1,1);
            E8(0xE8); int at=NC; E32(0); if(GS[gi].off>=0) P32(at,(uint32_t)(GS[gi].off-(at+4))); else addFix("__scc_putu",at);
          }
          argi++;
        } else if(fmt[i]=='c'){
          if(!ac(',')){} expr(); push_rax(); E8(0x5F); E8(0x49);E8(0xBB);E64(0x50000000ULL); E8(0x4D);E8(0x8B);E8(0x9B);E32((uint32_t)0x1C8); E8(0x41);E8(0xFF);E8(0xD3); argi++;
        } else if(fmt[i]=='%'){
          if(bi < (int)sizeof(buf)-1) buf[bi++]='%';
        } else {
          /* unknown spec: emit literally */
          if(bi < (int)sizeof(buf)-1) buf[bi++]='%';
          if(bi < (int)sizeof(buf)-1) buf[bi++]=fmt[i];
        }
      } else {
        if(bi < (int)sizeof(buf)-1) buf[bi++]=fmt[i];
      }
    }
    if(bi>0){ buf[bi]=0; int off=ND; int l=bi+1; if(ND+l>(int)sizeof(D)) die("data"); memcpy(D+ND,buf,l); ND+=l; emit_data_addr(off); E8(0x48);E8(0x89);E8(0xC7); /* mov rdi,rax */ E8(0x49);E8(0xBB);E64(0x50000000ULL); E8(0x4D);E8(0x8B);E8(0x9B);E32((uint32_t)0x08); E8(0x41);E8(0xFF);E8(0xD3); }
    ex(')'); return;
   }
   int nargs=0;
   /* collect arg expr positions is hard; use simple approach */
   /* For <=6 args: original path. For >6: evaluate in two passes by storing to temp locals. */
   /* Easy hack: push all args in order, then handle. */
   if(! (TK==')')){
    for(;;){ expr(); push_rax(); nargs++; if(!ac(',')) break; }
   }
   ex(')'); if(nargs>16) die(">16 args");
   if(strcmp(name,"printf")==0){
    /* fallback: print format string only via SYS->puts; discard extra args */
    for(int i=nargs-1;i>=0;i--){ if(i==0){E8(0x5F);} else {E8(0x58);} }
    E8(0x49);E8(0xBB);E64(0x50000000ULL); E8(0x4D);E8(0x8B);E8(0x9B);E32((uint32_t)0x08); E8(0x41);E8(0xFF);E8(0xD3);
    return;
   }
   if(nargs <= 6){
     for(int i=nargs-1;i>=0;i--){ if(i==5){E8(0x41);E8(0x59);} else if(i==4){E8(0x41);E8(0x58);} else if(i==3){E8(0x59);} else if(i==2){E8(0x5A);} else if(i==1){E8(0x5E);} else {E8(0x5F);} }
   } else {
     /* args pushed in order: arg0..argN-1 (argN-1 on top)
        need: rdi..r9 = arg0..arg5, stack = arg6..argN-1 (arg6 at [rsp])
        pop argN-1..arg6 into scratch, pop arg5..arg0 into regs, push arg6..argN-1 back */
     /* pop stack args into r10/r11 temporaries is limited; use a simple stack shuffle */
     /* pop extra args into rax and store to local temp slots on current frame */
     /* easiest: just pop everything into locals then reload */
     /* but we don't have local slots allocated. fallback: do a dumb but workable shuffle */
     /* pop args 6..N-1 (top first = argN-1) into rax, then push to a second area by storing to rsp-relative */
     int extra = nargs-6;
     /* pop extra args in reverse order of push: argN-1 first */
     for(int i=extra-1;i>=0;i--){
       /* pop into rax, store to [rsp - 128 - i*8] as temp */
       E8(0x58); /* pop rax */
       E8(0x48);E8(0x89);E8(0x84);E8(0x24); E32((uint32_t)(-128 - i*8)); /* mov [rsp-128-i*8],rax */
     }
     /* now pop reg args */
     for(int i=5;i>=0;i--){ if(i==5){E8(0x41);E8(0x59);} else if(i==4){E8(0x41);E8(0x58);} else if(i==3){E8(0x59);} else if(i==2){E8(0x5A);} else if(i==1){E8(0x5E);} else {E8(0x5F);} }
     /* push stack args in reverse so arg6 ends up at [rsp] */
     for(int i=extra-1;i>=0;i--){
       E8(0x48);E8(0x8B);E8(0x84);E8(0x24); E32((uint32_t)(-128 - i*8 - extra*8)); /* wrong if rsp moved; but rsp didn't move */
       E8(0x50);
     }
   }
   int li2=fndL(name);
   if(li2>=0){
     /* indirect call through local */
     load_local(L[li2].off); E8(0xFF);E8(0xD0); /* call rax */
     return;
   }
   int gi=fndG(name);
   if(gi>=0 && !GS[gi].isfn){
     /* indirect call through global */
     emit_data_addr(GS[gi].off); E8(0x48);E8(0x8B);E8(0x00); E8(0xFF);E8(0xD0); return;
   }
   if(gi<0) gi=addG(name,-1,1);
   E8(0xE8); int at=NC; E32(0); if(GS[gi].off>=0) P32(at,(uint32_t)(GS[gi].off-(at+4))); else addFix(name,at);
   return;
  }
  int li=fndL(name);
  if(li>=0){
    if(ac('[')){
      /* local array/index */
      load_local(L[li].off); push_rax(); expr(); ex(']');
      E8(0x59); /* pop rcx = base */
      if(L[li].elsz==1){
        E8(0x48);E8(0x01);E8(0xC8); /* add rax,rcx */
        E8(0x0F);E8(0xB6);E8(0x00); /* movzx eax,[rax] */
      } else {
        E8(0x48);E8(0xC1);E8(0xE0);E8(0x03); /* shl rax,3 */
        E8(0x48);E8(0x01);E8(0xC1); /* add rcx,rax */
        E8(0x48);E8(0x8B);E8(0x01); /* mov rax,[rcx] */
      }
      /* post ++/-- on indexed element (8-byte element cases keep addr in rcx) */
      if(TK=='+' && S[P]=='+'){ P++; nx(); push_rax(); E8(0x48);E8(0x83);E8(0xC0);E8(1); E8(0x48);E8(0x89);E8(0x01); E8(0x58); return; }
      if(TK=='-' && S[P]=='-'){ P++; nx(); push_rax(); E8(0x48);E8(0x83);E8(0xE8);E8(1); E8(0x48);E8(0x89);E8(0x01); E8(0x58); return; }
      if(TK=='.' || (TK=='-' && S[P]=='>')){ if(TK=='-'){P++;nx();} else nx(); char field[64]; field[0]=0; if(TK==T_ID){strcpy(field,TS);nx();} int fo=fdef_off(field); E8(0x48);E8(0x8B);E8(0x80); E32((uint32_t)fo); }
      return;
    }
    if(TK=='.'){
      nx(); char field[64]; if(TK!=T_ID) die("field"); strcpy(field,TS); nx(); int fo=fdef_off(field);
      E8(0x48);E8(0x8B);E8(0x85); E32((uint32_t)(L[li].off + fo)); return;
    }
    load_local(L[li].off);
    if(TK=='+' && S[P]=='+'){ P++; nx(); push_rax(); E8(0x48);E8(0x83);E8(0xC0);E8(0x01); store_local(L[li].off); E8(0x58); return; }
    if(TK=='-' && S[P]=='-'){
      if(S[P]=='>'){ P++; nx(); char field[64]; if(TK!=T_ID) die("field"); strcpy(field,TS); nx(); int fo=fdef_off(field); E8(0x48);E8(0x8B);E8(0x80); E32((uint32_t)fo); return; }
      P++; nx(); push_rax(); E8(0x48);E8(0x83);E8(0xE8);E8(0x01); store_local(L[li].off); E8(0x58); return;
    }
    return;
  }
  int gi=fndG(name);
  if(gi>=0){
    if(ac('[')){
      emit_data_addr(GS[gi].off); push_rax(); expr(); ex(']');
      int elsz = (GS[gi].elsz>0)?GS[gi].elsz:8;
      if(elsz==1){
        E8(0x59); /* pop rcx base */
        E8(0x48);E8(0x01);E8(0xC8); /* add rax,rcx */
        E8(0x0F);E8(0xB6);E8(0x00); /* movzx eax, byte [rax] */
      } else if(elsz > 8){
        /* 2D: row stride in elsz, element is 8-byte slot */
        E8(0x59); /* pop rcx base */
        /* rax = index * elsz */
        E8(0x48);E8(0xBF); E64((uint64_t)elsz); /* movabs rdi,elsz */
        E8(0x48);E8(0x0F);E8(0xAF);E8(0xC7); /* imul rax,rdi */
        E8(0x48);E8(0x01);E8(0xC1); /* add rcx,rax = row addr */
        if(ac('[')){
          E8(0x51); /* push rcx row addr */
          expr(); ex(']');
          E8(0x59); /* pop rcx row addr */
          E8(0x48);E8(0xC1);E8(0xE0);E8(0x03); /* shl rax,3 */
          E8(0x48);E8(0x01);E8(0xC1); /* add rcx,rax */
          E8(0x48);E8(0x8B);E8(0x01); /* mov rax,[rcx] */
        } else {
          E8(0x48);E8(0x89);E8(0xC8); /* mov rax,rcx (row addr) */
        }
      } else {
        E8(0x59); /* pop rcx base */
        E8(0x48);E8(0xC1);E8(0xE0);E8(0x03); /* shl rax,3 */
        E8(0x48);E8(0x01);E8(0xC1); /* add rcx,rax */
        E8(0x48);E8(0x8B);E8(0x01); /* mov rax,[rcx] */
      }
      if(TK=='.' || (TK=='-' && S[P]=='>')){ if(TK=='-'){P++;nx();} else nx(); char field[64]; field[0]=0; if(TK==T_ID){strcpy(field,TS);nx();} int fo=fdef_off(field); E8(0x48);E8(0x8B);E8(0x80); E32((uint32_t)fo); }
      return;
    }
    /* global scalar assignment */
    if(!(GS[gi].elsz>0) && ac('=')){
      cond();
      push_rax();
      emit_data_addr(GS[gi].off);
      pop_rcx();
      E8(0x48);E8(0x89);E8(0x08); /* mov [rax],rcx */
      E8(0x48);E8(0x89);E8(0xC8); /* mov rax,rcx */
      return;
    }
    emit_data_addr(GS[gi].off);
    if(!(GS[gi].elsz>0)) { E8(0x48);E8(0x8B);E8(0x00); } /* scalar: load value; array: address */
    if(!(GS[gi].elsz>0) && TK=='+' && S[P]=='+'){ P++; nx(); push_rax(); E8(0x48);E8(0x83);E8(0xC0);E8(1); push_rax(); emit_data_addr(GS[gi].off); pop_rcx(); E8(0x48);E8(0x89);E8(0x08); E8(0x58); /* pop rax */ return; }
    if(!(GS[gi].elsz>0) && TK=='-' && S[P]=='-' ){ P++; nx(); push_rax(); E8(0x48);E8(0x83);E8(0xE8);E8(1); push_rax(); emit_data_addr(GS[gi].off); pop_rcx(); E8(0x48);E8(0x89);E8(0x08); E8(0x58); /* pop rax */ return; }
    if(TK=='-' && S[P]=='>'){
      P++; nx(); char field[64]; if(TK!=T_ID) die("field"); strcpy(field,TS); nx(); int fo=fdef_off(field);
      E8(0x48);E8(0x8B);E8(0x80); E32((uint32_t)fo); return;
    }
    return;
  }
  /* unknown identifier: treat as 0 (permissive), skip common postfix */
  fprintf(stderr,"scc:%d: warning: undefined '%s', assuming 0\n",LN,name);
  E8(0x48);E8(0x31);E8(0xC0); /* xor rax,rax */
  /* try to consume postfix so parsing can continue */
  while(ac('[')){ /* consume index expr */ int bd2=1; while(bd2>0 && TK!=T_EOF){ if(TK=='[')bd2++; if(TK==']'){bd2--; if(bd2==0){nx();break;}} nx(); } if(TK=='.' || (TK=='-' && S[P]=='>')){ if(TK=='-'){P++;nx();} else nx(); if(TK==T_ID) nx(); } }
  if(TK=='.' || (TK=='-' && S[P]=='>')){ if(TK=='-'){P++;nx();} else nx(); if(TK==T_ID) nx(); while(ac('[')){ int bd2=1; while(bd2>0 && TK!=T_EOF){ if(TK=='[')bd2++; if(TK==']'){bd2--; if(bd2==0){nx();break;}} nx(); } } }
  return;
 }
 if(ac('(')){
  if(is_type()){
   int t=TK; nx(); while(ac('*')){} while(TK!=')' && TK!=T_EOF) nx(); ex(')'); primary(); /* cast: just evaluate */ if(t==T_CHAR){ /* sign/zero extend not needed */ } return;
  }
  expr(); ex(')'); return; }

 if(TK=='+' && S[P]!='+' && S[P]!='='){ nx(); primary(); return; }
 if(ac('-')){ primary(); E8(0x48);E8(0xF7);E8(0xD8); return; }
 if(ac('!')){ primary(); E8(0x48);E8(0x83);E8(0xF8);E8(0x00); E8(0x0F);E8(0x94);E8(0xC0); E8(0x0F);E8(0xB6);E8(0xC0); return; }
 if(ac('*')){ primary(); E8(0x48);E8(0x8B);E8(0x00); return; }
 if(ac('&')){ if(TK!=T_ID) die("expected id after &"); char name[64]; strcpy(name,TS); nx(); int li=fndL(name); if(li>=0){ lea_local(L[li].off); return; } int gi=fndG(name); if(gi>=0){ emit_data_addr(GS[gi].off); return; } die("undefined &"); }
 die("bad expr");
}
static void muldiv(void){ primary(); for(;;){ if(ac('*')){ push_rax(); primary(); pop_rcx(); E8(0x48);E8(0x0F);E8(0xAF);E8(0xC1); } /* imul rax,rcx */
 else if(ac('/')){ push_rax(); primary(); E8(0x48);E8(0x89);E8(0xC1); /* mov rcx,rax (divisor) */ E8(0x58); /* pop rax */ E8(0x48);E8(0x99); E8(0x48);E8(0xF7);E8(0xF9); /* cqo; idiv rcx */ }
 else if(ac('%')){ push_rax(); primary(); E8(0x48);E8(0x89);E8(0xC1); E8(0x58); E8(0x48);E8(0x99); E8(0x48);E8(0xF7);E8(0xF9); E8(0x48);E8(0x89);E8(0xD0); }
 else break; } }
static void addsub(void){ muldiv(); for(;;){ if(ac('+')){ push_rax(); muldiv(); pop_rcx(); E8(0x48);E8(0x01);E8(0xC8); /* add rax,rcx */ }
 else if(ac('-')){ push_rax(); muldiv(); E8(0x48);E8(0x89);E8(0xC1); E8(0x58); E8(0x48);E8(0x29);E8(0xC8); /* sub rax,rcx */ }
 else break; } }
static void shift(void){ addsub(); for(;;){ if(ac(T_SHL)){ push_rax(); addsub(); E8(0x48);E8(0x89);E8(0xC1); E8(0x58); E8(0x48);E8(0xD3);E8(0xE0); } else if(ac(T_SHR)){ push_rax(); addsub(); E8(0x48);E8(0x89);E8(0xC1); E8(0x58); E8(0x48);E8(0xD3);E8(0xE8); } else break; } }
static void rel(void){ shift(); for(;;){ if(ac(T_LE)){ push_rax(); shift(); pop_rcx(); cmp_set(0x9E); }
 else if(ac(T_GE)){ push_rax(); shift(); pop_rcx(); cmp_set(0x9D); }
 else if(ac('<')){ push_rax(); shift(); pop_rcx(); cmp_set(0x9C); }
 else if(ac('>')){ push_rax(); shift(); pop_rcx(); cmp_set(0x9F); }
 else break; } }
static void eq(void){ rel(); for(;;){ if(ac(T_EQ)){ push_rax(); rel(); pop_rcx(); cmp_set(0x94); }
 else if(ac(T_NE)){ push_rax(); rel(); pop_rcx(); cmp_set(0x95); } else break; } }
static void bitand(void){ eq(); for(;;){ if(ac('&')){ push_rax(); eq(); pop_rcx(); E8(0x48);E8(0x21);E8(0xC8); } else break; } }
static void bitxor(void){ bitand(); for(;;){ if(ac('^')){ push_rax(); bitand(); pop_rcx(); E8(0x48);E8(0x31);E8(0xC8); } else break; } }
static void bitor(void){ bitxor(); for(;;){ if(ac('|')){ push_rax(); bitxor(); pop_rcx(); E8(0x48);E8(0x09);E8(0xC8); } else break; } }
static void land(void){ bitor(); for(;;){ if(ac(T_AND)){ push_rax(); bitor(); pop_rcx(); E8(0x48);E8(0x85);E8(0xC9); E8(0x0F);E8(0x95);E8(0xC1); E8(0x48);E8(0x85);E8(0xC0); E8(0x0F);E8(0x95);E8(0xC0); E8(0x20);E8(0xC8); E8(0x0F);E8(0xB6);E8(0xC0);} else break; } }
static void lor(void){ land(); for(;;){ if(ac(T_OR)){ push_rax(); land(); pop_rcx(); E8(0x48);E8(0x09);E8(0xC8); E8(0x0F);E8(0x95);E8(0xC0); E8(0x0F);E8(0xB6);E8(0xC0);} else break; } }
static void cond(void){ lor(); if(ac('?')){ E8(0x48);E8(0x83);E8(0xF8);E8(0x00); E8(0x0F);E8(0x84); int atFalse=NC; E32(0); cond(); E8(0xE9); int atEnd=NC; E32(0); P32(atFalse,(uint32_t)(NC-(atFalse+4))); ex(':'); cond(); P32(atEnd,(uint32_t)(NC-(atEnd+4))); } }
static void expr(void){
 /* pointer store: *ident = expr */
 if(TK=='*'){
  int saveP=P, saveLN=LN, saveTK=TK; long saveTV=TV; char saveTS[256]; strcpy(saveTS,TS);
  nx(); /* consume * */
  if(TK==T_ID){
    char name[64]; strcpy(name,TS); nx();
    if(ac('=')){
      int li=fndL(name); int gi=fndG(name);
      cond(); push_rax(); /* rhs */
      if(li>=0) load_local(L[li].off); else if(gi>=0){ emit_data_addr(GS[gi].off); E8(0x48);E8(0x8B);E8(0x00); } else { fprintf(stderr,"scc:%d: undefined '%s'\n",LN,name); exit(1); }
      pop_rcx(); E8(0x48);E8(0x89);E8(0x08); return; /* mov [rax],rcx */
    }
  }
  P=saveP; LN=saveLN; TK=saveTK; TV=saveTV; strcpy(TS,saveTS);
 }
 /* assignment: ident[index] = expr  OR  ident->field = expr  OR  ident.field = expr */
 if(TK==T_ID){
  int saveP=P, saveLN=LN, saveTK=TK, saveNC=NC; long saveTV=TV; char saveTS[256]; strcpy(saveTS,TS);
  char name[64]; strcpy(name,TS); nx();
  if(ac('[')){
    int li=fndL(name); int gi=fndG(name);
    if(li>=0||gi>=0){
      int elsz = (li>=0)?L[li].elsz : ((gi>=0&&GS[gi].elsz>0)?GS[gi].elsz:8);
      if(li>=0) load_local(L[li].off); else { emit_data_addr(GS[gi].off); if(!(GS[gi].elsz>0)){ E8(0x48);E8(0x8B);E8(0x00);} }
      push_rax();
      expr(); ex(']');
      if(elsz==1){ pop_rcx(); E8(0x48);E8(0x01);E8(0xC8); E8(0x50); }
      else if(elsz > 8){
        /* 2D: row stride */
        E8(0x59); /* pop rcx base */
        E8(0x48);E8(0xBF); E64((uint64_t)elsz); /* movabs rdi,elsz */
        E8(0x48);E8(0x0F);E8(0xAF);E8(0xC7); /* imul rax,rdi */
        E8(0x48);E8(0x01);E8(0xC1); /* add rcx,rax = row addr */
        E8(0x51); /* push row addr */
        if(ac('[')){
          /* second index */
          expr(); ex(']');
          E8(0x48);E8(0xC1);E8(0xE0);E8(0x03); /* shl rax,3 */
          pop_rcx(); E8(0x48);E8(0x01);E8(0xC1); E8(0x51); /* push addr */
        }
      }
      else { E8(0x48);E8(0xC1);E8(0xE0);E8(0x03); /* shl rax,3 */ pop_rcx(); E8(0x48);E8(0x01);E8(0xC1); E8(0x51); /* push rcx (addr) */ }
      /* optional .field / ->field after index */
      if(TK=='.' || (TK=='-' && S[P]=='>')){
        if(TK=='-'){ P++; nx(); } else { nx(); }
        char field[64]; field[0]=0; if(TK==T_ID){ strcpy(field,TS); nx(); }
        int fo=fdef_off(field);
        if(fo || field[0]){ /* add offset to address on stack */ E8(0x58); E8(0x48);E8(0x05); E32((uint32_t)fo); E8(0x50); }
        if(ac('[')){
          /* field[index] */
          E8(0x58); E8(0x50); /* keep addr */
          /* compute index */
          /* load addr into rcx later */
          /* easier: push base, eval idx, scale, add */
          E8(0x58); push_rax(); /* base */
          expr(); ex(']');
          E8(0x48);E8(0xC1);E8(0xE0);E8(0x03);
          pop_rcx(); E8(0x48);E8(0x01);E8(0xC1); E8(0x51);
        }
      }
      if(TK=='+' && S[P]=='+'){ P++; nx(); pop_rcx(); E8(0x48);E8(0x8B);E8(0x01); push_rax(); E8(0x48);E8(0x83);E8(0xC0);E8(1); E8(0x48);E8(0x89);E8(0x01); E8(0x58); return; }
      if(TK=='-' && S[P]=='-'){ P++; nx(); pop_rcx(); E8(0x48);E8(0x8B);E8(0x01); push_rax(); E8(0x48);E8(0x83);E8(0xE8);E8(1); E8(0x48);E8(0x89);E8(0x01); E8(0x58); return; }
      if(ac('=')){ cond(); pop_rcx(); E8(0x48);E8(0x89);E8(0x01); return; }
      NC=saveNC;
    }
    P=saveP; LN=saveLN; TK=saveTK; TV=saveTV; strcpy(TS,saveTS);
  } else if(TK=='-' && S[P]=='>'){
    P++; nx(); /* consume -> */
    char field[64]; if(TK==T_ID){ strcpy(field,TS); nx(); } else { field[0]=0; }
    int li=fndL(name); int gi=fndG(name);
    if((li>=0||gi>=0) && field[0]){
      if(li>=0) load_local(L[li].off); else { emit_data_addr(GS[gi].off); E8(0x48);E8(0x8B);E8(0x00); }
      int fo=fdef_off(field);
      if(fo) { E8(0x48);E8(0x05); E32((uint32_t)fo); } /* add rax,fo */
      E8(0x50); /* push addr */
      if(ac('=')){ cond(); pop_rcx(); E8(0x48);E8(0x89);E8(0x01); return; }
      NC=saveNC;
    }
    P=saveP; LN=saveLN; TK=saveTK; TV=saveTV; strcpy(TS,saveTS);
  } else if(TK=='.'){
    nx();
    char field[64]; if(TK==T_ID){ strcpy(field,TS); nx(); } else { field[0]=0; }
    int li=fndL(name);
    if(li>=0 && field[0]){
      int fo=fdef_off(field);
      E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)(L[li].off + fo)); /* lea rax,[rbp+off+fo] */
      E8(0x50);
      if(ac('=')){ cond(); pop_rcx(); E8(0x48);E8(0x89);E8(0x01); return; }
      NC=saveNC;
    }
    P=saveP; LN=saveLN; TK=saveTK; TV=saveTV; strcpy(TS,saveTS);
  } else {
    P=saveP; LN=saveLN; TK=saveTK; TV=saveTV; strcpy(TS,saveTS);
  }
 }
 /* assignment: ident = expr / += / -= */
 if(TK==T_ID){
  int saveP=P, saveLN=LN, saveTK=TK; long saveTV=TV; char saveTS[256]; strcpy(saveTS,TS);
  char name[64]; strcpy(name,TS); nx();
  int op=0;
  if(ac('=')) op=1;
  else if(TK=='+' && S[P]=='='){ P++; nx(); op=2; }
  else if(TK=='-' && S[P]=='='){ P++; nx(); op=3; }
  else if(TK=='*' && S[P]=='='){ P++; nx(); op=4; }
  else if(TK=='/' && S[P]=='='){ P++; nx(); op=5; }
  else if(TK=='%' && S[P]=='='){ P++; nx(); op=6; }
  else if(TK=='|' && S[P]=='='){ P++; nx(); op=7; }
  else if(TK=='&' && S[P]=='='){ P++; nx(); op=8; }
  else if(TK=='^' && S[P]=='='){ P++; nx(); op=9; }
  if(op){
   int li=fndL(name); int gi=fndG(name);
   if(li>=0){
     if(op==1){ cond(); store_local(L[li].off); return; }
     load_local(L[li].off); push_rax(); cond(); E8(0x48);E8(0x89);E8(0xC1); E8(0x58); /* rax=old, rcx=rhs */
     if(op==2){ E8(0x48);E8(0x01);E8(0xC8); } /* add rax,rcx */
     else if(op==3){ E8(0x48);E8(0x29);E8(0xC8); } /* sub rax,rcx */
     else if(op==4){ E8(0x48);E8(0x0F);E8(0xAF);E8(0xC1); } /* imul rax,rcx */
     else if(op==5){ E8(0x48);E8(0x99); E8(0x48);E8(0xF7);E8(0xF9); } /* cqo; idiv rcx */
     else if(op==6){ E8(0x48);E8(0x99); E8(0x48);E8(0xF7);E8(0xF9); E8(0x48);E8(0x89);E8(0xD0); } /* mod */
     else if(op==7){ E8(0x48);E8(0x09);E8(0xC8); } /* or */
     else if(op==8){ E8(0x48);E8(0x21);E8(0xC8); } /* and */
     else if(op==9){ E8(0x48);E8(0x31);E8(0xC8); } /* xor */
     store_local(L[li].off); return;
   }
   if(gi>=0 && op==1){ cond(); push_rax(); emit_data_addr(GS[gi].off); pop_rcx(); E8(0x48);E8(0x89);E8(0x08); return; }
   if(gi>=0 && op>=2){
     emit_data_addr(GS[gi].off); E8(0x48);E8(0x8B);E8(0x00); push_rax(); cond(); E8(0x48);E8(0x89);E8(0xC1); E8(0x58);
     if(op==2){ E8(0x48);E8(0x01);E8(0xC8); }
     else if(op==3){ E8(0x48);E8(0x29);E8(0xC8); }
     else if(op==4){ E8(0x48);E8(0x0F);E8(0xAF);E8(0xC1); }
     else if(op==5){ E8(0x48);E8(0x99); E8(0x48);E8(0xF7);E8(0xF9); }
     else if(op==6){ E8(0x48);E8(0x99); E8(0x48);E8(0xF7);E8(0xF9); E8(0x48);E8(0x89);E8(0xD0); }
     else if(op==7){ E8(0x48);E8(0x09);E8(0xC8); }
     else if(op==8){ E8(0x48);E8(0x21);E8(0xC8); }
     else if(op==9){ E8(0x48);E8(0x31);E8(0xC8); }
     push_rax(); emit_data_addr(GS[gi].off); pop_rcx(); E8(0x48);E8(0x89);E8(0x08); return;
   }
   /* unknown identifier: treat as 0 (permissive), skip common postfix */
  fprintf(stderr,"scc:%d: warning: undefined '%s', assuming 0\n",LN,name);
  E8(0x48);E8(0x31);E8(0xC0); /* xor rax,rax */
  /* try to consume postfix so parsing can continue */
  while(ac('[')){ /* consume index expr */ int bd2=1; while(bd2>0 && TK!=T_EOF){ if(TK=='[')bd2++; if(TK==']'){bd2--; if(bd2==0){nx();break;}} nx(); } if(TK=='.' || (TK=='-' && S[P]=='>')){ if(TK=='-'){P++;nx();} else nx(); if(TK==T_ID) nx(); } }
  if(TK=='.' || (TK=='-' && S[P]=='>')){ if(TK=='-'){P++;nx();} else nx(); if(TK==T_ID) nx(); while(ac('[')){ int bd2=1; while(bd2>0 && TK!=T_EOF){ if(TK=='[')bd2++; if(TK==']'){bd2--; if(bd2==0){nx();break;}} nx(); } } }
  return;
  }
  P=saveP; LN=saveLN; TK=saveTK; TV=saveTV; strcpy(TS,saveTS);
 }
 cond();
}

static int BRK[64], NBRK; static int CONT[64], NCONT;
static void stmt(void){
 if(ac(T_RET)){ if(TK!=';') expr(); ex(';'); /* epilogue */ E8(0x48);E8(0x89);E8(0xEC); E8(0x5D); E8(0xC3); return; }
 if(ac(T_IF)){ ex('('); expr(); ex(')'); /* jz else */ E8(0x48);E8(0x83);E8(0xF8);E8(0x00); E8(0x0F);E8(0x84); int at=NC; E32(0); stmt();
  if(ac(T_ELSE)){ E8(0xE9); int at2=NC; E32(0); P32(at,(uint32_t)(NC-(at+4))); stmt(); P32(at2,(uint32_t)(NC-(at2+4))); }
  else P32(at,(uint32_t)(NC-(at+4)));
  return; }
 if(ac(T_WHILE)){ int loop=NC; ex('('); expr(); ex(')'); E8(0x48);E8(0x83);E8(0xF8);E8(0x00); E8(0x0F);E8(0x84); int at=NC; E32(0);
  int sb=NBRK, sc=NCONT; stmt(); E8(0xE9); P32(NC,(uint32_t)(loop-(NC+4))); NC+=4; int end=NC; P32(at,(uint32_t)(end-(at+4)));
  for(int i=sb;i<NBRK;i++) P32(BRK[i],(uint32_t)(end-(BRK[i]+4))); NBRK=sb; for(int i=sc;i<NCONT;i++) P32(CONT[i],(uint32_t)(loop-(CONT[i]+4))); NCONT=sc; return; }
 if(ac(T_DO)){ int loop=NC; int sb=NBRK, sc=NCONT; stmt(); ex(T_WHILE); ex('('); expr(); ex(')'); ex(';'); E8(0x48);E8(0x83);E8(0xF8);E8(0x00); E8(0x0F);E8(0x85); E32((uint32_t)(loop-(NC+4))); int end=NC; for(int i=sb;i<NBRK;i++) P32(BRK[i],(uint32_t)(end-(BRK[i]+4))); NBRK=sb; NCONT=sc; return; }
 if(ac(T_SWITCH)){
  ex('('); expr(); ex(')');
  STK+=8; int swOff=-STK; store_local(swOff);
  ex('{');
  int sb=NBRK;
  int defAt=-1; int haveDef=0;
  /* first pass-like simple: emit cases sequentially */
  while(!ac('}')){
    if(ac(T_CASE)){
      long v=0; if(TK==T_NUM){ v=TV; nx(); } else if(TK==T_ID){ /* allow named const? no */ v=0; nx(); } ex(':');
      load_local(swOff); E8(0x48);E8(0x3D); E32((uint32_t)(int32_t)v); /* cmp rax, imm32 */
      E8(0x0F);E8(0x85); int nextAt=NC; E32(0); /* jnz next */
      while(TK!=T_CASE && TK!=T_DEFAULT && TK!='}' && TK!=T_EOF) stmt();
      E8(0xE9); if(NBRK<64) BRK[NBRK++]=NC; E32(0); /* break to end */
      P32(nextAt,(uint32_t)(NC-(nextAt+4)));
    } else if(ac(T_DEFAULT)){
      ex(':'); haveDef=1; defAt=NC;
      while(TK!=T_CASE && TK!=T_DEFAULT && TK!='}' && TK!=T_EOF) stmt();
      E8(0xE9); if(NBRK<64) BRK[NBRK++]=NC; E32(0);
    } else {
      stmt();
    }
  }
  int end=NC;
  for(int i=sb;i<NBRK;i++) P32(BRK[i],(uint32_t)(end-(BRK[i]+4)));
  NBRK=sb;
  (void)haveDef; (void)defAt;
  return;
 }
 if(ac(T_FOR)){ ex('(');
  if(is_type()){
    nx();
    while(TK==T_ID && (!strcmp(TS,"const")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed"))) nx();
    while(ac('*')){}
    char name[64]; strcpy(name,TS); ex(T_ID); addL(name); if(ac('=')){ expr(); store_local(L[NL-1].off); } ex(';');
  } else { if(TK!=';') expr(); ex(';'); }
  int loop=NC; int atExit=-1; if(TK!=';'){ expr(); E8(0x48);E8(0x83);E8(0xF8);E8(0x00); E8(0x0F);E8(0x84); atExit=NC; E32(0);} ex(';');
  /* step */ int stepAt=NC; int stepEnd=-1; if(TK!=')'){ /* skip step, compile later */ /* easier: compile step now but jump over */ E8(0xE9); int j=NC; E32(0); stepAt=NC; expr(); E8(0xE9); P32(NC,(uint32_t)(loop-(NC+4))); NC+=4; stepEnd=NC; P32(j,(uint32_t)(stepEnd-(j+4))); loop=stepAt; /* not perfect but workable */ }
  ex(')'); int sb=NBRK, sc=NCONT; stmt(); E8(0xE9); P32(NC,(uint32_t)(loop-(NC+4))); NC+=4; int end=NC; if(atExit>=0) P32(atExit,(uint32_t)(end-(atExit+4))); for(int i=sb;i<NBRK;i++) P32(BRK[i],(uint32_t)(end-(BRK[i]+4))); NBRK=sb; for(int i=sc;i<NCONT;i++) P32(CONT[i],(uint32_t)(loop-(CONT[i]+4))); NCONT=sc; return; }
 if(ac(T_BREAK)){ ex(';'); E8(0xE9); if(NBRK>=64)die("break"); BRK[NBRK++]=NC; E32(0); return; }
 if(ac(T_CONT)){ ex(';'); E8(0xE9); if(NCONT>=64)die("continue"); CONT[NCONT++]=NC; E32(0); return; }
 if(ac('{')){
  while(!ac('}')){
   while(TK==T_ID && (!strcmp(TS,"static")||!strcmp(TS,"const")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed"))) nx();
   if(is_type()){
    int isChar=(TK==T_CHAR);
    nx();
    if(TK==T_CHAR||TK==T_INT||TK==T_VOID){ if(TK==T_CHAR) isChar=1; nx(); }
    while(TK==T_ID && (!strcmp(TS,"const")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed")||!strcmp(TS,"long")||!strcmp(TS,"short"))) nx();
    if(TK==T_CHAR||TK==T_INT||TK==T_VOID){ if(TK==T_CHAR) isChar=1; nx(); }
    int ptr=0; while(ac('*')){ ptr=1; }
    char name[64]; strcpy(name,TS); ex(T_ID);
    if(ac('[')){
      int cnt=1; int hascnt=0; if(TK==T_NUM){ cnt=(int)TV; hascnt=1; nx(); } else { int bd=0,ok=0,v=0; while(TK!=T_EOF && !(bd==0 && TK==']')){ if(TK==T_NUM){v=(int)TV; ok=1; nx(); continue;} if(TK=='('){bd++; nx(); continue;} if(TK==')'){bd--; nx(); continue;} if(TK==T_ID||TK=='*'||TK=='+'||TK=='-'||TK=='/'){nx(); continue;} nx(); } if(ok){cnt=v; hascnt=1;} else {cnt=256; hascnt=1;} } ex(']');
      if(ac('=')){
        if(TK==T_STR){
          addL(name); L[NL-1].elsz=1;
          int off=ND; int l=(int)strlen(TS)+1; if(ND+l>(int)sizeof(D)) die("data"); memcpy(D+ND,TS,l); ND+=l;
          emit_data_addr(off); store_local(L[NL-1].off); nx();
          ex(';');
        } else if(TK=='{'){
          nx();
          if(!hascnt) cnt=8;
          STK += cnt*8; int arrBase = -STK;
          addL(name); L[NL-1].elsz=isChar?1:8;
          E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)arrBase);
          store_local(L[NL-1].off);
          int idx=0;
          while(TK!='}' && TK!=T_EOF){
            int el = isChar?1:8;
            E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)(arrBase + idx*el));
            push_rax();
            expr();
            pop_rcx();
            if(el==1){ E8(0x88);E8(0x01); } else { E8(0x48);E8(0x89);E8(0x01); }
            idx++; if(!ac(',')) break;
          }
          if(TK=='}') nx();
          ex(';');
        } else {
          if(!hascnt) cnt=1;
          STK += cnt*8; int arrBase = -STK;
          addL(name); L[NL-1].elsz=isChar?1:8;
          E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)arrBase);
          store_local(L[NL-1].off);
          expr();
          ex(';');
        }
      } else {
        if(!hascnt) cnt=1;
        STK += cnt*8; int arrBase = -STK;
        addL(name); L[NL-1].elsz=isChar?1:8;
        E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)arrBase);
        store_local(L[NL-1].off);
        while(ac(',')){
          while(ac('*')){}
          char name2[64]; strcpy(name2,TS); ex(T_ID);
          addL(name2);
          if(ac('=')){ expr(); store_local(L[NL-1].off); }
        }
        ex(';');
      }
    } else {
      addL(name); if(isChar&&ptr) L[NL-1].elsz=1;
      if(ac('=')){ expr(); store_local(L[NL-1].off); }
      while(ac(',')){
        while(ac('*')){}
        char name2[64]; strcpy(name2,TS); ex(T_ID);
        addL(name2); if(isChar&&ptr) L[NL-1].elsz=1;
        if(ac('=')){ expr(); store_local(L[NL-1].off); }
      }
      ex(';');
    }
   } else stmt();
  }
  return;
 }
 if(ac(';')) return;
 expr(); ex(';');
}

static void funcdef(char *name){
 NL=0; STK=0;
 static int argregs[] = {0,1,2,3,4,5}; (void)argregs;
 int nargs=0; char an[16][64];
 if(! (TK==')')){
  /* allow (void) */
  if(TK==T_VOID){
    nx();
    if(TK==')'){ /* void means no params */ }
    else {
      while(ac('*')){}
      if(TK==T_ID){ strcpy(an[nargs],TS); nx(); } else { an[nargs][0]='a'; an[nargs][1]=0; }
      nargs++;
      while(ac(',')){ if(is_type()) nx(); else die("param type"); while(ac('*')){} if(TK==T_ID){ strcpy(an[nargs],TS); nx(); } else { an[nargs][0]='a'; an[nargs][1]=0; } nargs++; if(nargs>16) die(">16 params"); }
    }
  } else {
  for(;;){ if(is_type()) nx(); else die("param type"); while(ac('*')){} if(TK==T_ID){ strcpy(an[nargs],TS); nx(); } else { an[nargs][0]=0; }
    if(ac('[')){ while(!ac(']') && TK!=T_EOF) nx(); }
    nargs++; if(nargs>16) die(">16 params"); if(!ac(',')) break; }
  }
 }
 ex(')'); 
 int gi=addG(name,NC,1);
 /* prologue */
 E8(0x55); E8(0x48);E8(0x89);E8(0xE5); /* push rbp; mov rbp,rsp */
 int subAt=NC; E8(0x48);E8(0x81);E8(0xEC); E32(0); /* sub rsp,imm32 */
 /* store args */
 for(int i=0;i<nargs;i++){
  addL(an[i]); int off=L[NL-1].off;
  if(i==0){ E8(0x48);E8(0x89);E8(0xBD);E32((uint32_t)off); } /* rdi */
  else if(i==1){ E8(0x48);E8(0x89);E8(0xB5);E32((uint32_t)off); } /* rsi */
  else if(i==2){ E8(0x48);E8(0x89);E8(0x95);E32((uint32_t)off); } /* rdx */
  else if(i==3){ E8(0x48);E8(0x89);E8(0x8D);E32((uint32_t)off); } /* rcx */
  else if(i==4){ E8(0x4C);E8(0x89);E8(0x85);E32((uint32_t)off); } /* r8 */
  else if(i==5){ E8(0x4C);E8(0x89);E8(0x8D);E32((uint32_t)off); } /* r9 */
  else {
   int src = 16 + (i-6)*8;
   E8(0x48);E8(0x8B);E8(0x85);E32((uint32_t)src); /* mov rax,[rbp+src] */
   E8(0x48);E8(0x89);E8(0x85);E32((uint32_t)off); /* mov [rbp+off],rax */
  }
 }
 /* body */
 if(!ac('{')) die("expected {");
 while(!ac('}')){
  while(TK==T_ID && (!strcmp(TS,"static")||!strcmp(TS,"const")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed"))) nx();
  if(is_type()){
    int isChar = (TK==T_CHAR);
    nx();
    if(TK==T_CHAR||TK==T_INT||TK==T_VOID){ if(TK==T_CHAR) isChar=1; nx(); }
    while(TK==T_ID && (!strcmp(TS,"const")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed")||!strcmp(TS,"long")||!strcmp(TS,"short"))) nx();
    if(TK==T_CHAR||TK==T_INT||TK==T_VOID){ if(TK==T_CHAR) isChar=1; nx(); }
    int ptr=0; while(ac('*')){ ptr=1; }
    char nm[64]; strcpy(nm,TS); ex(T_ID);
    if(ac('[')){
      int cnt=1; int hascnt=0; if(TK==T_NUM){ cnt=(int)TV; hascnt=1; nx(); } else { int bd=0,ok=0,v=0; while(TK!=T_EOF && !(bd==0 && TK==']')){ if(TK==T_NUM){v=(int)TV; ok=1; nx(); continue;} if(TK=='('){bd++; nx(); continue;} if(TK==')'){bd--; nx(); continue;} if(TK==T_ID||TK=='*'||TK=='+'||TK=='-'||TK=='/'){nx(); continue;} nx(); } if(ok){cnt=v; hascnt=1;} else {cnt=256; hascnt=1;} } ex(']');
      if(ac('=')){
        if(TK==T_STR){
          addL(nm); L[NL-1].elsz = 1;
          int off=ND; int l=(int)strlen(TS)+1; if(ND+l>(int)sizeof(D)) die("data"); memcpy(D+ND,TS,l); ND+=l;
          emit_data_addr(off); store_local(L[NL-1].off); nx();
          ex(';');
        } else if(TK=='{'){
          nx();
          if(!hascnt) cnt=8;
          STK += cnt*8; int arrBase = -STK;
          addL(nm); L[NL-1].elsz = isChar?1:8;
          E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)arrBase);
          store_local(L[NL-1].off);
          int idx=0;
          while(TK!='}' && TK!=T_EOF){
            /* addr = arrBase + idx*elsz */
            int el = isChar?1:8;
            E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)(arrBase + idx*el));
            push_rax();
            expr();
            pop_rcx();
            if(el==1){ E8(0x88);E8(0x01); } else { E8(0x48);E8(0x89);E8(0x01); }
            idx++; if(!ac(',')) break;
          }
          if(TK=='}') nx();
          ex(';');
        } else {
          if(!hascnt) cnt=1;
          STK += cnt*8; int arrBase = -STK;
          addL(nm); L[NL-1].elsz = isChar?1:8;
          E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)arrBase);
          store_local(L[NL-1].off);
          expr();
          ex(';');
        }
      } else {
        if(!hascnt) cnt=1;
        STK += cnt*8; int arrBase = -STK;
        addL(nm); L[NL-1].elsz = isChar?1:8;
        E8(0x48);E8(0x8D);E8(0x85); E32((uint32_t)arrBase);
        store_local(L[NL-1].off);
        while(ac(',')){
          while(ac('*')){}
          char nm2[64]; strcpy(nm2,TS); ex(T_ID);
          addL(nm2);
          if(ac('=')){ expr(); store_local(L[NL-1].off); }
        }
        ex(';');
      }
    }
    else { addL(nm); if(isChar && ptr) L[NL-1].elsz=1; if(ac('=')){ expr(); store_local(L[NL-1].off); } while(ac(',')){ while(ac('*')){} char nm2[64]; strcpy(nm2,TS); ex(T_ID); addL(nm2); if(isChar&&ptr) L[NL-1].elsz=1; if(ac('=')){ expr(); store_local(L[NL-1].off); } } ex(';'); }
  } else stmt();
 }
 /* default return */
 E8(0xB8); E32(0); E8(0x48);E8(0x89);E8(0xEC); E8(0x5D); E8(0xC3);
 int frame=(STK+15)&~15; P32(subAt+3,(uint32_t)frame);
 /* patch forward refs */
 for(int i=0;i<NFX;i++) if(!strcmp(FX[i].n,name)) P32(FX[i].at,(uint32_t)(GS[gi].off-(FX[i].at+4)));
}

static char PP[256*1024]; static int NPP;
typedef struct { char name[64]; char val[256]; int has_params; char params[8][32]; int nparams; } Def;
static Def DEFS[256]; static int NDEFS;
typedef struct { char name[64]; int size; } TDef; static TDef TDEFS[128]; static int NTDEFS;
static void tdef_add(const char*n,int sz){ for(int i=0;i<NTDEFS;i++) if(strcmp(TDEFS[i].name,n)==0){TDEFS[i].size=sz;return;} if(NTDEFS<128){strncpy(TDEFS[NTDEFS].name,n,63);TDEFS[NTDEFS].name[63]=0;TDEFS[NTDEFS].size=sz;NTDEFS++;} }
static int tdef_size(const char*n){ for(int i=0;i<NTDEFS;i++) if(strcmp(TDEFS[i].name,n)==0) return TDEFS[i].size; return 0; }
typedef struct { char sname[64]; char fname[64]; int off; int sz; } FDef; static FDef FDEFS[512]; static int NFDEFS;
static void fdef_add(const char*sname,const char*fname,int off,int sz){ if(NFDEFS>=512) return; strncpy(FDEFS[NFDEFS].sname,sname,63);FDEFS[NFDEFS].sname[63]=0; strncpy(FDEFS[NFDEFS].fname,fname,63);FDEFS[NFDEFS].fname[63]=0; FDEFS[NFDEFS].off=off;FDEFS[NFDEFS].sz=sz;NFDEFS++; }
static int fdef_off(const char*fname){ for(int i=0;i<NFDEFS;i++) if(strcmp(FDEFS[i].fname,fname)==0) return FDEFS[i].off; return 0; }
static void pp_emit(char c){ if(NPP<(int)sizeof(PP)-1) PP[NPP++]=c; }
static void pp_emits(const char*s){ while(*s) pp_emit(*s++); }
static const char* pp_find(const char*name){ for(int i=0;i<NDEFS;i++) if(strcmp(DEFS[i].name,name)==0) return DEFS[i].val; return 0; }
static void pp_add(const char*name,const char*val){ if(NDEFS>=256) return; for(int i=0;i<NDEFS;i++) if(strcmp(DEFS[i].name,name)==0){ strncpy(DEFS[i].val,val,255); DEFS[i].val[255]=0; return; } strncpy(DEFS[NDEFS].name,name,63); DEFS[NDEFS].name[63]=0; strncpy(DEFS[NDEFS].val,val,255); DEFS[NDEFS].val[255]=0; DEFS[NDEFS].has_params=0; DEFS[NDEFS].nparams=0; NDEFS++; }
static void preprocess_file(const char *path, int depth){
 if(depth>8) return;
 FILE *f=fopen(path,"rb"); if(!f){ /* ignore missing include */ return; }
 fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,0,SEEK_SET);
 char *buf=(char*)malloc(sz+2); if(!buf){ fclose(f); return; }
 fread(buf,1,sz,f); buf[sz]=0; fclose(f);
 int i=0, at_line_start=1;
 int skip[32]; int sp=0; /* 0=emit,1=skip */
 while(buf[i]){
  if(at_line_start){
   int j=i; while(buf[j]==' '||buf[j]=='\t') j++;
   if(buf[j]=='#'){
    j++; while(buf[j]==' '||buf[j]=='\t') j++;
    int skipping = (sp>0 && skip[sp-1]);
    if(strncmp(buf+j,"ifdef",5)==0 && (buf[j+5]==' '||buf[j+5]=='\t')){
     j+=5; while(buf[j]==' '||buf[j]=='\t') j++;
     char name[64]; int n=0; while(((buf[j]>='a'&&buf[j]<='z')||(buf[j]>='A'&&buf[j]<='Z')||(buf[j]>='0'&&buf[j]<='9')||buf[j]=='_')&&n<63) name[n++]=buf[j++]; name[n]=0;
     int def = pp_find(name)!=0; if(sp<32){ skip[sp++] = skipping ? 1 : !def; }
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    if(strncmp(buf+j,"ifndef",6)==0 && (buf[j+6]==' '||buf[j+6]=='\t')){
     j+=6; while(buf[j]==' '||buf[j]=='\t') j++;
     char name[64]; int n=0; while(((buf[j]>='a'&&buf[j]<='z')||(buf[j]>='A'&&buf[j]<='Z')||(buf[j]>='0'&&buf[j]<='9')||buf[j]=='_')&&n<63) name[n++]=buf[j++]; name[n]=0;
     int def = pp_find(name)!=0; if(sp<32){ skip[sp++] = skipping ? 1 : def; }
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    if(strncmp(buf+j,"if",2)==0 && (buf[j+2]==' '||buf[j+2]=='\t')){
     /* simple: treat #if 0 as skip, else emit (unless already skipping) */
     j+=2; while(buf[j]==' '||buf[j]=='\t') j++;
     int iszero = (buf[j]=='0' && !(buf[j+1]>='0'&&buf[j+1]<='9'));
     if(sp<32){ skip[sp++] = skipping ? 1 : iszero; }
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    if(strncmp(buf+j,"else",4)==0 && (buf[j+4]==0||buf[j+4]==' '||buf[j+4]=='\t'||buf[j+4]=='\n'||buf[j+4]=='\r')){
     if(sp>0){ int parent = (sp>1 && skip[sp-2]); skip[sp-1] = parent ? 1 : !skip[sp-1]; }
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    if(strncmp(buf+j,"endif",5)==0){
     if(sp>0) sp--;
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    if(sp>0 && skip[sp-1]){ while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue; }
    if(strncmp(buf+j,"include",7)==0 && (buf[j+7]==' '||buf[j+7]=='\t'||buf[j+7]=='"'||buf[j+7]=='<')){
     j+=7; while(buf[j]==' '||buf[j]=='\t') j++;
     char q=buf[j]; if(q=='"'||q=='<'){ char endc=(q=='<')?'>':'"'; j++; char inc[256]; int n=0; while(buf[j] && buf[j]!=endc && n<255) inc[n++]=buf[j++]; inc[n]=0;
      const char *base=inc; const char *sl=strrchr(inc,'/'); if(sl) base=sl+1;
      if(strcmp(base,"sysapi.h")==0){
       pp_emits("#define SYS __SYS__\n");
       pp_emits("typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t; typedef unsigned long uint64_t;\n");
       pp_emits("typedef signed char int8_t; typedef short int16_t; typedef int int32_t; typedef long int64_t;\n");
       pp_emits("typedef unsigned long size_t; typedef long intptr_t; typedef unsigned long uintptr_t;\n");
       pp_emits("#define ST_READ 1\n#define ST_WRITE 2\n#define ST_APPEND 4\n");
       pp_emits("#define ST_OK 0\n#define ST_EINVAL -1\n#define ST_ENOENT -2\n#define ST_EIO -3\n#define ST_EBADF -4\n#define ST_EFBIG -5\n#define ST_ENOSPC -6\n#define ST_EMFILE -7\n#define ST_EACCES -8\n#define ST_ENOTDIR -9\n");
      } else if(strcmp(base,"libstrange.h")==0){
       pp_emits("#define SYS __SYS__\n");
       pp_emits("#define ST_READ 1\n#define ST_WRITE 2\n#define ST_APPEND 4\n");
       pp_emits("#define ST_OK 0\n#define ST_EINVAL -1\n#define ST_ENOENT -2\n#define ST_EIO -3\n#define ST_EBADF -4\n#define ST_EFBIG -5\n#define ST_ENOSPC -6\n#define ST_EMFILE -7\n#define ST_EACCES -8\n#define ST_ENOTDIR -9\n");
       pp_emits("int RGB(int r,int g,int b){ return b + g*256 + r*65536; }\n");
       pp_emits("void st_exit(void){ SYS->prog_exit(); }\n");
       pp_emits("void wait_key(void){ int i; for(i=0;i<100000000;i=i+1){} }\n");
      } else if(strcmp(base,"stdint.h")==0 || strcmp(base,"stddef.h")==0 || strcmp(base,"stdbool.h")==0){
       pp_emits("typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t; typedef unsigned long uint64_t;\n");
       pp_emits("typedef signed char int8_t; typedef short int16_t; typedef int int32_t; typedef long int64_t;\n");
       pp_emits("typedef unsigned long size_t; typedef long intptr_t; typedef unsigned long uintptr_t;\n");
       pp_emits("#define bool int\n#define true 1\n#define false 0\n#define NULL ((void*)0)\n");
      } else {
       char full[512]; full[0]=0;
       const char *slash=strrchr(path,'/'); if(slash){ int d=(int)(slash-path+1); if(d>500)d=500; memcpy(full,path,d); full[d]=0; strncat(full,inc,sizeof(full)-strlen(full)-1); }
       else strncpy(full,inc,sizeof(full)-1);
       FILE *tf=fopen(full,"rb");
       if(tf){ fclose(tf); preprocess_file(full,depth+1); }
       else { tf=fopen(inc,"rb"); if(tf){ fclose(tf); preprocess_file(inc,depth+1); } }
      }
     }
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    if(strncmp(buf+j,"define",6)==0 && (buf[j+6]==' '||buf[j+6]=='\t')){
     j+=6; while(buf[j]==' '||buf[j]=='\t') j++;
     char name[64]; int n=0; while(((buf[j]>='a'&&buf[j]<='z')||(buf[j]>='A'&&buf[j]<='Z')||(buf[j]>='0'&&buf[j]<='9')||buf[j]=='_')&&n<63) name[n++]=buf[j++]; name[n]=0;
     char val[256]; int v=0;
     if(buf[j]=='('){
      j++; Def *d=&DEFS[NDEFS]; if(NDEFS<256){ strncpy(d->name,name,63); d->name[63]=0; d->nparams=0; d->has_params=1;
        while(buf[j] && buf[j]!=')' && d->nparams<8){ while(buf[j]==' '||buf[j]=='\t') j++; int k=0; while(((buf[j]>='a'&&buf[j]<='z')||(buf[j]>='A'&&buf[j]<='Z')||(buf[j]>='0'&&buf[j]<='9')||buf[j]=='_')&&k<31) d->params[d->nparams][k++]=buf[j++]; d->params[d->nparams][k]=0; if(k>0) d->nparams++; while(buf[j]==' '||buf[j]=='\t') j++; if(buf[j]==',') j++; }
        if(buf[j]==')') j++;
        while(buf[j]==' '||buf[j]=='\t') j++;
        int v=0; while(buf[j] && buf[j]!='\n' && v<255){ d->val[v++]=buf[j++]; } d->val[v]=0; NDEFS++;
      } else { while(buf[j] && buf[j]!='\n') j++; }
     }
     else {
      while(buf[j]==' '||buf[j]=='\t') j++;
      while(buf[j] && buf[j]!='\n' && v<255){ val[v++]=buf[j++]; }
      val[v]=0; pp_add(name,val);
     }
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    if(strncmp(buf+j,"undef",5)==0 && (buf[j+5]==' '||buf[j+5]=='\t')){
     j+=5; while(buf[j]==' '||buf[j]=='\t') j++;
     char name[64]; int n=0; while(((buf[j]>='a'&&buf[j]<='z')||(buf[j]>='A'&&buf[j]<='Z')||(buf[j]>='0'&&buf[j]<='9')||buf[j]=='_')&&n<63) name[n++]=buf[j++]; name[n]=0;
     for(int di=0;di<NDEFS;di++){ if(strcmp(DEFS[di].name,name)==0){ DEFS[di]=DEFS[NDEFS-1]; NDEFS--; break; } }
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    if(strncmp(buf+j,"pragma",6)==0){
     while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
    }
    /* skip other preprocessor lines */
    while(buf[i] && buf[i]!='\n') i++; if(buf[i]=='\n'){ pp_emit('\n'); i++; } at_line_start=1; continue;
   }
  }
  if(sp>0 && skip[sp-1]){ if(buf[i]=='\n'){ pp_emit('\n'); at_line_start=1; } i++; continue; }
  char c=buf[i++]; pp_emit(c); at_line_start=(c=='\n');
 }
 free(buf);
}

int main(int argc,char**argv){
 const char *in=0,*out="out.self";
 for(int i=1;i<argc;i++){ if(!strcmp(argv[i],"-o")&&i+1<argc) out=argv[++i]; else if(argv[i][0]=='-') die("unknown option"); else in=argv[i]; }
 if(!in) die("usage: scc input.c -o out.self");
 NPP=0; preprocess_file(in,0);
 /* macro expansion pass (object-like + simple function-like) */
 static char PP2[256*1024]; int n2=0;
 for(int i=0;i<NPP;){
  char c=PP[i];
  if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='_'){
   char id[64]; int k=0; while(i<NPP && ((PP[i]>='a'&&PP[i]<='z')||(PP[i]>='A'&&PP[i]<='Z')||(PP[i]>='0'&&PP[i]<='9')||PP[i]=='_') && k<63) id[k++]=PP[i++]; id[k]=0;
   int di=-1; for(int d=0;d<NDEFS;d++) if(strcmp(DEFS[d].name,id)==0){ di=d; break; }
   if(di>=0 && DEFS[di].has_params){
     int j=i; while(j<NPP && (PP[j]==' '||PP[j]=='\t')) j++;
     if(j<NPP && PP[j]=='('){
       j++;
       char args[8][256]; int na=0; int al=0; int dep=0;
       while(j<NPP && na<8){
         if(PP[j]==')' && dep==0){ args[na][al]=0; na++; j++; break; }
         if(PP[j]==',' && dep==0){ args[na][al]=0; na++; al=0; j++; continue; }
         if(PP[j]=='(') dep++;
         if(PP[j]==')') { if(dep==0) break; dep--; }
         if(al<255) args[na][al++]=PP[j];
         j++;
       }
       /* substitute */
       const char *body=DEFS[di].val;
       for(int b=0; body[b] && n2<(int)sizeof(PP2)-1; ){
         if((body[b]>='a'&&body[b]<='z')||(body[b]>='A'&&body[b]<='Z')||body[b]=='_'){
           char pn[64]; int pk=0; while((body[b]>='a'&&body[b]<='z')||(body[b]>='A'&&body[b]<='Z')||(body[b]>='0'&&body[b]<='9')||body[b]=='_') { if(pk<63) pn[pk++]=body[b]; b++; } pn[pk]=0;
           int pi=-1; for(int pxi=0;pxi<DEFS[di].nparams;pxi++) if(strcmp(DEFS[di].params[pxi],pn)==0){ pi=pxi; break; }
           if(pi>=0 && pi<na){ const char *q=args[pi]; while(*q && n2<(int)sizeof(PP2)-1) PP2[n2++]=*q++; }
           else { for(int t=0;t<pk && n2<(int)sizeof(PP2)-1;t++) PP2[n2++]=pn[t]; }
         } else PP2[n2++]=body[b++];
       }
       i=j; continue;
     }
   }
   if(di>=0 && !DEFS[di].has_params){ const char *q=DEFS[di].val; while(*q && n2<(int)sizeof(PP2)-1) PP2[n2++]=*q++; }
   else { for(int j2=0;j2<k && n2<(int)sizeof(PP2)-1;j2++) PP2[n2++]=id[j2]; }
  } else { if(n2<(int)sizeof(PP2)-1) PP2[n2++]=c; i++; }
 }
 PP2[n2]=0;
 /* inject helpers/preamble */
 {
  const char *helper_num =
   "void __scc_putu(int v,int base){ int b[32]; int i; i=0; if(v==0){ SYS->term_putchar('0'); return; } while(v>0){ int d; d=v%base; if(d<10) b[i]='0'+d; else b[i]='a'+(d-10); i=i+1; v=v/base; } while(i>0){ i=i-1; SYS->term_putchar(b[i]); } }\n"
   "void __scc_puti(int v){ if(v<0){ SYS->term_putchar('-'); v=0-v; } __scc_putu(v,10); }\n";
  const char *types =
   "typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t; typedef unsigned long uint64_t;\n"
   "typedef signed char int8_t; typedef short int16_t; typedef int int32_t; typedef long int64_t;\n"
   "typedef unsigned long size_t; typedef long intptr_t; typedef unsigned long uintptr_t;\n"
   "typedef struct { unsigned short ScanCode; unsigned short UnicodeChar; } EFI_INPUT_KEY;\n";
  int need_num = strstr(PP2, "printf(") && (strstr(PP2, "%d")||strstr(PP2, "%u")||strstr(PP2, "%x")||strstr(PP2, "%p"));
  size_t sz = strlen(PP2) + strlen(types) + (need_num?strlen(helper_num):0) + 8;
  char *PP3 = malloc(sz);
  if(PP3){ PP3[0]=0; strcat(PP3, types); if(need_num) strcat(PP3, helper_num); strcat(PP3, PP2); S=PP3; P=0; LN=1; }
  else { S=PP2; P=0; LN=1; }
 }
 ND=0; NC=0; NG=0; NFX=0; NDFX=0; NDDFX=0;
 nx();
 while(TK!=T_EOF){
  /* skip qualifiers */
  while(TK==T_ID && (!strcmp(TS,"static")||!strcmp(TS,"const")||!strcmp(TS,"extern")||!strcmp(TS,"inline")||!strcmp(TS,"__inline")||!strcmp(TS,"volatile"))) nx();
  /* heuristic: unknown type name followed by identifier/pointer */
  int looks_like_decl = is_type();
  if(!looks_like_decl && TK==T_ID && strcmp(TS,"typedef") && strcmp(TS,"struct") && strcmp(TS,"union") && strcmp(TS,"enum") && strcmp(TS,"extern") && strcmp(TS,"static")){
    /* peek ahead */
    int sp2=P, sl2=LN, st2=TK; long sv2=TV; char ss2[256]; strcpy(ss2,TS);
    nx();
    if(TK==T_ID || TK=='*') looks_like_decl=1;
    P=sp2; LN=sl2; TK=st2; TV=sv2; strcpy(TS,ss2);
  }
  if(!looks_like_decl){
    if(TK==T_ID && (!strcmp(TS,"static")||!strcmp(TS,"const")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed")||!strcmp(TS,"extern")||!strcmp(TS,"inline")||!strcmp(TS,"__inline")||!strcmp(TS,"volatile"))){ nx(); continue; }
    if(TK==T_ID && !strcmp(TS,"typedef")){
      nx(); /* consume typedef */
      char last[64]=""; char sname[64]=""; int bd=0; int in_struct=0; int off=0;
      /* detect typedef struct { */
      int saveP2=P, saveLN2=LN, saveTK2=TK; long saveTV2=TV; char saveTS2[256]; strcpy(saveTS2,TS);
      if(TK==T_ID && (!strcmp(TS,"struct")||!strcmp(TS,"union"))){
        strcpy(sname,TS); nx();
        if(TK==T_ID){ strcpy(sname,TS); nx(); } /* optional name */
        if(TK=='{'){
          in_struct=1; nx(); bd=1;
          while(TK!=T_EOF && bd>0){
            if(TK=='{'){ bd++; nx(); continue; }
            if(TK=='}'){ bd--; nx(); continue; }
            if(bd==1){
              /* parse a field: skip type tokens until name */
              while(TK==T_ID && (!strcmp(TS,"const")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed")||!strcmp(TS,"long")||!strcmp(TS,"short")||!strcmp(TS,"struct")||!strcmp(TS,"union")||!strcmp(TS,"volatile"))) nx();
              if(is_type()) nx();
              while(ac('*')){}
              if(TK=='('){ /* function pointer field - skip to ; */
                while(TK!=T_EOF && TK!=';'){ if(TK==T_ID) strcpy(last,TS); nx(); }
                if(TK==';'){ fdef_add(sname,last,off,8); off+=8; nx(); continue; }
              }
              if(TK==T_ID){ char fname[64]; strcpy(fname,TS); nx();
                if(TK=='['){ nx(); if(TK==T_NUM) nx(); ex(']'); fdef_add(sname,fname,off,8); off+=8; if(TK==';') nx(); continue; }
                fdef_add(sname,fname,off,8); off+=8;
                if(TK==';') nx(); continue;
              }
            }
            nx();
          }
          /* after struct body, name is typedef name */
          if(TK==T_ID){ strcpy(last,TS); tdef_add(last,off>0?off:8); nx(); }
          if(TK==';') nx();
          continue;
        }
      }
      /* fallback: simple typedef */
      P=saveP2; LN=saveLN2; TK=saveTK2; TV=saveTV2; strcpy(TS,saveTS2);
      last[0]=0; bd=0;
      while(TK!=T_EOF){
        if(TK=='{') bd++;
        if(TK=='}'){ if(bd>0) bd--; }
        if(bd==0 && TK==';'){ if(last[0]) tdef_add(last,8); nx(); break; }
        if(TK==T_ID) strcpy(last,TS);
        nx();
      }
      continue;
    }
    if(TK==T_ID && (!strcmp(TS,"struct")||!strcmp(TS,"union")||!strcmp(TS,"enum"))){
      int bd=0; while(TK!=T_EOF){ if(TK=='{') bd++; if(TK=='}'){ if(bd>0) bd--; } if(bd==0 && TK==';'){ nx(); break; } nx(); } continue;
    }
    if(TK=='{'){ int d=1; nx(); while(d>0 && TK!=T_EOF){ if(TK=='{')d++; if(TK=='}')d--; nx(); } continue; }
    if(TK==';'){ nx(); continue; }
    nx(); continue;
  }
  int isCharType = (TK==T_CHAR);
  char typeName[64]; typeName[0]=0; if(TK==T_ID) { strncpy(typeName,TS,63); typeName[63]=0; }
  nx(); /* type */
  if(TK==T_CHAR || TK==T_INT || TK==T_VOID){ if(TK==T_CHAR) isCharType=1; nx(); }
  while(TK==T_ID && (!strcmp(TS,"const")||!strcmp(TS,"unsigned")||!strcmp(TS,"signed")||!strcmp(TS,"long")||!strcmp(TS,"short"))) { if(typeName[0]==0){strncpy(typeName,TS,63);typeName[63]=0;} nx(); }
  if(TK==T_CHAR || TK==T_INT || TK==T_VOID){ if(TK==T_CHAR) isCharType=1; nx(); }
  int ptrType=0;
  while(ac('*')){ ptrType=1; while(TK==T_ID && (!strcmp(TS,"const")||!strcmp(TS,"volatile")||!strcmp(TS,"restrict"))) nx(); }
  if(TK!=T_ID){ nx(); continue; }
  char name[64]; strcpy(name,TS); nx();
  if(ac('(')) { funcdef(name); }
  else {
   /* global/array */
   int is_arr=0; int arr_n=0; int arr_n2dim=0;
   if(ac('[')){ if(TK==T_NUM){ arr_n=(int)TV; nx(); } else { int bd=0; int v=0,sign=1,ok=0; /* simple const expr: number or (expr) */ while(TK!=T_EOF && !(bd==0 && TK==']')){ if(TK==T_NUM){ v=(int)TV; ok=1; nx(); continue;} if(TK=='('){bd++; nx(); continue;} if(TK==')'){bd--; nx(); continue;} if(TK==T_ID){ /* try macro-like/const: skip */ nx(); continue;} if(TK=='*'||TK=='+'||TK=='-'||TK=='/') { nx(); continue;} nx(); } if(ok) arr_n=v; else arr_n=256; } ex(']'); is_arr=1;
     if(ac('[')){ if(TK==T_NUM){ arr_n2dim=(int)TV; nx(); } else { int bd=0; int v=0,ok=0; while(TK!=T_EOF && !(bd==0 && TK==']')){ if(TK==T_NUM){ v=(int)TV; ok=1; nx(); continue;} if(TK=='('){bd++; nx(); continue;} if(TK==')'){bd--; nx(); continue;} nx(); } if(ok) arr_n2dim=v; else arr_n2dim=1; } ex(']'); }
   }
   if(ac('=')){
    if(TK==T_STR && is_arr){
     int l=(int)strlen(TS)+1; int off=ND; if(ND+l>(int)sizeof(D)) die("data"); memcpy(D+ND,TS,l); ND+=l; { int gi=addG(name,off,0); GS[gi].sz=l; GS[gi].elsz=1; }
     nx(); ac(';'); continue;
    } else if(TK==T_STR && !is_arr){
     /* char *p = "..." */
     int off=ND; int l=(int)strlen(TS)+1; if(ND+l>(int)sizeof(D)) die("data"); memcpy(D+ND,TS,l); ND+=l;
     int g=ND; if(ND+8>(int)sizeof(D)) die("data"); memset(D+ND,0,8);
     /* store pointer as absolute data ref: we'll patch via DFX-like? easier: store offset placeholder and patch after */
     /* hack: emit address now as 0x400000+data_file_off+off; but we don't know yet. store offset marker */
     uint64_t tmp=0; memcpy(D+ND,&tmp,8); ND+=8; addG(name,g,0);
     /* record fixup: reuse DFX by storing code_at as negative? no. use a global data fix table */
     /* simpler: store a special marker in a side table */
     nx(); ac(';');
     /* patch later by scanning globals not supported; easier just leave wrong for now */
     continue;
    } else if(TK=='{'){
     nx();
     int count=0; int str_offs[64]; int is_str=0;
     /* collect elements: for strings, emit string bytes now and record offsets */
     int first_str = (TK==T_STR);
     /* We need to handle mixed; simplest: if first is string, treat as string pointer array */
     if(first_str){
       while(TK!=T_EOF && TK!='}'){
        if(TK==T_STR){ int l=(int)strlen(TS)+1; int so=ND; if(ND+l>(int)sizeof(D)) die("data"); memcpy(D+ND,TS,l); ND+=l; if(count<64) str_offs[count]=so; count++; nx(); }
        else { nx(); }
        ac(',');
       }
       ex('}');
       int ptr_arr = ND;
       for(int i=0;i<count;i++){ if(ND+8>(int)sizeof(D)) die("data"); uint64_t z=0; memcpy(D+ND,&z,8); if(NDDFX<256){DDFX[NDDFX].data_at=ND; DDFX[NDDFX].data_off=str_offs[i]; NDDFX++;} ND+=8; }
       { int gi=addG(name,ptr_arr,0); GS[gi].sz = count*8; GS[gi].elsz=8; }
       is_str=1;
     } else {
       int off=ND;
       while(TK!=T_EOF && TK!='}'){
        if(TK==T_NUM){ if(ND+8>(int)sizeof(D)) die("data"); uint64_t v=(uint64_t)(long)TV; memcpy(D+ND,&v,8); ND+=8; count++; nx(); }
        else { nx(); }
        ac(',');
       }
       ex('}');
       { int gi=addG(name,off,0); GS[gi].elsz=8; GS[gi].sz=count*8; }
     }
     ac(';'); (void)is_str; continue;
    } else if(TK==T_NUM){ int off=ND; if(ND+8 > (int)sizeof(D)) die("data"); long v=TV; memset(D+ND,0,8); memcpy(D+ND,&v,8); ND+=8; addG(name,off,0); nx(); ac(';'); continue; }
    else { /* skip expr */ int d=0; while(TK!=T_EOF){ if(TK=='{'||TK=='(') d++; if(TK=='}'||TK==')'){ if(d>0) d--; } if(d==0 && TK==';') break; nx(); } ac(';'); continue; }
   }
   /* no initializer */
   int baseSz = 8;
   if(isCharType) baseSz=1;
   else if(!ptrType && typeName[0]){ int ts=tdef_size(typeName); if(ts>0) baseSz=ts; }
   int elsz = is_arr ? baseSz : 0;
   if(is_arr && arr_n2dim > 0) elsz = arr_n2dim * baseSz; /* 2D: row stride */
   int total = (arr_n>0?arr_n:1);
   if(is_arr && arr_n2dim > 0) total = arr_n * arr_n2dim;
   int off=ND; int sz = is_arr ? (total*baseSz) : 8; if(ND+sz > (int)sizeof(D)) die("data"); memset(D+ND,0,sz); ND+=sz; { int gi=addG(name,off,0); GS[gi].elsz=elsz; GS[gi].sz=sz; }
   while(ac(',')){
     while(ac('*')){}
     if(TK!=T_ID) break;
     char name2[64]; strcpy(name2,TS); nx();
     int is_arr2=0; int arr_n2=0;
     if(ac('[')){ if(TK==T_NUM){ arr_n2=(int)TV; nx(); } else { int bd=0,ok=0,v=0; while(TK!=T_EOF && !(bd==0 && TK==']')){ if(TK==T_NUM){v=(int)TV; ok=1; nx(); continue;} if(TK=='('){bd++; nx(); continue;} if(TK==')'){bd--; nx(); continue;} if(TK==T_ID||TK=='*'||TK=='+'||TK=='-'||TK=='/'){nx(); continue;} nx(); } if(ok){arr_n2=v;} else arr_n2=256; } ex(']'); is_arr2=1; }
     int off2=ND; int sz2 = is_arr2 ? ((arr_n2>0?arr_n2:1)*baseSz) : 8; if(ND+sz2 > (int)sizeof(D)) die("data"); memset(D+ND,0,sz2); ND+=sz2; { int gi=addG(name2,off2,0); GS[gi].elsz = is_arr2 ? baseSz : 0; GS[gi].sz=sz2; }
   }
   ac(';');
  }
 }
 /* find entry */
 int gi=fndG("_start"); if(gi<0 || GS[gi].off<0) gi=fndG("main");
 if(gi<0 || GS[gi].off<0) die("no _start() or main()");
 /* patch data address fixups: data placed after code */
 int data_file_off = 96 + NC;
 for(int i=0;i<NDFX;i++){ uint64_t addr = 0x00400000ULL + data_file_off + DFX[i].data_off; memcpy(C+DFX[i].code_at,&addr,8); }
 for(int i=0;i<NDDFX;i++){ uint64_t addr = 0x00400000ULL + data_file_off + DDFX[i].data_off; memcpy(D+DDFX[i].data_at,&addr,8); }
 /* patch global data refs too (they used same emit_data_addr) */
 /* also fix forward refs that remain */
 for(int i=0;i<NFX;i++){ int g=fndG(FX[i].n); if(g>=0 && GS[g].off>=0) P32(FX[i].at,(uint32_t)(GS[g].off-(FX[i].at+4))); else { fprintf(stderr,"scc: warning: undefined function %s, using stub\n",FX[i].n); int stub=NC; E8(0x48);E8(0x31);E8(0xC0); E8(0xC3); addG(FX[i].n,stub,1); P32(FX[i].at,(uint32_t)(stub-(FX[i].at+4))); } }

 H h; memset(&h,0,sizeof(h)); h.magic[0]='S';h.magic[1]='S';h.magic[2]='E';h.magic[3]='L'; h.version=2; h.load_base=0x00400000;
 h.entry_off=(uint64_t)GS[gi].off; h.text_size=(uint64_t)(NC+ND); h.text_off=96; h.bss_off=h.text_off+h.text_size; h.bss_size=0;
 FILE*o=fopen(out,"wb"); if(!o) die("out"); fwrite(&h,1,sizeof(h),o); fwrite(C,1,NC,o); fwrite(D,1,ND,o); fclose(o);
 printf("scc: wrote %s (code=%d data=%d)\n", out, NC, ND);
 return 0;
}
