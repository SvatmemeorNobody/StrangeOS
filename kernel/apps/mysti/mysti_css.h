 

#ifndef MYSTI_CSS_H
#define MYSTI_CSS_H

#include "mysti_html.h"

 
#define CSS_MAX_RULES 2048
 
#define CSS_SEL_MAX  64

typedef struct {
    char   sel[CSS_SEL_MAX];     
     
    char   name[48];
    MHColor v;                  /* for colour-valued properties         */
    int    iv;                   
     
    char   s[128];
} CssRule;

 
MHColor css_colour(const char *v, int n);

int  css_parse(const char *css, int len);   /* rules added; returns the count */
void css_clear(void);
void css_dump_rules(void);
int  css_rules(void);
const CssRule *css_rule(int i);

 
MHColor css_lookup(int tag, const char *cls, const char *prop);

 
int css_lookup_int(int tag, const char *cls, const char *prop, int dflt);

 
const char *css_lookup_str(int tag, const char *cls, const char *prop);

#endif /* MYSTI_CSS_H */