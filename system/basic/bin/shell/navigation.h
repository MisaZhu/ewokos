#ifndef EW_NAVIGATION_H
#define EW_NAVIGATION_H
#include <sys/stat.h>
#include <time.h>
#include <dirent.h>
#include <fcntl.h>
#include "../fuzzy/picker.h"

enum { MAX_VISITS = 64, MAX_TRIES = 256, NAV_SIZE = 512 };

static int valid_component(const char *s) {
    for(; *s; ++s)
        if((unsigned char)*s < 32 || *s == 127) return 0;
    return 1;
}

static int is_directory(const char *s) {
    struct stat st;
    return stat(s, &st) == 0 && S_ISDIR(st.st_mode);
}

static int join_path(char *out, const char *dir, const char *name) {
    int n = snprintf(out, NAV_SIZE, "%s%s%s", dir, !strcmp(dir, "/") ? "" : "/", name);
    return n >= 0 && n < NAV_SIZE;
}

static int load_visits(choice_t *visits, const char *db) {
    FILE *f = fopen(db, "r");
    if(!f) return 0;
    int n = 0;
    char line[NAV_SIZE+1];
    while(n < MAX_VISITS && fgets(line, sizeof(line), f)) {
        char *end = strchr(line, '\n');
        if(!end || line[0] != '/') continue;
        *end = 0;
        if(!valid_component(line)) continue;
        char *copy = strdup(line);
        if(!copy) break;
        visits[n] = (choice_t){copy, 0, n};
        ++n;
    }
    fclose(f);
    return n;
}

static void remember(const char *db, const char *path, choice_t *visits, int count) {
    if(!valid_component(path)) return;
    int fd = open(db, O_WRONLY|O_TRUNC|O_CREAT, 0600);
    if(fd < 0) return;
    FILE *out = fdopen(fd, "w");
    if(!out) { close(fd); return; }
    fprintf(out, "%s\n", path);
    int saved = 1;
    for(int i=0; i<count && saved<MAX_VISITS; i++) {
        if(!strcmp(path, visits[i].text)) continue;
        fprintf(out, "%s\n", visits[i].text);
        ++saved;
    }
    fclose(out);
}

static int jump_to(const char *arg, int interactive) {
    const char *home = getenv("HOME");
    char db[NAV_SIZE], path[NAV_SIZE];
    while(*arg == ' ') ++arg;
    if(!*arg || !strcmp(arg, "~")) arg = home && *home ? home : "/";
    else if(!strncmp(arg, "~/", 2)) {
        if(!home || !join_path(path, home, arg+2)) { puts("cd: invalid home path"); return 1; }
        arg = path;
    }
    int history = interactive && home && *home == '/' && strcmp(home, "/")
        && join_path(db, home, ".ewok-jumps");
    choice_t visits[MAX_VISITS];
    int count = history ? load_visits(visits, db) : 0;
    char *target = realpath(arg, NULL);
    if(!target && errno == ENOENT && !strchr(arg, '/') && *arg != '.') {
        /* Match the final component first. A long common home prefix
         * should never outrank an abbreviation of the directory name. */
        int matches = 0;
        for(int i=0; i<count; ++i) {
            int base = match_score(strrchr(visits[i].text, '/')+1, arg);
            visits[i].score = base >= 0 ? base+10000 : match_score(visits[i].text, arg);
            if(visits[i].score >= 0) ++matches;
        }
        qsort(visits, count, sizeof(*visits), compare_choices);
        for(int i = 0; i < matches && !target; ++i) {
            if(is_directory(visits[i].text)) target = realpath(visits[i].text, NULL);
        }
        if(target) puts(target);
    }
    int failed = !target || strlen(target) >= NAV_SIZE || !is_directory(target) || chdir(target);
    if(failed)
        printf("cd: cannot enter %s\n", arg);
    else if(history) remember(db, target, visits, count);
    free(target);
    for(int i = 0; i < count; ++i) free((void*)visits[i].text);
    return failed;
}

static int ensure_dir(const char *path) {
    return is_directory(path) || mkdir(path, 0700) == 0;
}

static int valid_try_date(const char *date) {
    static const int days[] = {0,31,28,31,30,31,30,31,31,30,31,30,31};
    if(strlen(date) != 10) return 0;
    for(int i=0; i<10; ++i) {
        if(i==4 || i==7) {
            if(date[i]!='-') return 0;
        } else if(date[i]<'0' || date[i]>'9') return 0;
    }
    int y = atoi(date), m = atoi(date+5), d = atoi(date+8);
    if(!y || !m || m>12 || !d) return 0;
    int leap = !(y%4) && (y%100 || !(y%400));
    return d <= days[m] + (m == 2 && leap);
}

static int try_date(char date[11], const char *override, time_t now) {
    if(override && *override) {
        if(!valid_try_date(override)) {
            puts("try: invalid TRY_DATE. Use YYYY-MM-DD");
            return 0;
        }
        strcpy(date, override);
        return 1;
    }
    struct tm *t = localtime(&now);
    if(t && t->tm_year >= 100 && t->tm_year <= 8099 &&
       snprintf(date, 11, "%04d-%02d-%02d", t->tm_year+1900, t->tm_mon+1, t->tm_mday) == 10 &&
       valid_try_date(date)) return 1;
    puts("try: system clock unset. Using undated-. To set the date, run export TRY_DATE=YYYY-MM-DD");
    strcpy(date, "undated");
    return 1;
}

static int try_project(const char *arg, int interactive) {
    char work[NAV_SIZE], root[NAV_SIZE], path[NAV_SIZE];
    const char *home = getenv("HOME");
    while(*arg == ' ') ++arg;
    if(!strcmp(arg, "--help") || strchr(arg, '/') || strlen(arg) > 52 || !valid_component(arg)) {
        puts("Usage: try [experiment-name]   (~/Work/tries/YYYY-MM-DD-name)");
        return strcmp(arg, "--help") != 0;
    }
    if(!home || *home != '/' || !join_path(work, home, "Work") || !join_path(root, work, "tries")
            || !ensure_dir(work) || !ensure_dir(root)) {
        puts("try: cannot open ~/Work/tries"); return 1;
    }
    if(*arg) {
        char name[64], date[11];
        if(!try_date(date, getenv("TRY_DATE"), time(NULL))) return 1;
        int len = snprintf(name, sizeof(name), "%s-%s", date, arg);
        if(len < 0 || len >= (int)sizeof(name) || !join_path(path, root, name) || !ensure_dir(path)) {
            puts("try: cannot create experiment");
            return 1;
        }
        return jump_to(path, interactive);
    }
    DIR *d = opendir(root);
    if(!d) { puts("try: cannot list experiments"); return 1; }
    struct dirent *e;
    int count = 0;
    choice_t entries[MAX_TRIES];
    while((e = readdir(d))) {
        if(*e->d_name == '.' || !join_path(path, root, e->d_name) || !is_directory(path)) continue;
        if(count == MAX_TRIES) { puts("try: first 256 experiments only"); break; }
        char *name = strdup(e->d_name);
        if(!name) break;
        entries[count] = (choice_t){name, 0, count};
        count++;
    }
    closedir(d);
    int status = 0;
    if(!count) puts("No experiments yet. Run try NAME");
    else if(interactive && isatty(0) && isatty(2)) {
        const char *name = pick(entries, count, "Try", 0);
        if(name) status = join_path(path, root, name) ? jump_to(path, interactive) : 1;
    } else {
        for(int i=0; i<count; ++i) puts(entries[i].text);
    }
    for(int i=0; i<count; ++i) free((void*)entries[i].text);
    return status;
}
#endif
