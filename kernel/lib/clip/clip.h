 

#ifndef CLIP_H
#define CLIP_H

#define CLIP_MAX 8192

 
int  clip_set(const char *p, int n);

 
const char *clip_get(int *n);

int  clip_len(void);
void clip_clear(void);

#endif /* CLIP_H */
