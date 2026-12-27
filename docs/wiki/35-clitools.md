# 35. clitools: Linux-Compatible CLI Utilities for EwokOS

> Language: **English** | [中文](35-clitools.zh.md)

`clitools` is a standalone utilities project under
[`projects/clitools/`](../../projects/clitools/) that brings 33 familiar
Linux/POSIX command-line tools to EwokOS. It is deliberately kept outside the
system tree: none of the existing `system/basic/bin` commands or kernel code
are modified, and every utility is an independent subproject under
`tools/<name>/` that can be built, reviewed and tested on its own.

The tools are compact original C99 implementations written against the
EwokOS libc. Their interfaces follow GNU/POSIX conventions wherever practical
(synopsis, options, stdout/stderr split and exit status), while EwokOS
limitations are handled explicitly and documented below. Archive and
compression tools reuse the EwokOS zlib (`libz`); everything else has no
external dependency.

**→ [clitools README](../../projects/clitools/README.md)** — complete build
instructions, tool reference and contributor guide.

## 35.1 Design Goals and Scope

| Goal | How it is met |
| --- | --- |
| No invasion of the system tree | All code lives under `projects/clitools/`; `system/basic/bin` and the kernel are untouched. |
| Independent subprojects | One `tools/<name>/` directory per utility, each with a `Makefile` that includes the shared `tool.mk`. |
| Linux-compatible CLI | Same command names, option conventions, stdin/stdout behaviour and exit statuses as GNU/POSIX tools for the supported subset. |
| EwokOS native | Built with the EwokOS AArch64 SDK and linked only against staged libraries (`libewoksys`, `libc`, `libgloss`, `libopenlibm`, plus `libz` for archives). |
| Composable | Works with EwokOS shell pipes (`|`), redirection (`>`, `>>`) and `PATH` lookup. |
| Testable | A host-side test suite compiles every tool natively and uses mock EwokOS headers for system-specific tools. |

The 33 tools are grouped into four categories:

| Category | Tools |
| --- | --- |
| Text processing (14) | `tee` `comm` `uniq` `cut` `tr` `printf` `expr` `sort` `diff` `xargs` `less` `sed` `awk` `bc` |
| File operations (6) | `ln` `touch` `du` `dd` `which` `env` |
| Archive & compression (5) | `tar` `gzip` `gunzip` `zip` `unzip` |
| System management (8) | `free` `uptime` `df` `mount` `umount` `whoami` `uname` `date` |

## 35.2 Architecture and Source Layout

```text
projects/clitools/
├── Makefile            # top-level build and `make test`
├── tool.mk             # shared per-tool build rules
├── include/
│   ├── clitools.h      # ct_xmalloc, ct_readline, ct_chomp, CtBuf helpers
│   ├── ct_zlib.h       # in-memory / streaming deflate & inflate over zlib
│   └── ct_gzip_impl.h  # shared gzip/gunzip command implementation
├── tools/
│   ├── Makefile        # DIRS = list of 33 tools
│   └── <name>/         # Makefile + <name>.c per utility
├── tests/
│   ├── run_tests.py    # 153-test host functional suite
│   └── shims/          # mock sysinfo.h / ewoksys VFS headers + stubs
├── docs/wiki/          # pointer to this chapter
└── README.md           # complete reference
```

Key building blocks:

- **`include/clitools.h`** — small portability layer shared by all tools:
  checked allocation (`ct_xmalloc`, `ct_xcalloc`, `ct_xrealloc`,
  `ct_xstrdup`, `ct_xstrndup`), a `ct_readline()` helper that returns a line
  including its newline (the EwokOS libc has no `getline`), `ct_chomp()`, and
  a growable `CtBuf` byte buffer with append helpers.
- **`include/ct_zlib.h`** — deflate/inflate helpers over the staged zlib
  (`libz`): memory-to-memory (`ct_z_deflate_buf`, `ct_z_inflate_buf`) and
  streaming (`ct_z_deflate_stream`, `ct_z_inflate_stream`). Window bits select
  raw DEFLATE (`-15`, ZIP entries), zlib wrapper (`15`) or gzip wrapper
  (`31`); decompression can process concatenated members.
- **`include/ct_gzip_impl.h`** — the full `gzip`/`gunzip` command logic
  (`ct_gzip_main`). `tools/gzip/gzip.c` and `tools/gunzip/gunzip.c` are thin
  wrappers that only select the default compression/decompression mode and
  program name.
- **`tool.mk`** — includes `../../make.inc` (from the `projects` build
  system), compiles the subproject with the EwokOS SDK flags (`-std=c99 -Wall
  -Wextra`), and links `$(EXTRA_LIBS)` plus `$(EWOK_LIBC)` into
  `$(SDK_DIR)/rootfs/bin/<TASK>`. Optional variables: `TASK`, `TOOL_SRCS`,
  `TOOL_OBJS`, `TOOL_SUBDIR` (`bin` or `sbin`), `EXTRA_LIBS` (`-lz` for
  archive tools), `EXTRA_CFLAGS`, `EXTRA_DEPS`.

### Adding a new tool

1. Create `tools/<name>/<name>.c`.
2. Add `tools/<name>/Makefile`:

   ```make
   TASK = <name>
   include ../../tool.mk
   ```

3. Add `<name>` to `DIRS` in `tools/Makefile`.
4. Add tests to `tests/run_tests.py`; run the host suite and the AArch64
   cross build.

## 35.3 Building, Installing and Running

The EwokOS system SDK must be built first so headers, `libewoksys` and `libz`
are staged:

```sh
make -C porting.qemu/system ARCH=aarch64 x -j8
```

Build all tools:

```sh
make -C projects/clitools ARCH=aarch64 HW=virt -j8
# or from projects/:
make -C projects clitools ARCH=aarch64 HW=virt
```

Binaries are installed into
`system/build_aarch64/virt/rootfs/bin/` (33 executables):

```text
awk  bc  comm  cut  date  dd  df  diff  du  env  expr  free
gunzip  gzip  less  ln  mount  printf  sed  sort  tar  tee
touch  tr  umount  uname  uniq  unzip  uptime  which  whoami
xargs  zip
```

Inside EwokOS, after rebuilding the root filesystem image, the tools live in
`/bin/` and are available from the shell and from GUI `xterm`:

```sh
/bin/date -u '+%Y-%m-%d %H:%M:%S'
/bin/sort -n numbers.txt | /bin/uniq -c
/bin/tar -czf backup.tgz -C /data .
/bin/unzip -l archive.zip
```

Clean and test:

```sh
make -C projects/clitools clean
make -C projects/clitools test
python3 projects/clitools/tests/run_tests.py
```

## 35.4 EwokOS Compatibility Notes

EwokOS is a microkernel with a user-space VFS and no Linux kernel. A few
operations therefore have explicit, documented behaviour:

| Area | Behaviour |
| --- | --- |
| Hard/symbolic links (`ln`) | The EwokOS VFS has no links (`link()`/`symlink()` return `ENOSYS`). `ln` falls back to copying regular files; `ln -s` resolves the target relative to the link's directory before copying. On POSIX hosts real links are used. |
| `tar`/`unzip` symlinks | Archives created on Linux may contain symlinks. On extraction, `tar` attempts `symlink()`; if unsupported (EwokOS), it copies the target file when it exists. `unzip` does not recreate symbolic links: a symlink entry is extracted as a regular file containing its target path. |
| Timestamps (`touch`) | EwokOS libc `utime()` accepts calls as a no-op because the VFS has no timestamp-update protocol. `touch` creates files and manages timestamps correctly on systems whose VFS persists them. |
| Disk capacity (`df`) | The VFS exposes no total/free-space query, so `df` reports `Used` bytes and `iused` node counts (walked via `vfs_kids`). `-h`, `-k`, `-m`, `-b`, `-i`, `-T`, `--total` and path/type filters work as documented. |
| Mount / umount | `mount` lists the VFS mount table; filesystems are mounted by device daemons. `umount` looks up the mount point and sends `DEV_CMD_UMOUNT` to the owning daemon. |
| Clock setting (`date -s`) | The kernel has no clock-setting interface (`clock_settime`/`settimeofday` return `ENOSYS`); `-s` reports an explicit error. Display, parsing, `-d`, `-r`, `-u`, ISO/RFC formats and `+FORMAT` all work. |
| `TZ` / time conversion | EwokOS libc implements simple POSIX `TZ` offsets; `date` computes `%z`/`%:z` offsets from `localtime` vs UTC. |
| `awk` / `bc` | Compact interpreters, not full GNU replacements. Their supported subsets are listed in §35.5.13 and §35.5.14 and in the source headers. |
| Archives | `tar`: ustar + GNU LongLink; `gzip`: standard gzip streams including multi-member; `zip`: deflate method 8 / stored method 0, CRC32, no ZIP64 or encryption; `unzip`: methods 0/8 only. |
| `less` outside a terminal | When stdin/stdout is not a TTY, `less` acts as a pass-through (with `-N` line numbers if requested), which makes it script-friendly. |

## 35.5 Text-Processing Tools

### 35.5.1 `tee` — copy standard input to files and standard output

```text
tee [-a|--append] [-i|--ignore-interrupts] [FILE...]
```

`tee` reads stdin until EOF, writes every byte unchanged to stdout and to
each named file. `-a` appends to existing files instead of truncating; `-i`
ignores `SIGINT` while copying. It works on binary data and accepts any
number of output files. With no files it is a clean stdin→stdout copy.

```sh
# Save build output while still watching it
make 2>&1 | tee build.log

# Append to the same log
printf 'step 2\n' | tee -a build.log

# Duplicate a stream to two files
printf 'hello\n' | tee copy1 copy2
```

### 35.5.2 `comm` — compare two sorted files line by line

```text
comm [-1] [-2] [-3] [--output-delimiter=STR] FILE1 FILE2
```

Both files must be sorted in the same collation order. Output has up to three
tab-prefixed columns: column 1 lines only in FILE1, column 2 lines only in
FILE2, column 3 lines present in both. `-1`, `-2`, `-3` suppress the
corresponding column; `--output-delimiter=STR` (or a separate argument)
replaces TAB as the column separator. Missing files exit non-zero.

```sh
comm -12 sorted_a sorted_b   # only lines shared by both files
comm -13 sorted_a sorted_b   # only lines unique to FILE1
comm -23 sorted_a sorted_b   # only lines unique to FILE2
comm -3 sorted_a sorted_b    # differences, side by side
comm --output-delimiter='|' a b
```

### 35.5.3 `uniq` — report or omit repeated adjacent lines

```text
uniq [-c] [-d] [-D] [-u] [-i] [-f N] [-s N] [-w N] [INPUT [OUTPUT]]
```

Compares only adjacent lines (normally fed from `sort`). `-c` prefixes each
printed line with its repeat count (`%7d`), `-d` prints one line per repeated
group, `-D` prints every line in repeated groups, and `-u` prints only lines
that occur once. `-i` folds case. `-f N` skips N blank-separated fields
before comparing, `-s N` skips N characters, and `-w N` compares at most N
characters. With `INPUT` it reads that file; with a second `OUTPUT` operand
it writes the result there rather than stdout.

```sh
sort access.log | uniq -c | sort -nr
uniq -i names.txt
uniq -f 1 records.txt        # ignore the first field when comparing
uniq input.txt output.txt    # write result to output.txt
```

### 35.5.4 `cut` — select portions of each line

```text
cut -b LIST | -c LIST | -f LIST [-d DELIM] [-s]
    [--complement] [--output-delimiter=STR] [FILE...]
```

`-b` selects bytes, `-c` characters, and `-f` delimiter-separated fields.
`LIST` uses 1-based positions with `N`, `N-M`, `N-` and `-M`, combined by
commas (for example `1,3-5,8-`). `-d` sets the field delimiter (default TAB;
`-d '\t'` is accepted); `-s` suppresses lines that contain no delimiter;
`--complement` inverts the selection; `--output-delimiter=STR` changes the
separator between selected fields in the output.

```sh
cut -c1-8 file.txt
cut -b2,4 file.txt
cut -d: -f1,3 /etc/passwd
cut -d: -f1 --complement --output-delimiter=, data
cut -d: -s -f2 file.txt      # skip lines without ':'
```

### 35.5.5 `tr` — translate, delete or squeeze characters

```text
tr [-c|-C] [-d] [-s] [-t] SET1 [SET2]
```

Reads stdin and writes transformed bytes to stdout. SET syntax supports
ranges (`a-z`), POSIX character classes (`[:alpha:]`, `[:digit:]`, `[:lower:]`,
`[:upper:]`, `[:space:]`, ...), C escapes (`\n`, `\t`, `\r`, octal `\101`) and
repeated characters (`[x*3]`). `-d` deletes characters in SET1; `-s` squeezes
runs of characters to one; `-c`/`-C` uses the complement of SET1; `-t`
truncates SET1 to the length of SET2 (default translation extends SET2's
last character to match SET1).

```sh
tr a-z A-Z < input.txt
tr -d '[:digit:]' < mixed.txt
tr -s ' ' < spaced.txt
tr '\n' ' ' < lines.txt
tr -t abc x < abc.txt       # xbc
tr -c a-z '*' < letters_digits.txt
```

### 35.5.6 `printf` — format and print data

```text
printf FORMAT [ARGUMENT...]
```

FORMAT is reused while extra arguments remain. Escapes in FORMAT include
`\n \t \r \\ \" \a \b \f \v`, octal `\NNN` and hex `\xHH`. Conversions:
`%s`, `%b` (argument with backslash escapes interpreted), `%c` (character;
numeric or first char of a string argument), `%d`/`%i` (signed integer),
`%u %o %x %X`, `%f %F %e %E %g %G` and `%%`. Flags `- + space # 0`, field
width, precision and `*` (consume a width/precision argument) are supported.
Missing arguments behave as zero or empty strings.

```sh
printf '%s\n' hello
printf '%05d %.2f [%s]\n' 7 3.14159 hi
printf '%*d|%-5s|\n' 4 9 hi
printf '%b\n' 'line1\nline2'
printf '%x %X %o %c\n' 255 255 8 65
```

Note that `%c` follows the external `printf` convention: `printf '%c' 65`
prints `6` (first character of the argument string `65`).

### 35.5.7 `expr` — evaluate expressions

```text
expr EXPRESSION
```

Integer arithmetic: `+ - * / %` with parentheses and unary `-` (operands must
be integers). Comparisons `< <= = == != >= >` return `1`/`0`; `&` returns the
left operand if both are true otherwise `0`; `|` returns the left operand if
true otherwise the right. String built-ins: `length STRING`, `index STRING
CHARS`, `substr STRING POS LEN`, and regular-expression matching with
`match STRING REGEXP` or infix `STRING : REGEXP` (POSIX basic regular
expressions; the result is the matched length, or the length of the first
`\(...\)` subexpression when present).

Exit status is `0` when the result is non-zero or non-empty, `1` when it is
zero/empty, and `2` for syntax errors, non-integer arithmetic operands or
division by zero.

```sh
expr 2 + 3 '*' 4
expr 7 / 2
expr 3 '>' 2
expr length "$text"
expr substr abcdef 2 3
expr abc123 : '[0-9][0-9]*'     # 3
expr 'abc123' : 'a\(b\)c'       # 1 (length of first group)
```

### 35.5.8 `sort` — sort lines of text

```text
sort [-b] [-d] [-f] [-i] [-n] [-r] [-u] [-s] [-z] [-c|-C]
     [-k KEYDEF] [-t CHAR] [-m] [-o FILE] [FILE...]
```

Options: `-n` numeric comparison, `-r` reverse, `-u` suppress duplicates,
`-f` fold case, `-b` ignore leading blanks, `-d` dictionary order (blanks and
alphanumerics only), `-i` ignore non-printing characters, `-s` stable
(disable last-resort whole-line comparison), `-z` NUL-terminated input and
output, `-c`/`-C` check whether input is sorted (exit 1 if not), `-m` merge
already sorted inputs, `-o FILE` write to FILE, `-t CHAR` field separator,
`-k F[.C][,F2[.C2]][flags]` key definitions (`n`, `r`, `f`, `b`, `d`, `i`).

```sh
sort features.txt
sort -r -n numbers.txt
sort -t: -k2,2n data.txt
sort -t: -k1,1r -k2,2n data.txt
sort -u names.txt -o sorted.txt
sort -c sorted.txt && echo "already sorted"
sort -m part1 part2
```

### 35.5.9 `diff` — compare files line by line

```text
diff [-i] [-w] [-b] [-B] [-q] [-s] [-u|-U NUM] [-c|-C NUM]
     [--label=LABEL] FILE1 FILE2
```

Default output is normal `aNbM` / `c` / `d` format. `-u` / `-U N` and
`-c` / `-C N` select unified or context output with N lines of context.
`-i` ignores case, `-w` ignores all whitespace, `-b` treats runs of
whitespace as equal, `-B` ignores changes whose lines are all blank, `-q`
prints only `Files X and Y differ`, `-s` prints `Files X and Y are identical`
when equal, and `--label=NAME` replaces file names in `---`/`+++` or
`***`/`---` headers.

Exit status: `0` files are identical, `1` differences found, `2` trouble
(unreadable file or invalid usage).

```sh
diff old.txt new.txt
diff -u old.conf new.conf
diff -U 1 a b
diff -c a b
diff -q a b
diff -i -w file1 file2
diff -u --label old --label new a b
```

### 35.5.10 `xargs` — build and execute command lines from input

```text
xargs [-0] [-d DELIM] [-n MAX-ARGS] [-L MAX-LINES] [-I REPL]
      [-i[REPL]] [-r] [-t] [-s MAX-CHARS] [COMMAND [INITIAL-ARGS]...]
```

The default command is `echo`. Without `-0`/`-d`/`-L`/`-I`, input is split
into tokens using shell-like quoting (single quotes, double quotes,
backslashes). `-0` splits on NUL bytes; `-d CHAR` uses a custom delimiter
(`-d '\n'`, `-d '\t'`, `-d '\0'` accepted); `-n` limits arguments per
command; `-L` limits nonblank input lines per command; `-I R` replaces every
occurrence of `R` in the initial arguments with each input line (one line =
one item, leading/trailing blanks trimmed; `-i` uses `{}` as the default
replacement); `-r` skips execution when input is empty; `-t` prints each
command to stderr; `-s` limits the command line length.

Exit status is `127` if the command cannot be found, `123` if any invocation
returns non-zero, otherwise `0`.

```sh
printf 'a b c d\n' | xargs -n 2 /bin/echo
printf 'one two\nthree four\n' | xargs -I{} echo 'item={}'
printf 'a b\0c\0' | xargs -0 /bin/echo
printf 'x,y,z' | xargs -d, /bin/echo
find ... | ...            # token-mode quoting: "a b" 'c d'
```

### 35.5.11 `less` — pager

```text
less [-N] [-S] [-R] [-X] [-F] [-i] [+/PATTERN] [+N|+G] [FILE...]
```

If stdin and stdout are not terminals, `less` prints all lines unchanged
(honouring `-N` line numbers), which makes it safe in pipelines and test
scripts. In a terminal it switches the tty to raw mode and displays one page
at a time. Options: `-N` line numbers, `-S` truncate long lines to the
terminal width, `-R` accepted (raw control characters), `-X` accepted (no
terminal init/deinit escape sequences), `-F` quit immediately if the file
fits on one screen, `-i` case-insensitive search, `+/PATTERN` jump to the
first match, `+N` start at line N, `+G` start at end. `LINES` and `COLUMNS`
environment variables override the page size (defaults 24×80).

Interactive keys: Space/`f` next page, `b` previous page, `d`/`u` half page,
`j`/`k` or `Up`/`Down` one line, `g`/`G` start/end, `/pattern` search,
`n` next match, `q` quit.

```sh
less README.md
less -N +/ERROR server.log
less +G -i notes.txt
less -F short.txt        # exits without waiting if it fits
```

### 35.5.12 `sed` — stream editor

```text
sed [-n] [-e SCRIPT]... [-f FILE]... [-E|-r] [-i[SUFFIX]]
    [SCRIPT] [FILE...]
```

Addresses: line number, `$` (last line), `/regex/`, `first,second` ranges and
`!` negation. Commands:

- `s/re/rep/flags` — substitute; flags `g` (all matches), `p` (print if
  changed), `I`/`i` (case-insensitive), numeric N (replace Nth match).
  Replacement supports `&` (whole match), `\1`–`\9` (groups), `\n \t \r`.
- `p` print, `d` delete, `q`/`Q` quit (optional exit status digits), `n`
  print then read next line, `N` append next line, `=` print line number.
- Hold space: `h H g G x`.
- `a TEXT` / `i TEXT` / `c TEXT` append/insert/change lines.
- `y/src/dst/` transliterate; `r FILE` read file into output; `w FILE` write
  pattern space to file.
- Labels/branches (`:`, `b`, `t`) are accepted but not executed as loops.

Options: `-n`/`--quiet`/`--silent` suppress auto-print; `-e`/`--expression`
adds script text; `-f`/`--file` reads script from file; `-E`/`-r` enables
extended regular expressions; `-i[SUFFIX]` edits in place, with a backup copy
named `FILE+SUFFIX` when a suffix is given. `\n`, `\t`, `\r` escapes in regex
patterns are converted to real characters for matching.

```sh
sed 's/foo/bar/' file.txt
sed 's/o/0/g' file.txt
sed -n '2,4p' file.txt
sed -E 's/([a-z]+) ([a-z]+)/\2 \1/' names.txt
sed -i.bak 's/old/new/g' config.txt
sed '2i HEADER' file.txt
sed -n '/BEGIN/,/END/p' file.txt
```

### 35.5.13 `awk` — pattern scanning and processing language

```text
awk [-F FS] [-v var=value]... [-f progfile | 'program'] [file ...]
```

Supported language:

- **Records and fields**: `$0`, `$1`…`$NF`, `NF`, `NR`, `FNR`, `FILENAME`,
  `FS`, `OFS`, `ORS`, `SUBSEP`, `RSTART`, `RLENGTH`; assigning a field or
  `NF` rebuilds `$0` using `OFS`.
- **Rules**: `BEGIN { ... }`, `END { ... }`, `pattern { action }`,
  regex patterns `/re/`, range patterns `/start/,/end/`, and `pattern`
  without an action (default `print $0`). A program with no normal rules
  does not read input.
- **Expressions**: `+ - * / % ^`, comparisons, `&& || !`, `~`/`!~` regex
  matching, string concatenation, assignment and `+= -= *= /= %= ^=`,
  `++`/`--`, ternary `?:`, array subscripts, `in`.
- **Control flow and functions**: `if`/`else`, `while`, `do … while`,
  `for(;;)`, `for (k in array)`, `break`, `continue`, `next`, `exit`,
  `return`; user-defined `function` with recursion.
- **I/O**: `print`, `printf`, redirection `> file` and `>> file`.
- **Built-ins**: `length`, `substr`, `index`, `split`, `sub`, `gsub`,
  `match`, `sprintf`, `toupper`, `tolower`, `int`, `sqrt`, `exp`, `log`,
  `sin`, `cos`, `atan2`, `rand`, `srand`.

The implementation is intentionally compact: numbers are double precision,
`getline`/pipe redirection/`nextfile` are not included, and missing input
files return exit status 2 (syntax errors also exit 2). `-F` sets `FS`,
`-v name=value` assigns a variable before `BEGIN`, and `-f file` reads the
program from a file.

```sh
awk '{print $2, $1}' file.txt
awk -F: '{print NF, $2}' /etc/passwd
awk '$2 > 2 {print NR ":" $0}' data.txt
awk '/BEGIN/,/END/' config.txt
awk 'BEGIN{FS=","; OFS="|"} {print $1,$2}' data.csv
awk '{sum += $1} END {print sum}' numbers.txt
awk 'BEGIN{a["x"]=1; for (k in a) print k, a[k]}'
awk 'BEGIN{s="foo bar"; print gsub(/o/,"0",s), s}'
awk 'function fib(n){if(n<2)return n; return fib(n-1)+fib(n-2)} BEGIN{print fib(10)}'
```

### 35.5.14 `bc` — calculator language

```text
bc [-l] [--help] [--version] [file ...]
```

Reads expressions/statements from files or stdin and evaluates them. `-l` is
accepted (the math helpers are always available). Language support:

- Arithmetic `+ - * / % ^`, unary `-`, parentheses, comparisons, `&& || !`,
  assignment and compound assignment, `++`/`--`, variables and arrays
  `a[index]`.
- Special variables `scale` (decimal digits kept), `ibase` (input radix
  2–16, uppercase `A`–`F` digits accepted), `obase` (output radix 2–16),
  `last` (last printed expression value).
- Control flow: `if`/`else`, `while`, `for`, `break`, `continue`, `quit`,
  `return`; user functions via `define name(params) { ... }` with recursion.
- Statements: `print expr[, expr]...` (strings and numbers without newline),
  expression statements, `"string"` values; `/* ... */` and `#` comments.
- Built-ins: `sqrt(x)`, `length(x)` (digits for numbers/string length),
  `scale(x)`, `read()`.

Output conventions follow bc: assignments do not print, other top-level
expressions print with a newline, leading zero before a decimal point is
omitted (`.50`), `x++` prints the old value while `++x` prints the new value,
and arithmetic truncates to the current `scale` as needed (e.g.
`scale=0; 1.5*1.5` → `2.2`). Arithmetic is double-based, so it is not
arbitrary precision; division by zero prints a runtime error. Syntax errors
exit non-zero, and `quit` stops processing remaining input.

```sh
printf '1+2\n3*4\n' | bc
printf 'scale=2\n1/2\n' | bc               # .50
printf 'scale=0\n1.5*1.5\n' | bc           # 2.2
printf '2^10\n' | bc                       # 1024
printf 'obase=16\n255\n' | bc              # FF
printf 'ibase=16\nFF\n' | bc               # 255
printf 'define f(x){return x*x}\nf(5)\n' | bc
printf 'for(i=0;i<3;i++) { print i }\nprint "\\n"\n' | bc
```

## 35.6 File-Operation Tools

### 35.6.1 `ln` — make links between files

```text
ln [-s] [-f] [-v] [-n] [-T] [-r] [-t DIR] TARGET... [LINK_NAME|DIRECTORY]
```

`-s` creates symbolic links (default is hard links), `-f` removes an existing
destination first, `-v` prints `'link' -> 'target'`, `-t DIR` places links in
DIR, `-T` treats the destination as a normal file even if it is a directory,
`-r` (with `-s`) computes a target path relative to the link's directory, and
`-n` is accepted for compatibility. With one target, the link name defaults
to the target's basename in the current directory; with multiple targets or
an existing destination directory, links are placed inside that directory.

**EwokOS fallback:** the EwokOS VFS has no links and `link()`/`symlink()`
return `ENOSYS`. `ln` detects this and copies regular files instead, so that
scripts using `ln` stay usable: for `ln -s TARGET LINK` the copy source is
resolved relative to LINK's directory. Directories cannot be copied this way
and produce an error; on POSIX hosts the real link calls are used.

```sh
ln data.txt data_copy.txt
ln -s ../config/app.conf current.conf
ln -t /bin tool1 tool2
ln -sf target link
ln -sr /etc/app/config sub/config-link   # -> ../app/config
```

### 35.6.2 `touch` — change file timestamps and create files

```text
touch [-a] [-m] [-c] [-d DATE] [-t STAMP] [-r FILE]
      [--time=atime|access|use|mtime|modify] FILE...
```

Creates an empty file if it does not exist (unless `-c`). `-a` selects only
atime, `-m` only mtime; if neither is given both change. `-d DATE` sets a
specific time: `YYYY-MM-DD [HH:MM[:SS]]` (space or `T`), `MM/DD/YYYY`,
`YYYY/MM/DD`, or `@epoch[.frac]`. `-t STAMP` accepts
`[[CC]YY]MMDDhhmm[.ss]`. `-r FILE` copies the reference file's timestamps:
without `-a`/`-m` both atime and mtime are copied independently, with `-a`
only atime and with `-m` only mtime. `--time=WORD` selects `atime`/`access`/
`use` or `mtime`/`modify`; `-h` is accepted.

**EwokOS note:** the libc `utime()` accepts calls without effect because the
VFS has no timestamp-update protocol. `touch` still creates files and calls
`utime()`; on systems where timestamps are persisted they update normally.

```sh
touch newfile.txt
touch -d '2020-01-02 03:04:05' file.txt
touch -d @1000000000 file.txt
touch -t 202203041122.33 file.txt
touch -r reference.txt target.txt
touch -a -d '2021-05-06 07:08:09' file.txt   # only atime
touch -m --time=mtime file.txt
```

### 35.6.3 `du` — estimate file space usage

```text
du [-a] [-h] [-b] [-k] [-m] [-s] [-c] [-d N] [-B SIZE]
   [-x] [--apparent-size] [--exclude=PATTERN] [FILE...]
```

Walks the tree recursively and sums `st_size` (apparent size; EwokOS VFS does
not expose allocation-block counts). Directory entries contribute their own
`st_size` plus children. Output is in KiB blocks by default
(`ceil(bytes/1024)`). `-a` prints files too, `-s` prints only a total per
argument, `-c` adds a `total` line, `-d N`/`--max-depth=N` limits printed
depth (still sums deeper children), `-b` prints bytes, `-k`/`-m` KiB/MiB,
`-B SIZE` custom block size (`K/M/G/KB/MB/...`), `-h` human units (`B`, `K`,
`M`, `G`, one decimal for KiB+), `--exclude=PATTERN` filters file/subdir
names (`*`, `?`), and `-x` stays on the same device. Missing paths exit 1.

```sh
du -sh /data
du -b -s file.bin
du -a --exclude='*.tmp' project/
du -d 1 -h project/
du -c -b a b
du -B 512 file.bin
```

### 35.6.4 `dd` — convert and copy a file

```text
dd if=FILE of=FILE bs=N ibs=N obs=N count=N skip=N seek=N
   conv=LIST iflag=LIST oflag=LIST status=LEVEL
```

Defaults: stdin/stdout, `ibs=obs=512`. Numbers accept suffixes `c` (1), `w`
(2), `b` (512), `k`/`K`/`KiB` (1024), `KB` (1000), `M`/`MiB`, `MB`, `G`/`GB`,
`T`/`TB`. `count` limits input blocks (or bytes with
`iflag=count_bytes`), `skip` discards input blocks/bytes, `seek` positions the
output. `conv=` supports `notrunc`, `noerror`, `sync` (pad each input block
to `ibs` with NUL), `ucase`, `lcase`, `swab` (swap byte pairs), `excl`
(`O_EXCL`), `fsync`, `fdatasync`, `append`; `iflag=` supports `count_bytes`,
`skip_bytes`, `fullblock`; `oflag=` supports `seek_bytes`, `append` and
`direct` (ignored). `status=none` suppresses all statistics, `status=noxfer`
suppresses only the `bytes copied` line; default statistics go to stderr as
`N+M records in` / `N+M records out`.

Append modes (`conv=append`/`oflag=append`) imply not truncating the output
file. `oflag=seek_bytes` makes `seek` count bytes instead of blocks.

```sh
dd if=image.bin of=out.bin bs=4k
dd if=in of=out bs=1 skip=6 count=5
dd if=in of=out bs=4 count=5 iflag=count_bytes
dd if=in of=out bs=2 skip=3 iflag=skip_bytes
dd if=in of=out bs=16 conv=ucase
dd if=in of=out bs=16 conv=swab
printf 'abc' | dd of=sync.bin bs=5 conv=sync
dd if=in of=existing bs=2 count=2 conv=notrunc
dd if=in of=log bs=2 count=2 oflag=append
```

### 35.6.5 `which` — locate a command in PATH

```text
which [-a] [-s] [--] COMMAND...
```

Searches each `PATH` element (default `/bin:/sbin` when `PATH` is unset) for
an executable non-directory file (`stat` + `access(X_OK)`, with a mode-bit
fallback if `access` reports `ENOSYS`). `-a`/`--all` prints every match;
`-s`/`--silent` prints nothing and only returns status. A command containing
`/` is checked directly and printed as given. Exit status 0 if every command
was found, 1 otherwise.

```sh
which awk sed tar
which -a sh
which -s /bin/ls && echo found
which /usr/bin/env
```

### 35.6.6 `env` — run a program in a modified environment

```text
env [-i|--ignore-environment] [-] [-u NAME]... [-C DIR]
    [NAME=VALUE]... [COMMAND [ARG]...]
```

With no `COMMAND`, prints the resulting environment as `NAME=VALUE` lines
(one per line). `-i` or a leading `-` starts from an empty environment;
`-u NAME`/`--unset=NAME` removes a variable; `-C DIR`/`--chdir=DIR` changes
directory before running the command; leading `NAME=VALUE` arguments replace
or add variables. The command runs via `execvp` after replacing the process
environment, so variable order and duplicates follow the arguments. Exit
status: command's exit status, `127` when the command is not found, `126`
when execution fails otherwise, `125` for `env` option errors or failed
`chdir`.

```sh
env
env FOO=bar BAZ=qux
env -i FOO=bar
env -u FOO
env FOO=hello /bin/sh -c 'echo $FOO'
env -i A=1 /usr/bin/env
env -C /tmp /bin/pwd
env -- A=1 /bin/echo hi
```

## 35.7 Archive and Compression Tools

All five tools link `-lz` (EwokOS zlib) and share `include/ct_zlib.h` and
`include/ct_gzip_impl.h`.

### 35.7.1 `tar` — archive utility

```text
tar -c|-x|-t [-z] [-v] -f ARCHIVE [-C DIR]
    [--strip-components=N] [--exclude=PATTERN] [FILE...]
```

Both GNU-style short clusters (`tar czvf archive.tgz dir`, `tar xzf ...`) and
separate options (`tar -c -z -v -f ...`) are accepted. Archives use POSIX
ustar headers; paths or link targets longer than 100 bytes are stored via GNU
LongLink (`L`/`K`) extension headers. `-z` filters through gzip (created with
zlib); on reading, a gzip magic header is auto-detected even without `-z`.
`-v` prints names (long listing format when combined with `-t`), `-C DIR`
selects the working directory for creation/extraction (archive path is
resolved before the chdir for extraction), `--strip-components=N` removes
leading path components while extracting, `--exclude=PATTERN` skips matching
names during creation (wildcards `*`, `?`), and remaining operands select
members for extraction or listing (exact name or directory prefix). `-f -`
uses stdin/stdout. Extraction rejects absolute paths and `..` components and
returns a non-zero status. On EwokOS, symlink extraction falls back to
copying the target file if symlinks are unavailable.

```sh
tar -czvf backup.tgz -C work .
tar -tzvf backup.tgz
tar -tzf backup.tgz
tar -xzf backup.tgz -C restore --strip-components=1
tar -cf ex.tar --exclude='*.txt' src
tar -cf - src | tar -tf -
tar -xf archive.tar src/sub/file.txt
```

### 35.7.2 `gzip` — compress or expand files

```text
gzip [-c] [-d] [-f] [-k] [-l] [-n|-N] [-q] [-r] [-S SUF]
     [-t] [-v] [-1..-9] [FILE...]
```

Compresses each FILE to FILE+`.gz` (or FILE+`SUF` with `-S`) and removes the
original unless `-k`/`--keep` or `-c`/`--stdout` is used. With no files or
`-`, reads stdin and writes stdout. `-d`/`--decompress` decompresses;
`.gz` is stripped, `.tgz`/`.taz` become `.tar`; `-f`/`--force` overwrites
existing output and allows names already ending in the suffix; `-t` tests
integrity; `-l` prints compressed size, uncompressed size, ratio and name;
`-n` omits the original file name and timestamp from the gzip header; `-r`
recurses directories (for decompress, only files with a matching suffix);
`-q` suppresses warnings; `-v` prints operation details; `-1`…`-9`,
`--fast`, `--best` select compression level (default 6). Concatenated
multi-member gzip streams decompress correctly. Exit status 1 on any failure.

```sh
gzip -k data.log                 # keep original
gzip -9 -c data.log > data.log.gz
gzip -f data.log
gzip -t archive.tar.gz
gzip -l data.log.gz
gzip -r dir/
gzip -n -S .z file.txt
```

### 35.7.3 `gunzip` — decompress gzip files

`gunzip` calls the shared gzip implementation with decompression as the
default mode. It accepts the same options as `gzip`; `-d` is redundant, `-c`
writes stdout, `-k` keeps the compressed file, `-f` overwrites existing
output, `-t` tests, `-l` lists, `-r` recurses and `-S`/`-n`/`-N`/`-q`/`-v`
behave identically.

```sh
gunzip file.gz
gunzip -k file.gz
gunzip -c file.gz | less
gunzip -t archive.tar.gz
gunzip -r backup_dir/
gunzip -S .z file.txt.z
```

### 35.7.4 `zip` — package files into a ZIP archive

```text
zip [-r] [-q] [-v] [-0] [-1..-9] [-j] [-x PATTERN] ARCHIVE.zip FILE...
```

Creates a standard ZIP archive with local file headers, central directory
entries and EOCD. Uses raw DEFLATE (method 8) via zlib; if `-0` is given or
deflate does not reduce the size (or the file is empty), the entry is stored
(method 0). CRC32 is computed for every entry and Unix mode bits are stored
in the external attributes. `-r` recursively adds directories (with
directory entries), `-j` stores basenames only, `-x PATTERN` excludes files
(`*`, `?`), `-q` suppresses the `adding:` messages, `-v` prints method and
sizes, `-0` forces store, `-1`…`-9` select deflate level. Each run creates a
new archive (replacing an existing archive path); there is no incremental
update mode, ZIP64 or encryption.

```sh
zip -r archive.zip src/
zip -q -r archive.zip src/
zip -0 stored.zip a.txt
zip -j flat.zip dir/sub/file.txt
zip -r clean.zip src -x '*.tmp'
zip -v -9 best.zip big.txt
```

### 35.7.5 `unzip` — list, test and extract ZIP archives

```text
unzip [-l] [-t] [-v] [-p] [-d DIR] [-j] [-o] [-n] [-q]
      [-x PATTERN] ARCHIVE.zip [FILE...]
```

Reads ZIP archives (including archives with trailing comments, and those
created by Python `zipfile` or Info-ZIP). Supports stored (0) and deflate (8)
entries with CRC32 verification. `-l` lists length/date/name, `-v` lists
verbose entries (method, compressed size, CRC), `-t` tests every selected
entry and reports `No errors detected...`, `-p` writes extracted contents to
stdout without creating files, `-d DIR` extracts into DIR, `-j` extracts
basenames only, `-o` overwrites existing files, `-n` skips existing files,
`-q` suppresses per-file messages, `-x PATTERN` excludes entries. Remaining
operands select entries by exact name, directory prefix, or `*`/`?`
wildcard. Absolute paths and `..` components are rejected with exit status 1
and are not created. Encrypted entries report an error; compression methods
other than 0 and 8 fail the entry. Unix mode bits from external attributes
are applied on extraction.

```sh
unzip -l archive.zip
unzip -t archive.zip
unzip -q archive.zip -d out
unzip -q -j archive.zip -d flat
unzip -p archive.zip src/a.txt
unzip -q archive.zip 'src/sub/*' -d selected
unzip -q archive.zip -x '*.log' -d filtered
unzip -q -n archive.zip        # keep existing files
```

## 35.8 System-Management Tools

The five EwokOS-specific tools (`free`, `uptime`, `df`, `mount`, `umount`)
use `sys_info_t`, `SYS_GET_SYS_STATE`, `SYS_PROC_GET_CMD`, the VFS mount table
and `DEV_CMD_UMOUNT` from the EwokOS headers. On the host they are compiled
against `tests/shims/`.

### 35.8.1 `free` — display memory usage

```text
free [-b|-k|-m|-g] [-h] [-t] [-s N] [-c N]
     [--kilo|--mega|--giga|--tera] [-w] [-l]
```

Computes memory accounting from `sys_info_t` and `sys_state_t`:

- `total` = kernel core (`kernel_ram` or the reserved prefix) + managed heap
  (`allocable_ram`, clamped to the allocable span).
- `free` = `mem.free + free_1k + mem.kfree` (clamped to total), `used =
  total - free`, `shared = mem.shared`.
- `buff/cache` is always `0`; `available` equals `free`.

Columns are `total used free shared buff/cache available`; a `Swap:` row of
zeros follows `Mem:`. Options: `-b` bytes, `-k` KiB (default), `-m` MiB,
`-g` GiB, `--kilo/--mega/--giga/--tera` decimal powers, `-h` human units
(`B/Ki/Mi/Gi`), `-t` adds a `Total:` row, `-s N` repeats every N seconds,
`-c N` prints N tables (immediate if `-s` is 0/omitted), `-w`/`-l` accepted.

```sh
free
free -m
free -h -t
free -c 2
```

### 35.8.2 `uptime` — tell how long the system has been running

```text
uptime [-p|--pretty] [-s|--since]
```

Reads kernel uptime from `sys_state_t.kernel_usec / 1e6`. Default output is
`HH:MM:SS up ... , 1 user, load average: x, x, x`: duration is shown as
`D days, H:MM`, `H:MM`, or `N min`; the load average is computed from
`sys_info_t.core_idles` as the sum over cores of `1 - idle/1e6` (an
instantaneous approximation, printed for the 1/5/15-minute slots). `-p`
prints `up D days, H hours, M minutes` (seconds appear only when no larger
unit is present), `-s` prints the boot time as `YYYY-MM-DD HH:MM:SS`
(current local time minus uptime).

```sh
uptime
uptime -p
uptime -s
```

### 35.8.3 `df` — report file system usage

```text
df [-a] [-h] [-k|-m|-b] [-i] [-T] [-t TYPE] [--total] [FILE...]
```

Iterates the EwokOS VFS mount table (`vfs_get_mount_by_id`), resolves each
mount root (`vfs_get_by_name`), gets the owning daemon command via
`SYS_PROC_GET_CMD`, and recursively accumulates `st_size` and node counts via
`vfs_kids`, skipping nodes whose `mount_pid` belongs to a nested mount. The
EwokOS VFS exposes no capacity/free-space API, so columns are:

```text
Filesystem                   Used    iused  Mounted on
```

`-h` formats sizes as `K/M/G` (rounded up), `-k`/`-m`/`-b` print block sizes
(1024/1048576/1 bytes, rounded up), `-i` lists `iused` only, `-T` inserts a
`Type` column from the mount descriptor, `-t TYPE` filters by daemon command
or descriptor, `--total` adds a `total` row, `-a` includes non-directory
mounts. FILE operands must exist (`stat`), select the mount whose path is the
longest prefix of the operand, and a missing path exits 1.

```sh
df
df -h
df -b
df -i
df -T
df -t tmpfs
df --total
df /tmp/file.txt
```

### 35.8.4 `mount` — list mounted file systems

```text
mount [-t TYPE]
```

Lists the VFS mount table as:

```text
<mount point>   <pid>   <daemon-command> (<desc>)
```

The command name is the first word of the owning process's command line.
`-t TYPE` keeps entries whose daemon command or descriptor equals TYPE.
Command-line mounting is not implemented: EwokOS filesystems are mounted by
their device daemons, so any operand prints an explanatory error and exits 2.

```sh
mount
mount -t tmpfs
```

### 35.8.5 `umount` — unmount file systems

```text
umount [-l] [-f] MOUNTPOINT...
```

For each mount point, finds the VFS mount entry (trailing slashes normalized)
and sends `DEV_CMD_UMOUNT` (`0x80000001`) to `mnt.pid` using `dev_cntl_by_pid`.
Success prints `<mountpoint>: unmounted`; failure prints `busy or daemon not
responding` and exits 1; a missing mount reports `not mounted`. Multiple
mount points are processed in order; `-l`/`-f` are accepted (the daemon detach
is immediate in this implementation).

```sh
umount /mnt/usb
umount -l /mnt/usb
umount /mnt/a /mnt/b
```

### 35.8.6 `whoami` — print effective user name

```text
whoami [--help] [--version]
```

Prints the name associated with `geteuid()`: first `getpwuid()` from
`/etc/passwd`, then the EwokOS session daemon (`session_get_by_uid`), then
`$USER` / `$LOGNAME`. If no name is found it prints an error to stderr and
exits 1; extra operands exit 2.

```sh
whoami
```

### 35.8.7 `uname` — print system information

```text
uname [-a] [-s] [-n] [-r] [-v] [-m] [-p] [-i] [-o]
```

Fields come from `uname(2)` (which reads `sys_info_t` on EwokOS):

| Option | Field | Value on EwokOS |
| --- | --- | --- |
| `-s` / `--kernel-name` | sysname | `Ewok` |
| `-n` / `--nodename` | nodename | machine name |
| `-r` / `--kernel-release` | release | `0.01` |
| `-v` / `--kernel-version` | version | architecture string |
| `-m` / `--machine` | machine | architecture string |
| `-p` / `--processor` | processor | architecture string |
| `-i` / `--hardware-platform` | hardware platform | `unknown` |
| `-o` / `--operating-system` | operating system | `EwokOS` |

Multiple options print their fields in the order above, space separated; `-a`
selects all; no options defaults to `-s`.

```sh
uname
uname -snr
uname -m
uname -a
uname -o
```

### 35.8.8 `date` — print or set the system date and time

```text
date [-u] [-d STRING] [-r FILE] [-s STRING] [-R]
     [-I[FMT]|--iso-8601[=FMT]] [--rfc-3339=FMT] [+FORMAT]
```

Default output is `%a %b %e %H:%M:%S %Z %Y` (for example `Thu Jan  1
00:00:00 UTC 1970`). `-u` uses UTC (`gmtime`); otherwise local time is
`localtime` (honouring EwokOS libc's simple `TZ` support). `+FORMAT` selects
a custom format; `-R`/`--rfc-email` uses RFC 5322; `-I[FMT]` /
`--iso-8601[=FMT]` supports `date`, `hours`, `minutes`, `seconds`, `ns`;
`--rfc-3339=FMT` supports `date`, `seconds`, `ns`.

Date sources: `-d STRING` / `--date=STRING` parses a time, `-r FILE` /
`--reference=FILE` uses the file's mtime, and `-s STRING` / `--set=STRING`
attempts to set the system clock (on EwokOS `clock_settime` returns `ENOSYS`,
so this reports `cannot set date` and exits 1). `-d` accepts:

- `@epoch[.frac]` — seconds since 1970-01-01 UTC (can set nanoseconds for `%N`);
- `now`, `today`, `yesterday`, `tomorrow`;
- relative values: `2 days ago`, `+1 hour`, `3 minutes`, units `s/sec/second(s)`,
  `min/minute(s)`, `h/hr/hour(s)`, `d/day(s)`, `w/week(s)`, `month(s)` (30d),
  `year(s)` (365d);
- `HH:MM[:SS]` — today at that local time;
- ISO-like `YYYY-MM-DD[ T]HH:MM[:SS][.frac]`, `MM/DD/YYYY`, `YYYY/MM/DD`,
  optionally followed by `Z`, `UTC`, `GMT` or `±HH[:MM]` timezone offset.

Custom format directives: `%a %A %b %B %h %d %e %H %k %I %l %M %S %p %P %j %u
%w %m %y %Y %C %s %N %z %:z %Z %F %T %R %D %X %x %c %n %t %%`. `%N` prints
nine-digit nanoseconds (from `clock_gettime` for current time, otherwise
zeros), `%s` prints epoch seconds, `%z`/`%:z` compute the local UTC offset
from `localtime` vs UTC, `%Z` prints the timezone name (`UTC` for `-u`).
Unknown directives are emitted literally.

```sh
date
date -u '+%Y-%m-%d %H:%M:%S'
date -u -d @0
date -u -d '2020-01-02 03:04:05' '+%s'
date -u -d '2020-01-02T03:04:05+02:00' '+%s'
date -u -d 'yesterday' '+%F'
date -R
date -Iseconds
date --iso-8601=minutes
date --rfc-3339=ns
date -r somefile '+%s'
date -u -d @0 '+%N %z %:z %Z'
```

## 35.9 Testing and Verification

The project includes a host-side functional suite at
[`projects/clitools/tests/run_tests.py`](../../projects/clitools/tests/run_tests.py)
with 153 tests covering all 33 tools:

- option parsing, output formats, binary-safe streams and exit codes;
- pipelines/quoting for `xargs`, PTY interaction for `less` (paging, search,
  initial position, `-F`);
- `sed` regex/substitution/in-place/backup; `awk` language features;
  `bc` arithmetic, bases, control flow and recursion;
- archive interoperability with Python `tarfile`/`gzip`/`zipfile`, CRC and
  corruption detection, unsupported compression methods, and path-traversal
  rejection for `tar`/`unzip`;
- `free`, `uptime`, `df`, `mount`, `umount` against `tests/shims/` — a small
  mock of `sys_info_t`/`sys_state_t`/VFS mount table/daemons;
- a compile check that fails on any compiler warning.

Run it with:

```sh
make -C projects/clitools test
# or
python3 projects/clitools/tests/run_tests.py
```

The EwokOS AArch64 build is verified separately (0 warnings):

```sh
make -C projects/clitools ARCH=aarch64 HW=virt -j8
```

The host suite exercises system-tool logic through the shims; full EwokOS
runtime integration (booting a QEMU image containing `/bin/<tool>`) remains
the end-to-end platform check.

## 35.10 Practical Recipes

```sh
# Count repeated log prefixes
sed -n 's/^ERROR //p' app.log | sort | uniq -c | sort -nr

# Sum a column of integers
awk '{sum += $1} END {print sum}' numbers.txt

# Convert CSV to pipe-delimited output
awk -F, 'BEGIN{OFS="|"} {$1=$1; print}' data.csv

# Format a table with printf
printf '%-12s %6s\n' NAME COUNT

# Compress, archive and restore a directory
tar -czf backup.tgz -C work .
tar -tzvf backup.tgz
tar -xzf backup.tgz -C restore

# Create and inspect a ZIP without leaving the shell
zip -q -r out.zip src/
unzip -l out.zip
unzip -t out.zip
unzip -q out.zip -d out/

# Pipe/redirect a small HTTP-like test file through helpers
printf 'a=1\nb=2\n' | tee settings.txt | cut -d= -f2

# Inspect memory and mounts on EwokOS
free -h -t
df -h -T
mount
```

## 35.11 Summary

`clitools` gives EwokOS a complete, self-contained core of everyday
command-line utilities. Every tool is a small C99 subproject built by the
shared `tool.mk`, all binaries fit the existing `rootfs/bin` staging flow,
and the suite of 153 host tests keeps the implementations honest. The design
also shows the microkernel philosophy in miniature: where EwokOS does not
have a Linux kernel facility (links, capacity queries, clock setting), the
tools say so clearly and provide the safest useful behaviour rather than
pretending the facility exists.
