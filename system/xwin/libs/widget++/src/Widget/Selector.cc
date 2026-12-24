#include <Widget/Selector.h>
#include <string.h>

namespace Ewok {
namespace {
struct Span {
    const char *p,*end;
    unsigned size() const { return end-p; }
    bool equals(const char* s) const { return s && strlen(s)==size() && !memcmp(p,s,size()); }
    bool empty() const {return p==end;}
    void trim() {
        while(p<end && (unsigned char)*p<=32) ++p;
        while(end>p && (unsigned char)end[-1]<=32) --end;
    }
    Span word() {
        const char* a=p;
        while(p<end && ((*p>='a'&&*p<='z') || (*p>='A'&&*p<='Z') ||
              (*p>='0'&&*p<='9') || *p=='-' || *p=='_')) ++p;
        return {a,p};
    }
};
bool contains(const char* list,Span key) {
    if(!list || key.empty()) return false;
    while(*list) {
        while(*list && (unsigned char)*list<=32) list++;
        const char* begin=list;
        while((unsigned char)*list>32) list++;
        if((unsigned)(list-begin)==key.size() && !memcmp(begin,key.p,key.size())) return true;
    }
    return false;
}
bool nth(Span s, unsigned index,bool probe) {
    if(probe) index=1;
    if(!index || index>1000000) return false;
    s.trim();
    if(s.equals("even")) return probe || !(index&1);
    if(s.equals("odd")) return index&1;
    int a=0,b=0;
    for(int i=0;i<2;i++) {
        s.trim();
        bool neg=!s.empty() && *s.p=='-';
        if(!s.empty() && (neg || *s.p=='+')) ++s.p;
        else if(i) return false;
        s.trim();
        int n=0;
        const char* begin=s.p;
        while(!s.empty() && *s.p>='0' && *s.p<='9') {
            n=n*10+(*s.p++-'0');
            if(n>1000000) return false;
        }
        bool number=s.p>begin;
        if(!i && !s.empty() && *s.p=='n') {
            ++s.p;
            a=(neg?-1:1)*(number?n:1);
            s.trim();
            if(s.empty()) break;
        } else {
            if(!number || !s.empty()) return false;
            b=neg?-n:n;
            break;
        }
    }
    int diff=(int)index-b;
    if(probe) return true;
    return a ? diff%a==0 && diff/a>=0 : diff==0;
}
bool attribute(Span s,const StyleElement& e,bool probe) {
    s.trim();
    Span key=s.word();
    if(key.empty() || key.size()>=64) return false;
    const char* value=nullptr;
    if(probe) value="";
    else if(key.equals("class")) value=e.classes;
    else if(key.equals("id")) value=e.id;
    else if(key.equals("disabled") && (e.state&Style::Disabled)) value="true";
    else if(e.attribute) {
        char name[64]={};
        memcpy(name,key.p,key.size());
        value=e.attribute(&e,name);
    }
    if(!value) return false;
    s.trim();
    if(s.empty()) return true;
    char op=*s.p++;
    if(op!='=' && (s.empty() || *s.p++!='=')) return false;
    s.trim();
    if(s.empty()) return false;
    if(*s.p=='"' || *s.p==39) {
        if(s.size()<2 || *s.p!=s.end[-1]) return false;
        ++s.p; --s.end;
    }
    if(probe) return strchr("=~^$|*",op)!=nullptr;
    unsigned n=strlen(value),k=s.size();
    if(op=='=') return s.equals(value);
    if(!k || n<k) return false;
    if(op=='~') return contains(value,s);
    if(op=='^') return !memcmp(value,s.p,k);
    if(op=='$') return !memcmp(value+n-k,s.p,k);
    if(op=='|') return !memcmp(value,s.p,k) && (k==n || value[k]=='-');
    if(op=='*') for(unsigned i=0;i<=n-k;i++) if(!memcmp(value+i,s.p,k)) return true;
    return false;
}

// Bound recursion and combinator backtracking on caller-provided trees.
struct Matcher {
    int budget=2048;
    bool probe=false; // Validate syntax and measure specificity without testing predicates.
    static const char* close(Span s) {
        char marker=*s.p, quote=0;
        int depth=0;
        for(;s.p<s.end;s.p++) {
            char c=*s.p;
            if(quote) { if(c==quote) quote=0; continue; }
            if(c==39 || c=='"') quote=c;
            else if(c==marker) ++depth;
            else if(c==(marker=='('?')':']') && !--depth) return s.p;
        }
        return nullptr;
    }
    int compound(Span s,const StyleElement& e,int depth) {
        int score=0;
        if(s.empty()) return -1;
        if(*s.p=='*') ++s.p;
        else {
            Span type=s.word();
            if(!type.empty()) {
                if(!probe && !type.equals(e.type)) return -1;
                score++;
            }
        }
        while(!s.empty()) {
            char c=*s.p++;
            if(c=='[') {
                auto end=close({s.p-1,s.end});
                if(!end || !attribute({s.p,end},e,probe)) return -1;
                s.p=end+1;
                score+=1024;
                continue;
            }
            Span word=s.word();
            if(word.empty()) return -1;
            if(c=='#') {
                if(!probe && !word.equals(e.id)) return -1;
                score+=1048576;
                continue;
            }
            score+=1024;
            if(c=='.') {
                if(!probe && !contains(e.classes,word)) return -1;
                continue;
            }
            if(c!=':') return -1;
            if(!s.empty() && *s.p=='(') {
                auto end=close(s);
                if(!end) return -1;
                Span arg{s.p+1,end};
                s.p=end+1;
                if(word.equals("nth-child") || word.equals("nth-last-child")) {
                    unsigned i=word.equals("nth-child")?e.index:e.count+1-e.index;
                    if((!probe && !e.index) || !nth(arg,i,probe)) return -1;
                } else {
                    if(arg.empty()) return -1;
                    if(!word.equals("not") && !word.equals("is") && !word.equals("where")) return -1;
                    bool wasProbe=probe;
                    probe=true;
                    int weight=match(arg,e,depth+1);
                    probe=wasProbe;
                    if(weight<0) return -1;
                    if(!probe) {
                        bool hit=match(arg,e,depth+1)>=0;
                        if(hit==word.equals("not")) return -1;
                    }
                    score+=word.equals("where")?-1024:weight-1024;
                }
                continue;
            }
            if(word.equals("root")) { if(!probe && (e.parent)) return -1; continue; }
            if(word.equals("enabled")) { if(!probe && (e.state&Style::Disabled)) return -1; continue; }
            if(word.equals("first-child")) { if(!probe && (e.index!=1)) return -1; continue; }
            if(word.equals("last-child")) { if(!probe && (!e.index || e.index!=e.count)) return -1; continue; }
            if(word.equals("only-child")) { if(!probe && (e.index!=1 || e.count!=1)) return -1; continue; }
            unsigned bit=word.equals("hover")?Style::Hover:word.equals("active")?Style::Active:
                word.equals("focus")?Style::Focus:word.equals("disabled")?Style::Disabled:
                word.equals("checked")?Style::Checked:word.equals("dark")?Style::Dark:0;
            if(!bit || (!probe && !(e.state&bit))) return -1;
        }
        return score;
    }
    int match(Span s,const StyleElement& e,int depth=0) {
        if(--budget<0 || depth>=24) {budget=-1;return -1;}
        s.trim();
        const char *cut=nullptr,*start=s.p,*rhs=nullptr;
        char op=' ';
        while(s.p<s.end) {
            char c=*s.p;
            if(c=='(' || c=='[') {
                auto end=close(s);
                if(!end) return -1;
                s.p=end+1;
                continue;
            }
            if(c==',') {
                int a=match({start,s.p},e,depth+1);
                int b=match({s.p+1,s.end},e,depth+1);
                if(probe && (a<0 || b<0)) return -1;
                return a>b?a:b;
            }
            if((unsigned char)c<=32 || c=='>' || c=='+' || c=='~') {
                if(rhs==s.p) return -1;
                cut=s.p++;
                op=(unsigned char)c<=32?' ':c;
                s.trim();
                if(op==' ' && !s.empty() && (*s.p=='>'||*s.p=='+'||*s.p=='~')) {
                    op=*s.p++;
                    s.trim();
                }
                rhs=s.p;
            } else s.p++;
        }
        if(!cut) return compound({start,s.end},e,depth);
        Span left{start,cut};
        Span right{rhs,s.end};
        int score=compound(right,e,depth);
        if(score<0) return -1;
        if(probe) {
            int outer=match(left,e,depth+1);
            return outer<0?-1:score+outer;
        }
        bool sibling=op=='+' || op=='~';
        const StyleElement* item=sibling?e.previous:e.parent;
        while(item && budget>0) {
            int outer=match(left,*item,depth+1);
            if(outer>=0) return score+outer;
            if(op=='>'||op=='+') break;
            item=sibling?item->previous:item->parent;
        }
        return -1;
    }
    int score(const char* selector,const StyleElement& e) {
        if(!selector || strlen(selector)>2048) return -1;
        Span input{selector,selector+strlen(selector)};
        probe=true;
        if(match(input,e)<0) return -1;
        probe=false;
        int n=match(input,e);
        return budget>0?n:-1;
    }
};
}
bool StyleSheet::matches(const char* s,const StyleElement& e) { return Matcher{}.score(s,e)>=0; }

bool StyleSheet::collect(const StyleElement& e,char* out,unsigned capacity) const {
    if(!out || !capacity) return false;
    out[0]=0;
    if(count>128 || (count && !rules)) return false;
    struct Hit {int score;const char* text;};
    Hit hits[128];
    unsigned n=0,len=0;
    for(unsigned i=0;i<count;++i) {
        int score=Matcher{}.score(rules[i].selector,e);
        if(score<0) continue;
        unsigned j=n++;
        while(j && hits[j-1].score>score) { hits[j]=hits[j-1];--j; }
        hits[j]={score,rules[i].classes};
    }
    for(unsigned i=0;i<=n;i++) {
        const char* p=i<n?hits[i].text:e.classes;
        if(!p || !*p) continue;
        unsigned size=strlen(p);
        if(size+(len!=0)>=capacity-len) {out[0]=0;return false;}
        if(len) out[len++]=' ';
        memcpy(out+len,p,size+1);
        len+=size;
    }
    return true;
}
Style StyleSheet::resolve(const StyleElement& e,int width,const StyleTheme* theme) const {
    char text[4096];
    return Style::resolve(collect(e,text,sizeof text)?text:e.classes,e.state,width,theme);
}
}
