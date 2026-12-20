#pragma once

namespace SearchText {
inline bool continuation(char c) { return (c & 0xc0) == 0x80; }

inline size_t previous(const string& text, size_t end) {
    if(end) --end;
    while(end && continuation(text[end])) --end;
    return end;
}

// Limit by approximate display cells. Never cut into a UTF-8 character.
inline string fit(const string& s, int cells, bool tail) {
    size_t start = 0, end = s.size();
    while(start < end) {
        if(tail) end = previous(s,end);
        cells -= (unsigned char)s[tail ? end : start] < 128 ? 1 : 2;
        if(cells < 0) {
            if(!tail) return s.substr(0,start)+"...";
            ++end;
            while(end<s.size() && continuation(s[end])) ++end;
            return "..."+s.substr(end);
        }
        if(!tail) {
            ++start;
            while(start < end && continuation(s[start])) ++start;
        }
    }
    return s;
}

class Pinyin {
    string spelling;
    const char* choices = "";
    int offset = 0;
    struct Word {string text, latin;};
    vector<Word> words;
    string phrases[5];
    int phraseCount = 0;
    struct Syllable {const char* key; const char* chars;};
    static const Syllable* dictionary() {
        static const Syllable table[] = {
#include "Pinyin.inc"
            {NULL,NULL}
        };
        return table;
    }
    static unsigned han(const char* p) {
        const unsigned char* s = (const unsigned char*)p;
        if(s[0]<0xe4 || s[0]>0xe9 || !continuation(s[1]) || !continuation(s[2])) return 0;
        unsigned code=((s[0]&15)<<12)|((s[1]&63)<<6)|(s[2]&63);
        return code>=0x4e00 ? code : 0;
    }
    static const char* romanize(unsigned code) {
        static const char* keys[0xa000-0x4e00]={};
        static bool ready=false;
        if(!ready) {
            for(auto e=dictionary();e->key;++e)
                for(const char* c=e->chars;*c;c+=3)
                    if(unsigned id=han(c)) keys[id-0x4e00]=e->key;
            ready=true;
        }
        return keys[code-0x4e00];
    }

    void lookup() {
        choices = "";
        offset = phraseCount = 0;
        if(spelling.empty()) return;
        for(auto e=dictionary();e->key;++e)
            if(spelling == e->key) {
                choices = e->chars;
                return;
            }
        // Multi-syllable candidates come from contiguous runs in indexed
        // filenames or localized application names. Only split on Han edges.
        for(const Word& word:words) {
            if(!strstr(word.latin.c_str(),spelling.c_str())) continue;
            const char* s=word.text.c_str();
            for(size_t i=0; i<word.text.size(); i+=3) {
                size_t n=0;
                for(size_t j=i; j<word.text.size(); j+=3) {
                    const char* key=romanize(han(s+j));
                    size_t len=strlen(key);
                    if(strncmp(spelling.c_str()+n,key,len)) break;
                    n+=len;
                    if(n==spelling.size()) {
                        string found=word.text.substr(i,j+3-i);
                        int k=0;
                        while(k<phraseCount && phrases[k]!=found) ++k;
                        if(k==phraseCount) phrases[phraseCount++]=found;
                        if(phraseCount==5) return;
                        break;
                    }
                }
            }
        }
    }
public:
    void index(const string& name) {
        const char* s=name.c_str();
        for(size_t i=0;i<name.size();) {
            Word word;
            while(unsigned code=han(s+i)) {
                const char* key=romanize(code);
                if(!key) break;
                word.text.append(s+i,3);
                word.latin+=key;
                i+=3;
            }
            if(word.text.size()>=6) words.push_back(word);
            if(i<name.size()) ++i;
        }
    }
    void clearIndex() { words.clear(); }
    void refresh() {if(pending() && !*choices) lookup();}
    bool enabled = false;
    bool pending() const { return !spelling.empty(); }
    void reset() { spelling = ""; choices = ""; offset = phraseCount = 0; }

    // All single-syllable dictionary entries are BMP Han (three
    // UTF-8 bytes). Digits select candidates, minus/equal move between pages.
    bool handle(int key, string& query) {
        if(key == KEY_TAB) {
            enabled = !enabled;
            reset();
            return true;
        }
        if(!enabled) return false;
        if(key < 128 && key > 0 && isalpha(key)) {
            if(spelling.size() < 24) spelling += (char)tolower(key);
            lookup();
            return true;
        }
        if(!pending()) return false;
        int length = strlen(choices);
        if(key == KEY_ESC) reset();
        else if(key == KEY_BACKSPACE || key == CONSOLE_LEFT) {
            spelling.erase(spelling.size()-1);
            lookup();
        }
        else if(key == '-' || key == KEY_LEFT) {
            if(offset >= 15) offset -= 15;
        }
        else if(key == '=' || key == KEY_RIGHT) {
            if(offset+15 < length) offset += 15;
        }
        else if(key == ' ' || key == KEY_ENTER || key == 10 || (key >= '1' && key <= '5')) {
            int i = offset + (key >= '1' && key <= '5' ? (key-'1')*3 : 0);
            if(i/3 < phraseCount && query.size()+phrases[i/3].size()<=128) {
                query += phrases[i/3];
                reset();
            }
            else if(i < length && query.size()+3 <= 128) {
                query.append(choices+i,3);
                reset();
            }
        }
        return true;
    }

    string prompt() const {
        string line = spelling + "    ";
        for(int i=0;i<phraseCount;++i) {
            line += (char)('1'+i);
            line += ' ';
            line += phrases[i];
            line += "   ";
        }
        for(int i = 0; i < 5 && choices[offset+3*i]; ++i) {
            line += (char)('1'+i);
            line += ' ';
            line.append(choices+offset+3*i,3);
            line += "    ";
        }
        if(offset || strlen(choices)>15) line += "   - / =";
        return line;
    }
};
}
