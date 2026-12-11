#include <time.h>
#include <string.h>
#include <stdio.h>

/*
 * strftime for the EwokOS libc.  The system clock is UTC and there is no
 * locale database, so %Z is always "UTC", %z always "+0000", and day/month
 * names are the English abbreviations (same tables as asctime_r).
 *
 * Supported directives: a A b B h d e H I j m M p S T R D F y Y C u w s
 * Z z % n t.  Unknown directives are copied through verbatim (the '%' and
 * the conversion character), which is what the previous stub's consumers
 * effectively got for literal text.  Returns the number of bytes written
 * excluding the terminating NUL, or 0 if the result does not fit in max.
 */

static const char* wday_abbr[7] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
};
static const char* wday_full[7] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
};
static const char* mon_abbr[12] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};
static const char* mon_full[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

typedef struct {
    char* s;
    size_t max;   /* total capacity including the terminating NUL */
    size_t len;
    int overflow;
} out_t;

static void out_str(out_t* o, const char* str) {
    size_t n = strlen(str);
    if(o->len + n + 1 > o->max) {
        o->overflow = 1;
        return;
    }
    memcpy(o->s + o->len, str, n);
    o->len += n;
}

static void out_num(out_t* o, int val, int width, char pad) {
    char buf[16];
    int neg = val < 0;
    unsigned int v = neg ? (unsigned int)(-(long)val) : (unsigned int)val;
    char tmp[16];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while(v != 0);
    int pos = 0;
    if(neg)
        buf[pos++] = '-';
    while(pos + n < width && pos < (int)sizeof(buf) - 1)
        buf[pos++] = pad;
    while(n > 0 && pos < (int)sizeof(buf) - 1)
        buf[pos++] = tmp[--n];
    buf[pos] = 0;
    out_str(o, buf);
}

static void out_char(out_t* o, char c) {
    if(o->len + 2 > o->max) {
        o->overflow = 1;
        return;
    }
    o->s[o->len++] = c;
}

size_t strftime(char* s, size_t max, const char* format, const struct tm* tm) {
    if(s == NULL || max == 0 || format == NULL || tm == NULL)
        return 0;

    out_t o = { s, max, 0, 0 };
    int wday = (tm->tm_wday >= 0 && tm->tm_wday <= 6) ? tm->tm_wday : 0;
    int mon = (tm->tm_mon >= 0 && tm->tm_mon <= 11) ? tm->tm_mon : 0;
    int year = tm->tm_year + 1900;

    for(const char* p = format; *p != '\0'; ++p) {
        if(*p != '%') {
            out_char(&o, *p);
            continue;
        }
        ++p;
        switch(*p) {
        case 'a': out_str(&o, wday_abbr[wday]); break;
        case 'A': out_str(&o, wday_full[wday]); break;
        case 'b': case 'h': out_str(&o, mon_abbr[mon]); break;
        case 'B': out_str(&o, mon_full[mon]); break;
        case 'd': out_num(&o, tm->tm_mday, 2, '0'); break;
        case 'e': out_num(&o, tm->tm_mday, 2, ' '); break;
        case 'H': out_num(&o, tm->tm_hour, 2, '0'); break;
        case 'I': out_num(&o, tm->tm_hour % 12 == 0 ? 12 : tm->tm_hour % 12, 2, '0'); break;
        case 'j': out_num(&o, tm->tm_yday + 1, 3, '0'); break;
        case 'm': out_num(&o, tm->tm_mon + 1, 2, '0'); break;
        case 'M': out_num(&o, tm->tm_min, 2, '0'); break;
        case 'p': out_str(&o, tm->tm_hour < 12 ? "AM" : "PM"); break;
        case 'S': out_num(&o, tm->tm_sec, 2, '0'); break;
        case 'T': /* %H:%M:%S */
            out_num(&o, tm->tm_hour, 2, '0'); out_char(&o, ':');
            out_num(&o, tm->tm_min, 2, '0'); out_char(&o, ':');
            out_num(&o, tm->tm_sec, 2, '0');
            break;
        case 'R': /* %H:%M */
            out_num(&o, tm->tm_hour, 2, '0'); out_char(&o, ':');
            out_num(&o, tm->tm_min, 2, '0');
            break;
        case 'D': /* %m/%d/%y */
            out_num(&o, tm->tm_mon + 1, 2, '0'); out_char(&o, '/');
            out_num(&o, tm->tm_mday, 2, '0'); out_char(&o, '/');
            out_num(&o, tm->tm_year % 100, 2, '0');
            break;
        case 'F': /* %Y-%m-%d */
            out_num(&o, year, 4, '0'); out_char(&o, '-');
            out_num(&o, tm->tm_mon + 1, 2, '0'); out_char(&o, '-');
            out_num(&o, tm->tm_mday, 2, '0');
            break;
        case 'y': out_num(&o, tm->tm_year % 100, 2, '0'); break;
        case 'Y': out_num(&o, year, 4, '0'); break;
        case 'C': out_num(&o, year / 100, 2, '0'); break;
        case 'u': out_num(&o, wday == 0 ? 7 : wday, 1, '0'); break;
        case 'w': out_num(&o, wday, 1, '0'); break;
        case 's': {
            /* seconds since epoch: reconstruct from the broken-down UTC tm */
            struct tm copy = *tm;
            time_t t = timegm(&copy);
            char buf[24];
            snprintf(buf, sizeof(buf), "%lld", (long long)t);
            out_str(&o, buf);
            break;
        }
        case 'Z': out_str(&o, "UTC"); break;
        case 'z': out_str(&o, "+0000"); break;
        case 'n': out_char(&o, '\n'); break;
        case 't': out_char(&o, '\t'); break;
        case '%': out_char(&o, '%'); break;
        case '\0':
            /* trailing lone '%': keep it, then stop */
            out_char(&o, '%');
            --p;
            break;
        default:
            out_char(&o, '%');
            out_char(&o, *p);
            break;
        }
        if(o.overflow)
            return 0;
    }

    if(o.len + 1 > o.max)
        return 0;
    s[o.len] = '\0';
    return o.len;
}