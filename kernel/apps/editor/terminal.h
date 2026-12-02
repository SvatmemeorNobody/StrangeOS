 

#ifndef EDITOR_TERMINAL_H
#define EDITOR_TERMINAL_H

#include "../app.h"

#define ED_TERM_LINES 160       
#define ED_TERM_COLS  200      /* characters per line                    */
#define ED_TERM_INPUT 128      /* the command line being typed           */
#define ED_TERM_HIST  32        

 
typedef struct {
    char lines[ED_TERM_LINES][ED_TERM_COLS];
    int  n;              /* how many lines are stored                   */
    int  top;             
    int  view;            
    int  focused;        /* the terminal owns the keyboard              */
    int  claimed;         

    char input[ED_TERM_INPUT];
    int  input_len;

    char hist[ED_TERM_HIST][ED_TERM_INPUT];
    int  hist_n;
    int  hist_pos;       /* -1 = not walking the history                */
    char draft[ED_TERM_INPUT];
    int  draft_len;
} EdTerm;

/* Prepare the panel. */
void ed_term_init(EdTerm *t);

 
void ed_term_push(EdTerm *t, const char *line);

 
int  ed_term_run(EdTerm *t, const char *cmd);

 
void ed_term_draw(EdTerm *t, int cx, int cy, int cw, int ch,
                  UINT32 bg, UINT32 fg, UINT32 dim, UINT32 accent);

 
int  ed_term_key(EdTerm *t, EFI_INPUT_KEY *key);

#endif /* EDITOR_TERMINAL_H */
