#pragma once

// foot VT backend for EwokOS. Ported from vt.c, csi.c, terminal.c and
// foot.ini at 48bd13b4146401faef625d9bb19e3c2a70270210.
// Copyright (c) 2019 Daniel Eklöf. MIT license in LICENSE.
#include "../../libs/widget++/include/Widget/TerminalGrid.h"

namespace Ewok {
class FootGrid final : public TerminalGrid {
    // Upstream uses the GCC case-range extension to express byte classes.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#ifdef __clang__
#pragma clang diagnostic ignored "-Wgnu-case-range"
#endif
#include "vt.inc"
#pragma GCC diagnostic pop

    bool graphics[4]{}, stops[MaxCols]{};
    int charset=0, single_shift=-1;
    bool application_keypad=false, origin=false, insert_mode=false;

    void reset_modes() {
        charset=0;
        single_shift=-1;
        memset(graphics,0,sizeof(graphics));
        for(int i=0;i<MaxCols;i++)stops[i]=(i%8)==0;
        application_keypad=origin=insert_mode=false;
    }

    // The port does not route control strings to clipboard, external
    // commands, title, or bitmap handlers. Consume them without buffering.
    static void action_osc_start(FootGrid *,uint8_t) {}
    static void action_osc_end(FootGrid *,uint8_t) {}
    static void action_osc_put(FootGrid *,uint8_t) {}
    static void action_hook(FootGrid *,uint8_t) {}
    static void action_put(FootGrid *,uint8_t) {}
    static void action_unhook(FootGrid *,uint8_t) {}

    void tab(int n,bool forward) {
        Screen &s=*active;
        s.desired=0;
        int edge=forward?s.cols-1:0;
        while(s.x!=edge) {
            s.x+=forward?1:-1;
            if(stops[s.x] && !--n)break;
        }
    }

    static void action_execute(FootGrid *term,uint8_t c) {
        Screen &s=*term->active;
        if(c>=8 && c<=13)s.desired=0;
        switch(c) {
        case '\b':
            // Match the PTY editor when backing over a pending wrap.
            if(s.pending)s.pending=false;
            else if(s.x)--s.x;
            else if(term->wrap && s.y>s.top && s.wrapped[s.index(s.y-1)]) {
                --s.y;
                s.x=s.cols-1;
            }
            break;
        case '\t': term->tab(1,true); break;
        case '\n': case '\v': case '\f':
            if(term->crOnLF)s.x=0; // This PTY may send LF without CR.
            term->newline();
            break;
        case '\r': s.x=0; s.pending=false; break;
        case 14: term->charset=1; break;
        case 15: term->charset=0; break;
        }
    }

    void print_character(uint32_t wc) {
        int set=single_shift<0?charset:single_shift;
        single_shift=-1;
        if(graphics[set] && wc>=0x60 && wc<=0x7e) {
            // DEC Special Graphics, from foot's term_print().
            static const char32_t vt100_0[] = {
                U'◆', U'▒', U'␉', U'␌', U'␍', U'␊', U'°', U'±',
                U'␤', U'␋', U'┘', U'┐', U'┌', U'└', U'┼', U'⎺',
                U'⎻', U'─', U'⎼', U'⎽', U'├', U'┤', U'┴', U'┬',
                U'│', U'≤', U'≥', U'π', U'≠', U'£', U'·',
            };
            wc=vt100_0[wc-0x60];
        }
        const int width=terminal_cell_width(wc);
        if(width>0) {
            vt.last_printed=wc;
            if(insert_mode) {
                if(active->pending || (wrap && width==2 && active->x==cols()-1)) {
                    Screen &s=*active;
                    s.wrapped[s.index(s.y)]=true;
                    s.x=0;
                    newline();
                }
                priv=false; count=1; args[0]=width;
                command('@');
            }
        }
        put(wc);
    }

    static void action_print(FootGrid *term,uint8_t c) {
        term->print_character(c);
    }

    static void action_esc_dispatch(FootGrid *term,uint8_t final) {
        if(term->vt.overflow)return;
        Screen &s=*term->active;
        switch(term->vt.intermediates) {
        case 0:
            switch(final) {
            case '7': term->save(); break;
            case '8': term->restore(); break;
            case 'c': term->alternate(false); term->clear(); break;
            case 'n': term->charset=2; break;
            case 'o': term->charset=3; break;
            case 'D': term->newline(); break;
            case 'E': s.x=0; term->newline(); break;
            case 'H': term->stops[s.x]=true; break;
            case 'M': term->newline(true); break;
            case 'N': term->single_shift=2; break;
            case 'O': term->single_shift=3; break;
            case '=': term->application_keypad=true; break;
            case '>': term->application_keypad=false; break;
            }
            break;
        case '(': case ')': case '*': case '+':
            if(final=='0' || final=='B')
                term->graphics[term->vt.intermediates-'(']=final=='0';
            break;
        case '#':
            if(final=='8') { // DECALN
                s.top=s.x=s.y=s.desired=0;
                s.bottom=s.rows-1;
                s.pending=false;
                for(int y=0;y<s.rows;y++) {
                    s.forgetRight(y);
                    for(int x=0;x<s.cols;x++)s.line(y)[x]={'E',0,{}};
                }
            }
            break;
        }
    }

    static uint32_t indexed(unsigned index) {
        static const uint32_t regular_bright[]={
            0x242424,0xf62b5a,0x47b413,0xe3c401,0x24acd4,0xf2affd,0x13c299,0xe6e6e6,
            0x616161,0xff4d51,0x35d450,0xe9e836,0x5dc5f8,0xfeabf2,0x24dfc4,0xffffff};
        return index<16?0x1000000u|regular_bright[index]:palette(index>255?255:index);
    }

    // Adapted from csi_sgr(). Map unsupported underline shapes to a
    // single underline and consume SGR 58 so its RGB values are not modes.
    void csi_sgr() {
        const vt_param *v=vt.params.v;
        size_t size=vt.params.idx;
        if(!size)pen={};
        for(size_t i=0;i<size;i++) {
            unsigned param=v[i].value;
            const auto &sub=v[i].sub;
            switch(param) {
            case 0: pen={}; break;
            case 1: pen.flags|=Bold; break;
            case 4:
                if(sub.idx && !sub.value[0])pen.flags&=~Underline;
                else pen.flags|=Underline;
                break;
            case 7: pen.flags|=Inverse; break;
            case 21: pen.flags|=Underline; break;
            case 22: pen.flags&=~Bold; break;
            case 24: pen.flags&=~Underline; break;
            case 27: pen.flags&=~Inverse; break;
            case 38: case 48: case 58: {
                uint32_t color;
                if(sub.idx>=2 && sub.value[0]==5)color=indexed(sub.value[1]);
                else if(sub.idx>=4 && sub.value[0]==2) {
                    // Accept 38:2:space:r:g:b and the variant without space.
                    const unsigned *p=sub.value+(sub.idx>=5?2:1);
                    color=rgb(p[0],p[1],p[2]);
                } else if(!sub.idx && size-i-1>=2 && v[i+1].value==5) {
                    color=indexed(v[i+2].value);
                    i+=2;
                } else if(!sub.idx && size-i-1>=4 && v[i+1].value==2) {
                    color=rgb(v[i+2].value,v[i+3].value,v[i+4].value);
                    i+=4;
                } else break;
                if(param==38)pen.fg=color;
                else if(param==48)pen.bg=color;
                break;
            }
            case 39: pen.fg=0; break;
            case 49: pen.bg=0; break;
            default:
                if(param>=30 && param<=37)pen.fg=indexed(param-30);
                else if(param>=40 && param<=47)pen.bg=indexed(param-40);
                else if(param>=90 && param<=97)pen.fg=indexed(param-90+8);
                else if(param>=100 && param<=107)pen.bg=indexed(param-100+8);
                break;
            }
        }
    }

    static void action_csi_dispatch(FootGrid *term,uint8_t final) {
        term->dispatch(final);
    }

    void dispatch(uint8_t final) {
        if(vt.overflow || (vt.intermediates && vt.intermediates!='?'))return;
        priv=vt.intermediates=='?';
        count=vt.params.idx?vt.params.idx:1;
        args[0]=0;
        for(int i=0;i<vt.params.idx;i++)args[i]=vt.params.v[i].value;
        if(priv) {
            if(final!='h' && final!='l')return;
            const bool enabled=final=='h';
            for(int i=0;i<count;i++) {
                if(args[i]==6) {
                    origin=enabled;
                    active->x=active->desired=0;
                    active->pending=false;
                    active->y=origin?active->top:0;
                } else if(args[i]==66)application_keypad=enabled;
                else if(args[i]==1048) { if(enabled)save(); else restore(); }
            }
            command(final);
            return;
        }
        Screen &s=*active;
        int n=args[0]?args[0]:1;
        switch(final) {
        case 'm': csi_sgr(); return;
        case 'b': // REP, limited to one screen per command.
            if(vt.last_printed)
                for(int i=limit(n,1,rows()*cols());i;i--)print_character(vt.last_printed);
            return;
        case 'I': case 'Z': tab(n,final=='I'); return;
        case 'g':
            if(args[0]==0)stops[s.x]=false;
            else if(args[0]==3)memset(stops,0,sizeof(stops));
            return;
        case 'h': case 'l':
            if(args[0]==4)insert_mode=final=='h';
            break;
        case 'd': case 'H': case 'f':
            if(origin)args[0]=limit(s.top+n,s.top+1,s.bottom+1);
            break;
        }
        // Existing backend cursor movement, edit, erase and scroll primitives.
        command(final);
        if(origin)s.y=limit(s.y,s.top,s.bottom);
    }

public:
    FootGrid() { reset_modes(); }
    void clear() {
        TerminalGrid::clear();
        vt={};
        reset_modes();
    }
    bool keypad() const { return application_keypad; }
    void feed(const void *bytes,size_t len) {
        if(!rows() || !len)return;
        deselect();
        vt_from_slave(this,static_cast<const uint8_t *>(bytes),len);
    }
};
}
