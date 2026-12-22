#pragma once
#include <tinyjson/tinyjson.h>

// tinyjson's permissive parser can return an undefined value on empty
// input, and does not advance past invalid array elements. Validate the
// small JSON subset used by the device protocols before handing it a buffer.
class SettingsJson {
    const char* p;
    unsigned count=0;
    void skip() {
        while (*p==' ' || *p=='\t' || *p=='\n' || *p=='\r') ++p;
    }
    bool quoted() {
        if (*p!='"') return false;
        ++p;
        while (*p!='"') {
            if ((unsigned char)*p<32) return false;
            if (*p=='\\') {
                ++p;
                if (!*p || !strchr("\"\\/nrt",*p)) return false;
            }
            ++p;
        }
        ++p;
        return true;
    }
    bool value(int depth) {
        if (depth>8 || ++count>8192) return false;
        skip();
        if (*p=='"') return quoted();
        if (*p=='[' || *p=='{') {
            bool object=*p++=='{';
            char close=object?'}':']';
            skip();
            if (*p!=close) for (;;) {
                if (object) {
                    if (!quoted()) return false;
                    skip();
                    if (*p++!=':') return false;
                }
                if (!value(depth+1)) return false;
                skip();
                if (*p!=',') break;
                ++p;
                skip();
            }
            if (*p!=close) return false;
            ++p;
            return true;
        }
        if (!strncmp(p,"true",4) || !strncmp(p,"null",4)) {p+=4; return true;}
        if (!strncmp(p,"false",5)) {p+=5; return true;}
        if (*p=='-') ++p;
        if (*p<'0' || *p>'9') return false;
        if (*p=='0') {++p; return true;}
        while (*p>='0' && *p<='9') ++p;
        return true;
    }
public:
    static json_var_t* parse(const char* raw,char expected) {
        if (!raw || strlen(raw)>262144) return nullptr;
        SettingsJson check;
        check.p=raw;
        check.skip();
        if (*check.p!=expected || !check.value(0)) return nullptr;
        check.skip();
        return *check.p ? nullptr : json_parse_str(raw);
    }
    static const char* text(json_var_t* object,const char* key,const char* fallback) {
        auto field=json_get_obj(object,key);
        return field && field->type==JSON_V_STRING ? json_var_get_str(field) : fallback;
    }
};
