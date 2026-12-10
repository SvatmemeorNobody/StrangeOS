/* mysti_html.h -- a small HTML parser for the Mysti browser.
 *
 * Scope, stated rather than implied:
 *
 *   IN:   the block and inline set a person actually writes. h1-h6, p, div, br,
 *         hr, b/i/em/strong, a, ul/ol/li, pre, blockquote, table/tr/td, img,
 *         title, and attributes class, id, href, src, alt, width, height.
 *         Entities: &amp; &lt; &gt; &quot; &nbsp; &#NN;
 *         Self-closing tags and implicit closes (li, td, p).
 *
 *   OUT:  script is DROPPED, not rendered. head is traversed for title only.
 *         No nesting depth limit beyond the element pool. No forms.
 *
 *   CSS:  a deliberate subset, and the subset is stated rather than implied:
 *
 *           selectors   tag, .class, *
 *           properties  color, background-color
 *           values      #rgb, #rrggbb, and sixteen named colours
 *
 *         No ids, no descendant or sibling combinators, no specificity beyond
 *         "class beats tag", no media queries, no inheritance of anything but
 *         colour, no layout, no fonts, no lengths. Every one of those is a real
 *         feature and none of them is implemented; a page that uses one gets the
 *         tag default rather than a wrong answer.
 *
 * The parser is a tokenizer plus a small open-element stack, not a tree builder.
 * A tree is the right shape for a real browser and the wrong shape for something
 * this size: the render pass needs "what is on this line", which a flat list of
 * elements with a depth marker answers directly.
 */

#ifndef MYSTI_HTML_H
#define MYSTI_HTML_H

 

 
#define MH_PATH_MAX 64
#ifndef ED_PATH_MAX
#define ED_PATH_MAX MH_PATH_MAX
#endif

#define MH_ELEM_MAX  4096

 
typedef unsigned int MHColor;

typedef struct {
    int   tag;            /* 0 = text, else a tag id                       */
    int   depth;           
    char  text[160];       
     
    char  href[ED_PATH_MAX];
    char  src[ED_PATH_MAX];
    char  alt[48];
    int   cls;             
     
    MHColor fg;            
    MHColor bg;            
     
    int   bold;           /* font-weight: bold          */
    int   italic;         /* font-style: italic         */
    int   underline;      /* text-decoration: underline */
    int   align;          /* 0 left, 1 centre, 2 right  */
    int   size;           /* font-size, 1 = base        */
     
    int   width;          /* px, 0 = as wide as the text */
    int   height;         /* px, 0 = as tall as the text */
    int   bw;             /* border width px, 0 = no border */
    MHColor bc;           /* border colour                */
    int   radius;         /* corner radius px, 0 = square */
    int   bstyle;          
     
    int   pad;            /* padding, packed               */
    int   mar;            /* margin, packed                */
    int   display;         
    int   xform;           
    int   lsp;            /* letter-spacing, px            */
    int   lh;             /* line-height x100: 150 = 1.5   */
    int   close;           
    int   svg;             
     
    int   sh_dx, sh_dy, sh_blur;
    MHColor sh_col;
    int   sh_inset;
     
    int   tsh_dx, tsh_dy, tsh_blur;
    MHColor tsh_col;
     
    int   grad;
     
    int   inp;             
    int   frm;             
     
    int   cell_x;
    int   cell_w;

    /* modern layout */
    int   pos;      /* 0 static,1 relative,2 absolute,3 fixed,4 sticky */
    int   justify;  /* 0 start,1 center,2 end,3 space-between,4 space-around */
    int   aitems;   /* 0 stretch/start,1 center,2 end */
    int   flexdir;  /* 0 row,1 column */
    int   gap;
    int   top_px;
    int   left_px;
    int   right_px;
    int   bottom_px;

    /* more modern layout (0.35) */
    int   maxw;           /* max-width px, 0 = none */
    int   minh;           /* min-height px, 0 = none */
    int   minw;           /* min-width px, 0 = none */
    int   grow;           /* flex-grow (0..100) */
    int   shrink;         /* flex-shrink */
    int   basis;          /* flex-basis px, 0 = auto */
    int   grid_cols;      /* grid-template-columns count (repeat N or auto) */
    int   rowgap;         /* row-gap px */
    int   colgap;         /* column-gap px */
    int   opacity;        /* 0..100, 100 = opaque */
    int   boxsizing;      /* 0 content-box, 1 border-box */
} MhEl;

/* ---- the input table ----
 *
 * One record per <input>, in document order. The element that owns it holds
 * the index; the record holds what the control needs to be drawn and to be
 * submitted. */
#define MH_INPUT_MAX 64
typedef struct {
    char type[12];        /* text, password, submit, hidden, image, checkbox */
    char name[48];
    char value[64];
    char placeholder[48];
    int  size;             
    /* Which form this control belongs to, or -1 for none.
     *
     * A submit has to know where to submit TO, and the form is an ANCESTOR of
     * the control -- so the parser has to remember which form is open. The
     * element list is flat and has no parent pointers, so the relationship is
     * recorded here, where the control is, while the parser still knows. */
    int  form;
} MhInput;
extern MhInput g_mh_inputs[MH_INPUT_MAX];
extern int     g_mh_input_n;

/* ---- the form table ----
 *
 * One record per <form>. The action is what a submit navigates to, and the
 * method decides whether the values go in the query string (GET) or in a
 * request body (POST). Only GET is implemented, and a POST form says so
 * rather than silently doing the wrong thing. */
#define MH_FORM_MAX 16
typedef struct {
    char action[96];
    char method[8];
} MhForm;
extern MhForm g_mh_forms[MH_FORM_MAX];
extern int    g_mh_form_n;

 
void mh_forms_clear(void);

 
typedef struct {
    int  kind;             /* 0 = linear, 1 = radial */
    int  ang;               
    int  cx, cy;            
    int  r;                 
    int  n;
    MHColor col[8];
    int  pos[8];           /* per-mille along the gradient */
} MhGrad;

#define MH_GRAD_MAX 32
extern MhGrad g_mh_grad[MH_GRAD_MAX];
extern int    g_mh_grad_n;

 
void mh_grad_clear(void);

 
#define MH_SVG_RECT     100
#define MH_SVG_CIRCLE   101
#define MH_SVG_ELLIPSE  102
#define MH_SVG_LINE     103
#define MH_SVG_POLYGON  104
#define MH_SVG_POLYLINE 105
#define MH_SVG_PATH     106
#define MH_SVG_TEXT     107
#define MH_SVG_G        108
#define MH_SVG_N        109

 
typedef struct {
    int   type;
    int   x, y, w, h;         /* rect */
    int   cx, cy, r;          /* circle */
    int   x1, y1, x2, y2;     /* line */
    int   rx, ry;             /* ellipse */
    int   fill, stroke;       /* colours, 0 = none */
    int   sw;                 /* stroke width */
    int   opacity;            /* 0..256 */
    int   fs;                 /* font size, for <text> */
    int   tx, ty;             /* translate, for <g> */
    char *text;                
} MhSvgShape;

typedef struct {
    int  w, h;                /* viewport, in user units */
    int  vbx, vby, vbw, vbh;  /* viewBox */
    MhSvgShape *sh;
    int  n, cap;
} MhSvgDoc;

/* Tag ids, dense and small. */
enum {
    MH_TEXT = 0,
    MH_H1, MH_H2, MH_H3, MH_H4, MH_H5, MH_H6,
    MH_P, MH_DIV, MH_BR, MH_HR,
    MH_B, MH_I, MH_EM, MH_STRONG, MH_A, MH_SPAN,
    MH_UL, MH_OL, MH_LI, MH_PRE, MH_CODE, MH_BLOCKQUOTE,
    MH_TABLE, MH_TR, MH_TD,
    MH_IMG, MH_TITLE, MH_SCRIPT, MH_STYLE,
     
    MH_SVG,
     
    MH_INPUT, MH_FORM, MH_CENTER, MH_LABEL, MH_SELECT, MH_OPTION, MH_BUTTON,
    MH_HTML, MH_BODY,
    MH_LINK,
    MH_TAG_N
};

 
static inline int mh_tag_default_size(int tag) {
    return (tag >= MH_H1 && tag <= MH_H6) ? 2 : 1;
}

 
 
const char *mh_tag_name(int tag);

void mh_set_restyle(int on);
int mh_parse(const char *html, MhEl *out, int max, char *title_out, int title_max);

 
int mh_script_count(void);
const char *mh_script_at(int i);
int mh_script_len_at(int i);
int mh_script_dropped(void);

#define MH_EXT_CSS_MAX 32
#define MH_EXT_JS_MAX  32
#define MH_EXT_URL_MAX 512
int mh_ext_css_count(void);
const char *mh_ext_css_url(int i);
int mh_ext_js_count(void);
const char *mh_ext_js_url(int i);

 
int mh_id_find(const char *name);

 
#define MH_SVG_MAX 16
extern MhSvgDoc g_mh_svg[MH_SVG_MAX];
int  mh_svg_count(void);
void mh_svg_clear(void);

#endif /* MYSTI_HTML_H */
