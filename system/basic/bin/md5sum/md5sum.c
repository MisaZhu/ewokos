#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/errno.h>
#include <ewoksys/md5.h>

typedef struct {
    int binary;
    int check;
    int tag;
    int quiet;
    int status;
    int strict;
    int ignore_missing;
    int warn;
} options_t;

static void print_digest(const uint8_t digest[MD5_DIGEST_SIZE]) {
    static const char hex[] = "0123456789abcdef";
    char text[MD5_DIGEST_SIZE * 2 + 1];

    for(int i = 0; i < MD5_DIGEST_SIZE; i++) {
        text[i * 2] = hex[digest[i] >> 4];
        text[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    text[MD5_DIGEST_SIZE * 2] = 0;
    fputs(text, stdout);
}

static int needs_escaping(const char* filename) {
    return strchr(filename, '\\') != NULL || strchr(filename, '\n') != NULL;
}

static void print_filename(FILE* stream, const char* filename, int escape) {
    if(!escape) {
        fputs(filename, stream);
        return;
    }

    while(*filename != 0) {
        if(*filename == '\\')
            fputs("\\\\", stream);
        else if(*filename == '\n')
            fputs("\\n", stream);
        else
            fputc(*filename, stream);
        filename++;
    }
}

static void print_checksum(const char* filename, const uint8_t digest[MD5_DIGEST_SIZE],
        const options_t* options) {
    if(options->tag) {
        fputs("MD5 (", stdout);
        fputs(filename, stdout);
        fputs(") = ", stdout);
        print_digest(digest);
        fputc('\n', stdout);
        return;
    }

    int escape = needs_escaping(filename);
    if(escape)
        fputc('\\', stdout);
    print_digest(digest);
    fprintf(stdout, " %c", options->binary ? '*' : ' ');
    print_filename(stdout, filename, escape);
    fputc('\n', stdout);
}

static int checksum_file(const char* filename, const options_t* options) {
    uint8_t digest[MD5_DIGEST_SIZE];
    int use_stdin = strcmp(filename, "-") == 0;
    int fd = use_stdin ? 0 : open(filename, O_RDONLY);

    if(fd < 0) {
        fprintf(stderr, "md5sum: %s: %s\n", filename, strerror(errno));
        return 1;
    }

    int result = md5_encode_fd(fd, digest);
    int saved_errno = errno;
    if(!use_stdin)
        close(fd);
    if(result != 0) {
        fprintf(stderr, "md5sum: %s: %s\n", filename, strerror(saved_errno));
        return 1;
    }

    print_checksum(filename, digest, options);
    return 0;
}

static int hex_value(char c) {
    if(c >= '0' && c <= '9')
        return c - '0';
    if(c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if(c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int parse_hex_digest(const char* text, uint8_t digest[MD5_DIGEST_SIZE]) {
    for(int i = 0; i < MD5_DIGEST_SIZE; i++) {
        int high = hex_value(text[i * 2]);
        int low = hex_value(text[i * 2 + 1]);
        if(high < 0 || low < 0)
            return -1;
        digest[i] = (uint8_t)((high << 4) | low);
    }
    return 0;
}

static int unescape_filename(char* filename) {
    char* output = filename;

    while(*filename != 0) {
        if(*filename != '\\') {
            *output++ = *filename++;
            continue;
        }
        filename++;
        if(*filename == '\\')
            *output++ = '\\';
        else if(*filename == 'n')
            *output++ = '\n';
        else
            return -1;
        filename++;
    }
    *output = 0;
    return 0;
}

static int parse_checksum_line(char* line, uint8_t digest[MD5_DIGEST_SIZE], char** filename) {
    if(strncmp(line, "MD5 (", 5) == 0) {
        char* close = NULL;
        char* p = line + 5;
        while((p = strstr(p, ") = ")) != NULL) {
            close = p;
            p += 4;
        }
        if(close == NULL || strlen(close + 4) != MD5_DIGEST_SIZE * 2 ||
                parse_hex_digest(close + 4, digest) != 0)
            return -1;
        *close = 0;
        *filename = line + 5;
        return 0;
    }

    int escaped = line[0] == '\\';
    char* start = line + escaped;
    if(strlen(start) < MD5_DIGEST_SIZE * 2 + 2 ||
            parse_hex_digest(start, digest) != 0 ||
            start[MD5_DIGEST_SIZE * 2] != ' ' ||
            (start[MD5_DIGEST_SIZE * 2 + 1] != ' ' &&
             start[MD5_DIGEST_SIZE * 2 + 1] != '*'))
        return -1;

    *filename = start + MD5_DIGEST_SIZE * 2 + 2;
    if(escaped && unescape_filename(*filename) != 0)
        return -1;
    return 0;
}

static int read_line(int fd, char** line, size_t* capacity) {
    size_t length = 0;

    if(*line == NULL) {
        *capacity = 256;
        *line = malloc(*capacity);
        if(*line == NULL) {
            errno = ENOMEM;
            return -1;
        }
    }

    while(1) {
        char c;
        errno = 0;
        int count = read(fd, &c, 1);
        if(count < 0 && (errno == EAGAIN || errno == EINTR)) {
            usleep(1000);
            continue;
        }
        if(count < 0)
            return -1;
        if(count == 0) {
            if(length == 0)
                return 0;
            break;
        }

        if(length + 1 >= *capacity) {
            size_t new_capacity = *capacity * 2;
            char* new_line = realloc(*line, new_capacity);
            if(new_line == NULL) {
                errno = ENOMEM;
                return -1;
            }
            *line = new_line;
            *capacity = new_capacity;
        }
        (*line)[length++] = c;
        if(c == '\n')
            break;
    }

    if(length != 0 && (*line)[length - 1] == '\n')
        length--;
    (*line)[length] = 0;
    return 1;
}

static void print_check_result(const char* filename, int matched, const options_t* options) {
    if(options->status || (matched && options->quiet))
        return;

    int escape = needs_escaping(filename);
    if(escape)
        fputc('\\', stdout);
    print_filename(stdout, filename, escape);
    fputs(matched ? ": OK\n" : ": FAILED\n", stdout);
}

static int verify_checksum(const char* filename, const uint8_t expected[MD5_DIGEST_SIZE],
        const options_t* options, int* verified) {
    uint8_t actual[MD5_DIGEST_SIZE];
    int use_stdin = strcmp(filename, "-") == 0;
    int fd = use_stdin ? 0 : open(filename, O_RDONLY);

    if(fd < 0) {
        if(options->ignore_missing && errno == ENOENT)
            return 0;
        if(!options->status)
            fprintf(stderr, "md5sum: %s: %s\n", filename, strerror(errno));
        return 1;
    }

    int result = md5_encode_fd(fd, actual);
    int saved_errno = errno;
    if(!use_stdin)
        close(fd);
    if(result != 0) {
        if(!options->status)
            fprintf(stderr, "md5sum: %s: %s\n", filename, strerror(saved_errno));
        return 1;
    }

    (*verified)++;
    int matched = memcmp(actual, expected, MD5_DIGEST_SIZE) == 0;
    print_check_result(filename, matched, options);
    return matched ? 0 : 1;
}

static int check_file(const char* list_filename, const options_t* options) {
    int use_stdin = strcmp(list_filename, "-") == 0;
    int fd = use_stdin ? 0 : open(list_filename, O_RDONLY);
    if(fd < 0) {
        if(!options->status)
            fprintf(stderr, "md5sum: %s: %s\n", list_filename, strerror(errno));
        return 1;
    }

    char* line = NULL;
    size_t capacity = 0;
    uint32_t line_number = 0;
    int formatted = 0;
    int improper = 0;
    int verified = 0;
    int failed = 0;
    int read_result;

    while((read_result = read_line(fd, &line, &capacity)) > 0) {
        uint8_t expected[MD5_DIGEST_SIZE];
        char* filename;
        line_number++;

        if(parse_checksum_line(line, expected, &filename) != 0) {
            improper++;
            if(options->warn && !options->status)
                fprintf(stderr, "md5sum: %s: %u: improperly formatted MD5 checksum line\n",
                    list_filename, line_number);
            continue;
        }
        formatted++;
        if(verify_checksum(filename, expected, options, &verified) != 0)
            failed = 1;
    }

    int saved_errno = errno;
    free(line);
    if(!use_stdin)
        close(fd);

    if(read_result < 0) {
        if(!options->status)
            fprintf(stderr, "md5sum: %s: %s\n", list_filename, strerror(saved_errno));
        failed = 1;
    }
    if(!formatted) {
        if(!options->status)
            fprintf(stderr, "md5sum: %s: no properly formatted MD5 checksum lines found\n",
                list_filename);
        failed = 1;
    }
    else if(options->ignore_missing && verified == 0) {
        if(!options->status)
            fprintf(stderr, "md5sum: %s: no file was verified\n", list_filename);
        failed = 1;
    }
    if(improper != 0 && !options->status) {
        fprintf(stderr, "md5sum: WARNING: %d %s improperly formatted\n", improper,
            improper == 1 ? "line is" : "lines are");
    }
    if(options->strict && improper != 0)
        failed = 1;

    return failed;
}

static void usage(FILE* stream) {
    fputs("Usage: md5sum [OPTION]... [FILE]...\n"
        "Print or check MD5 (128-bit) checksums.\n"
        "With no FILE, or when FILE is -, read standard input.\n\n"
        "  -b, --binary         read in binary mode\n"
        "  -c, --check          read MD5 sums from FILEs and check them\n"
        "      --tag            create a BSD-style checksum\n"
        "  -t, --text           read in text mode (default)\n"
        "      --quiet          do not print OK for verified files\n"
        "      --status         do not output anything in check mode\n"
        "      --strict         fail on improperly formatted checksum lines\n"
        "      --ignore-missing do not fail for missing files in check mode\n"
        "  -w, --warn           warn about improperly formatted checksum lines\n"
        "      --help           display this help and exit\n"
        "      --version        output version information and exit\n", stream);
}

/* Return the first operand, a negative value for successful early exit, or
 * the argument count plus one for an option error. */
static int parse_options(int argc, char** argv, options_t* options) {
    int index = 1;

    memset(options, 0, sizeof(*options));
    while(index < argc) {
        const char* argument = argv[index];
        if(strcmp(argument, "--") == 0)
            return index + 1;
        if(argument[0] != '-' || argument[1] == 0)
            break;

        if(argument[1] == '-') {
            if(strcmp(argument, "--binary") == 0)
                options->binary = 1;
            else if(strcmp(argument, "--text") == 0)
                options->binary = 0;
            else if(strcmp(argument, "--check") == 0)
                options->check = 1;
            else if(strcmp(argument, "--tag") == 0)
                options->tag = 1;
            else if(strcmp(argument, "--quiet") == 0)
                options->quiet = 1;
            else if(strcmp(argument, "--status") == 0)
                options->status = 1;
            else if(strcmp(argument, "--strict") == 0)
                options->strict = 1;
            else if(strcmp(argument, "--ignore-missing") == 0)
                options->ignore_missing = 1;
            else if(strcmp(argument, "--warn") == 0)
                options->warn = 1;
            else if(strcmp(argument, "--help") == 0) {
                usage(stdout);
                return -1;
            }
            else if(strcmp(argument, "--version") == 0) {
                fputs("md5sum (EwokOS) 1.0\n", stdout);
                return -1;
            }
            else {
                fprintf(stderr, "md5sum: unrecognized option '%s'\n", argument);
                usage(stderr);
                return argc + 1;
            }
        }
        else {
            for(int i = 1; argument[i] != 0; i++) {
                switch(argument[i]) {
                case 'b':
                    options->binary = 1;
                    break;
                case 't':
                    options->binary = 0;
                    break;
                case 'c':
                    options->check = 1;
                    break;
                case 'w':
                    options->warn = 1;
                    break;
                default:
                    fprintf(stderr, "md5sum: invalid option -- '%c'\n", argument[i]);
                    usage(stderr);
                    return argc + 1;
                }
            }
        }
        index++;
    }
    return index;
}

int main(int argc, char** argv) {
    options_t options;
    int first = parse_options(argc, argv, &options);
    if(first < 0)
        return 0;
    if(first > argc)
        return 1;
    if(options.check && options.tag) {
        fputs("md5sum: the --tag option is meaningless when verifying checksums\n", stderr);
        return 1;
    }

    setbuf(stdout, NULL);
    setbuf(stderr, NULL);

    int result = 0;
    if(first == argc) {
        const char* filename = "-";
        result = options.check ? check_file(filename, &options) :
            checksum_file(filename, &options);
    }
    else {
        for(int i = first; i < argc; i++) {
            int current = options.check ? check_file(argv[i], &options) :
                checksum_file(argv[i], &options);
            if(current != 0)
                result = 1;
        }
    }
    return result;
}
