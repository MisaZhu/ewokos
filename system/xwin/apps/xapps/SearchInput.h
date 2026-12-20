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
    void lookup() {
        static const struct {const char* key; const char* chars;} table[] = {
#include "Pinyin.inc"
        };
        choices = "";
        offset = 0;
        for(auto& e:table)
            if(spelling == e.key) {
                choices = e.chars;
                break;
            }
    }
public:
    bool enabled = false;
    bool pending() const { return !spelling.empty(); }
    void reset() { spelling = ""; choices = ""; offset = 0; }

    // One syllable at a time. All dictionary entries are BMP Han (three
    // UTF-8 bytes). Digits select candidates, minus/equal move between pages.
    bool handle(int key, string& query) {
        if(key == KEY_TAB) {
            enabled = !enabled;
            reset();
            return true;
        }
        if(!enabled) return false;
        if(key < 128 && key > 0 && isalpha(key)) {
            if(spelling.size() < 6) spelling += (char)tolower(key);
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
            if(i < length && query.size()+3 <= 128) {
                query.append(choices+i,3);
                reset();
            }
        }
        return true;
    }

    string prompt() const {
        string line = spelling + "    ";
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
