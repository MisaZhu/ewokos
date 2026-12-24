#pragma once
#include <string.h>
#include <stdio.h>
#include "app-registry.h"

enum { CLIP_BYTES=2048, CLIP_COUNT=8 };
typedef struct {
    char current[CLIP_BYTES],items[CLIP_COUNT][CLIP_BYTES];
    int count,paused;
} clip_store_t;
extern clip_store_t text_store;
void tools_secure(void);

static inline void clip_clear(clip_store_t *s) {
    int pause=s->paused;
    memset(s,0,sizeof(*s));
    s->paused=pause;
}

/* Only an explicit Copy from a known text producer may enter the MRU.
 * Opaque data offers, password prompts, IME and ordinary input never do.
 * Caller provides a validated, bounded string outside the store. */
static inline void clip_put(clip_store_t *s,const char *text,int app) {
    if(strlen(text)>=CLIP_BYTES) return;
    memset(s->current,0,sizeof(s->current));
    strcpy(s->current,text);
    if(!*text || s->paused || (app!=EW_APP_notes && app!=EW_APP_editor &&
        app!=EW_APP_terminal && app!=EW_APP_palette && app!=EW_APP_calc)) return;
    int i=0;
    while(i<s->count && strcmp(text,s->items[i])) i++;
    if(i==CLIP_COUNT) --i;
    else if(i==s->count) ++s->count;
    memmove(s->items+1,s->items,i*CLIP_BYTES);
    memcpy(s->items[0],s->current,CLIP_BYTES);
}

/* No script evaluation. Bound intermediate values and format to at most
 * six decimal places without relying on floating-point printf support. */
static inline int quick_solve(const char *p,char result[32]) {
    double sum=0,product=1;
    char op='*';
    for(;;) {
        int negative=*p=='-',digits=0;
        if(negative) p++;
        double n=0;
        while(*p>='0' && *p<='9') { n=n*10+(*p++-'0'); digits++; }
        if(*p=='.') {
            p++;
            double fraction=.1;
            while(*p>='0' && *p<='9') {
                n+=(*p++-'0')*fraction;
                fraction*=.1;
                digits++;
            }
        }
        if(!digits || n>999999999) return 0;
        if(negative) n=-n;
        if(op=='*') product*=n;
        else if(op=='/') {
            if(!n) return 0;
            product/=n;
        } else {
            sum+=product;
            product=op=='-' ? -n:n;
        }
        if(product>999999999 || product< -999999999) return 0;
        if(!*p) break;
        if(!strchr("+-*/",*p)) return 0;
        op=*p++;
    }
    double value=sum+product;
    if(value>999999999 || value< -999999999) return 0;
    double magnitude=value<0 ? -value:value;
    int whole=(int)magnitude;
    int decimals=(int)((magnitude-whole)*1000000+.5);
    if(decimals==1000000) { whole++; decimals=0; }
    snprintf(result,32,"%s%d.%06d",value<0 && (whole || decimals) ? "-":"",whole,decimals);
    int n=strlen(result);
    while(n && result[n-1]=='0') result[--n]=0;
    if(n && result[n-1]=='.') result[n-1]=0;
    return 1;
}
