# 35. clitools：EwokOS 的 Linux 兼容命令行工具集

> 语言: [English](35-clitools.md) | **中文**

`clitools` 是 [`projects/clitools/`](../../projects/clitools/) 下的独立工具项目，
为 EwokOS 提供 33 个熟悉的 Linux/POSIX 命令行工具。它刻意放在系统树之外：
不修改 `system/basic/bin` 中的原有命令，也不改动内核；每个工具都是
`tools/<name>/` 下的独立子项目，可以单独构建、审查和测试。

所有工具都是面向 EwokOS libc 的紧凑 C99 原始实现，在可行范围内遵循
GNU/POSIX 的命令形式、选项、stdout/stderr 约定和退出码；对于 EwokOS 的
能力边界，工具会明确处理并在下文说明。归档压缩类工具复用 EwokOS 的 zlib
（`libz`），其余工具没有外部依赖。

**→ [clitools README](../../projects/clitools/README.md)** —— 完整的构建说明、
工具参考与贡献指南。

## 35.1 设计目标与范围

| 目标 | 实现方式 |
| --- | --- |
| 不入侵系统树 | 全部代码位于 `projects/clitools/`；`system/basic/bin` 与内核保持不变。 |
| 独立子项目 | 每个工具一个 `tools/<name>/` 目录，各自 `Makefile` 引入公共 `tool.mk`。 |
| Linux 兼容命令行 | 对支持的子集沿用 GNU/POSIX 命令名、选项习惯、stdin/stdout 行为和退出码。 |
| EwokOS 原生 | 用 EwokOS AArch64 SDK 构建，仅链接已暂存库（`libewoksys`、`libc`、`libgloss`、`libopenlibm`，归档工具另加 `libz`）。 |
| 可组合 | 与 EwokOS shell 的管道 `|`、重定向 `>`/`>>` 和 `PATH` 查找配合工作。 |
| 可测试 | 宿主端测试套件可本地编译全部工具，系统相关工具使用模拟 EwokOS 头文件。 |

33 个工具分为四类：

| 分类 | 工具 |
| --- | --- |
| 文本处理（14） | `tee` `comm` `uniq` `cut` `tr` `printf` `expr` `sort` `diff` `xargs` `less` `sed` `awk` `bc` |
| 文件操作（6） | `ln` `touch` `du` `dd` `which` `env` |
| 归档压缩（5） | `tar` `gzip` `gunzip` `zip` `unzip` |
| 系统管理（8） | `free` `uptime` `df` `mount` `umount` `whoami` `uname` `date` |

## 35.2 架构与源码结构

```text
projects/clitools/
├── Makefile            # 顶层构建与 `make test`
├── tool.mk             # 单工具公共构建规则
├── include/
│   ├── clitools.h      # ct_xmalloc、ct_readline、ct_chomp、CtBuf 等公共辅助
│   ├── ct_zlib.h       # 基于 zlib 的内存/流式 deflate & inflate
│   └── ct_gzip_impl.h  # gzip/gunzip 共用命令实现
├── tools/
│   ├── Makefile        # DIRS = 33 个工具列表
│   └── <name>/         # 每个工具一个 Makefile + <name>.c
├── tests/
│   ├── run_tests.py    # 153 个宿主端功能测试
│   └── shims/          # EwokOS sysinfo/VFS 模拟头与桩实现
├── docs/wiki/          # 指向本章的说明
└── README.md           # 完整工具参考
```

关键部件：

- **`include/clitools.h`** —— 公共可移植辅助层：带检查的内存分配
  （`ct_xmalloc`、`ct_xcalloc`、`ct_xrealloc`、`ct_xstrdup`、`ct_xstrndup`）、
  `ct_readline()`（返回包含换行符的一行，EwokOS libc 没有 `getline`）、
  `ct_chomp()`，以及可增长的 `CtBuf` 字节缓冲和追加函数。
- **`include/ct_zlib.h`** —— 基于已暂存 zlib（`libz`）的压缩/解压辅助：
  内存版（`ct_z_deflate_buf`、`ct_z_inflate_buf`）与流式版
  （`ct_z_deflate_stream`、`ct_z_inflate_stream`）。windowBits 选择裸
  DEFLATE（`-15`，用于 ZIP 条目）、zlib 包装（`15`）或 gzip 包装（`31`）；
  解压可处理多个串联成员。
- **`include/ct_gzip_impl.h`** —— 完整的 `gzip`/`gunzip` 命令逻辑
  （`ct_gzip_main`）；`tools/gzip/gzip.c` 与 `tools/gunzip/gunzip.c` 只是
  选择默认压缩/解压模式与程序名的薄封装。
- **`tool.mk`** —— 引入 `../../make.inc`（projects 构建系统），按 EwokOS SDK
  编译参数（`-std=c99 -Wall -Wextra`）编译，将 `$(EXTRA_LIBS)` 与
  `$(EWOK_LIBC)` 链接为 `$(SDK_DIR)/rootfs/bin/<TASK>`。可选变量：
  `TASK`、`TOOL_SRCS`、`TOOL_OBJS`、`TOOL_SUBDIR`（`bin` 或 `sbin`）、
  `EXTRA_LIBS`（归档工具用 `-lz`）、`EXTRA_CFLAGS`、`EXTRA_DEPS`。

### 添加新工具

1. 在 `tools/<name>/<name>.c` 编写源码。
2. 添加 `tools/<name>/Makefile`：

   ```make
   TASK = <name>
   include ../../tool.mk
   ```

3. 在 `tools/Makefile` 的 `DIRS` 中加入 `<name>`。
4. 在 `tests/run_tests.py` 中补充测试，执行宿主测试与 AArch64 交叉构建。

## 35.3 构建、安装与运行

先构建 EwokOS 系统 SDK，使头文件、`libewoksys` 和 `libz` 就绪：

```sh
make -C porting.qemu/system ARCH=aarch64 x -j8
```

构建全部工具：

```sh
make -C projects/clitools ARCH=aarch64 HW=virt -j8
# 或在 projects/ 目录下：
make -C projects clitools ARCH=aarch64 HW=virt
```

产物安装到 `system/build_aarch64/virt/rootfs/bin/`（33 个可执行文件）：

```text
awk  bc  comm  cut  date  dd  df  diff  du  env  expr  free
gunzip  gzip  less  ln  mount  printf  sed  sort  tar  tee
touch  tr  umount  uname  uniq  unzip  uptime  which  whoami
xargs  zip
```

重新生成根文件系统镜像后，EwokOS 中即可在 `/bin/` 下使用这些工具，shell 与
GUI `xterm` 中都可直接运行：

```sh
/bin/date -u '+%Y-%m-%d %H:%M:%S'
/bin/sort -n numbers.txt | /bin/uniq -c
/bin/tar -czf backup.tgz -C /data .
/bin/unzip -l archive.zip
```

清理与测试：

```sh
make -C projects/clitools clean
make -C projects/clitools test
python3 projects/clitools/tests/run_tests.py
```

## 35.4 EwokOS 兼容性说明

EwokOS 是微内核，拥有用户态 VFS 而没有 Linux 内核。因此少数操作有明确的
文档化行为：

| 领域 | 行为 |
| --- | --- |
| 硬/软链接（`ln`） | EwokOS VFS 没有链接，`link()`/`symlink()` 返回 `ENOSYS`。`ln` 会退化为复制普通文件；`ln -s` 先按链接所在目录解析目标再复制。POSIX 宿主上使用真正的链接调用。 |
| `tar`/`unzip` 中的符号链接 | Linux 上创建的归档可能包含符号链接。解压时 `tar` 会先尝试 `symlink()`，不支持时（EwokOS）若目标存在则复制目标文件；`unzip` 不会重建符号链接，而是把符号链接条目当作普通文件（内容为链接目标字符串）解出。 |
| 时间戳（`touch`） | EwokOS libc 的 `utime()` 接受调用但不生效，因为 VFS 没有时间戳更新协议。`touch` 仍可创建文件；在会持久化时间戳的系统上正常更新时间。 |
| 磁盘容量（`df`） | VFS 没有总容量/剩余空间查询接口，因此 `df` 报告 `Used` 字节数和 `iused` 节点数（通过 `vfs_kids` 遍历）。`-h`、`-k`、`-m`、`-b`、`-i`、`-T`、`--total`、路径与类型过滤均可正常工作。 |
| mount / umount | `mount` 遍历 VFS 挂载表；文件系统由设备 daemon 完成挂载。`umount` 查找挂载点并向所属 daemon 发送 `DEV_CMD_UMOUNT`。 |
| 设置时钟（`date -s`） | 内核没有设置时钟接口（`clock_settime`/`settimeofday` 返回 `ENOSYS`）；`-s` 会明确报错。显示、解析、`-d`、`-r`、`-u`、ISO/RFC 格式和 `+FORMAT` 均可用。 |
| `TZ` / 时间转换 | EwokOS libc 实现简单的 POSIX `TZ` 偏移；`date` 通过 `localtime` 与 UTC 的差值计算 `%z`/`%:z`。 |
| `awk` / `bc` | 紧凑解释器而非完整 GNU 替代品；支持子集见 §35.5.13、§35.5.14 与源码头注释。 |
| 归档格式 | `tar`：ustar + GNU LongLink；`gzip`：标准 gzip 流（支持多成员解压）；`zip`：deflate（方法 8）/stored（方法 0）、CRC32，不支持 ZIP64 与加密；`unzip`：仅支持方法 0/8。 |
| 非终端下的 `less` | stdin/stdout 非 TTY 时 `less` 直接原样输出（指定 `-N` 时加行号），便于脚本和管道使用。 |

## 35.5 文本处理工具

### 35.5.1 `tee` —— 同时写入文件和标准输出

```text
tee [-a|--append] [-i|--ignore-interrupts] [FILE...]
```

从 stdin 读到 EOF，把每个字节原样写入 stdout 和每个指定文件。`-a` 追加写
而不是截断；`-i` 在复制期间忽略 `SIGINT`。支持二进制数据与任意多个输出文件；
不给文件时就是 stdin→stdout 的透明复制。

```sh
# 查看构建输出的同时保存日志
make 2>&1 | tee build.log

# 追加到已有日志
printf 'step 2\n' | tee -a build.log

# 同时写两个文件
printf 'hello\n' | tee copy1 copy2
```

### 35.5.2 `comm` —— 逐行比较两个已排序文件

```text
comm [-1] [-2] [-3] [--output-delimiter=STR] FILE1 FILE2
```

两个输入必须按相同顺序排序。输出最多三列，默认以 TAB 分隔：第 1 列仅出现在
FILE1，第 2 列仅出现在 FILE2，第 3 列是两者共有行。`-1`、`-2`、`-3` 分别
隐藏对应列；`--output-delimiter=STR`（或分写参数）替换列分隔符。文件缺失时
返回非零。

```sh
comm -12 sorted_a sorted_b   # 只输出共有行
comm -13 sorted_a sorted_b   # 只输出 FILE1 独有行
comm -23 sorted_a sorted_b   # 只输出 FILE2 独有行
comm -3 sorted_a sorted_b    # 并排显示差异
comm --output-delimiter='|' a b
```

### 35.5.3 `uniq` —— 过滤相邻重复行

```text
uniq [-c] [-d] [-D] [-u] [-i] [-f N] [-s N] [-w N] [INPUT [OUTPUT]]
```

只比较相邻行（通常与 `sort` 配合）。`-c` 在每行前加重复次数（`%7d` 宽度），
`-d` 每组重复行只输出一次，`-D` 输出重复组的全部行，`-u` 只输出不重复行，
`-i` 忽略大小写。`-f N` 比较前跳过前 N 个以空白分隔的字段，`-s N` 跳过前 N
个字符，`-w N` 最多比较 N 个字符。给定 `INPUT` 读取该文件；给定第二个
`OUTPUT` 参数时结果写入该文件而不是 stdout。

```sh
sort access.log | uniq -c | sort -nr
uniq -i names.txt
uniq -f 1 records.txt        # 忽略第一字段后比较
uniq input.txt output.txt    # 写入 output.txt
```

### 35.5.4 `cut` —— 提取每行的部分内容

```text
cut -b LIST | -c LIST | -f LIST [-d DELIM] [-s]
    [--complement] [--output-delimiter=STR] [FILE...]
```

`-b` 选字节、`-c` 选字符、`-f` 选按分隔符切分的字段。`LIST` 使用 1 起始位置，
支持 `N`、`N-M`、`N-`、`-M`，用逗号组合（如 `1,3-5,8-`）。`-d` 指定字段
分隔符（默认 TAB；支持 `-d '\t'`）；`-s` 隐藏不含分隔符的行；`--complement`
取补集；`--output-delimiter=STR` 指定输出中字段之间的分隔符。

```sh
cut -c1-8 file.txt
cut -b2,4 file.txt
cut -d: -f1,3 /etc/passwd
cut -d: -f1 --complement --output-delimiter=, data
cut -d: -s -f2 file.txt      # 跳过不含 ':' 的行
```

### 35.5.5 `tr` —— 字符转换、删除与压缩

```text
tr [-c|-C] [-d] [-s] [-t] SET1 [SET2]
```

从 stdin 读取并写出转换后的字节。字符集语法支持范围（`a-z`）、POSIX 字符类
（`[:alpha:]`、`[:digit:]`、`[:lower:]`、`[:upper:]`、`[:space:]` 等）、
C 转义（`\n`、`\t`、`\r`、八进制 `\101`）和重复字符（`[x*3]`）。`-d` 删除
SET1 中的字符；`-s` 把连续重复字符压缩为一个；`-c`/`-C` 取 SET1 的补集；
`-t` 把 SET1 截断到与 SET2 等长（默认转换会把 SET2 最后一个字符扩展到与
SET1 等长）。

```sh
tr a-z A-Z < input.txt
tr -d '[:digit:]' < mixed.txt
tr -s ' ' < spaced.txt
tr '\n' ' ' < lines.txt
tr -t abc x < abc.txt       # xbc
tr -c a-z '*' < letters_digits.txt
```

### 35.5.6 `printf` —— 格式化输出

```text
printf FORMAT [ARGUMENT...]
```

参数多于格式所需时循环复用 FORMAT。格式中的转义包括 `\n \t \r \\ \" \a \b
\f \v`、八进制 `\NNN` 与十六进制 `\xHH`。支持转换：`%s`、`%b`（参数中的
反斜杠转义会被解释）、`%c`（字符；数字参数或字符串首字符）、`%d`/`%i`
（有符号整数）、`%u %o %x %X`、`%f %F %e %E %g %G` 和 `%%`。支持标志
`- + 空格 # 0`、字段宽度、精度以及 `*`（从参数读取宽度/精度）。缺少参数时
数字按 0、字符串按空处理。

```sh
printf '%s\n' hello
printf '%05d %.2f [%s]\n' 7 3.14159 hi
printf '%*d|%-5s|\n' 4 9 hi
printf '%b\n' 'line1\nline2'
printf '%x %X %o %c\n' 255 255 8 65
```

注意 `%c` 遵循外部 `printf` 命令约定：`printf '%c' 65` 输出 `6`（参数字符串
`65` 的首字符）。

### 35.5.7 `expr` —— 表达式求值

```text
expr EXPRESSION
```

整数算术：`+ - * / %`，支持括号和一元的 `-`（算术操作数必须是整数）。比较
`< <= = == != >= >` 返回 `1`/`0`；`&` 在两侧都为真时返回左值否则返回 `0`；
`|` 在左值为真时返回左值否则返回右值。字符串函数：`length STRING`、
`index STRING CHARS`、`substr STRING POS LEN`，以及正则匹配
`match STRING REGEXP` 或中缀 `STRING : REGEXP`（POSIX 基本正则；结果为
匹配长度，若正则包含 `\(...\)` 则返回第一个分组的长度）。

退出码：结果非零/非空返回 `0`，结果为零/空返回 `1`；语法错误、算术操作数
非整数或除零返回 `2`。

```sh
expr 2 + 3 '*' 4
expr 7 / 2
expr 3 '>' 2
expr length "$text"
expr substr abcdef 2 3
expr abc123 : '[0-9][0-9]*'     # 3
expr 'abc123' : 'a\(b\)c'       # 1（第一个分组长度）
```

### 35.5.8 `sort` —— 排序文本行

```text
sort [-b] [-d] [-f] [-i] [-n] [-r] [-u] [-s] [-z] [-c|-C]
     [-k KEYDEF] [-t CHAR] [-m] [-o FILE] [FILE...]
```

选项：`-n` 数值比较，`-r` 逆序，`-u` 去重，`-f` 忽略大小写，`-b` 忽略前导
空白，`-d` 字典序（只考虑空白和字母数字），`-i` 忽略不可打印字符，`-s` 稳定
排序（关闭整行最后比较），`-z` 以 NUL 分隔输入输出，`-c`/`-C` 只检查是否已
排序（未排序退出 1），`-m` 合并已排序文件，`-o FILE` 写入文件，`-t CHAR`
指定字段分隔符，`-k F[.C][,F2[.C2]][flags]` 定义排序键（`n`、`r`、`f`、
`b`、`d`、`i`）。

```sh
sort features.txt
sort -r -n numbers.txt
sort -t: -k2,2n data.txt
sort -t: -k1,1r -k2,2n data.txt
sort -u names.txt -o sorted.txt
sort -c sorted.txt && echo "already sorted"
sort -m part1 part2
```

### 35.5.9 `diff` —— 按行比较文件

```text
diff [-i] [-w] [-b] [-B] [-q] [-s] [-u|-U NUM] [-c|-C NUM]
     [--label=LABEL] FILE1 FILE2
```

默认输出普通 `aNbM` / `c` / `d` 格式。`-u`/`-U N` 与 `-c`/`-C N` 选择统一
或上下文格式及上下文行数。`-i` 忽略大小写，`-w` 忽略所有空白，`-b` 把连续
空白视为等价，`-B` 忽略仅空白行的变化，`-q` 只输出不同提示，`-s` 在相同时
输出提示，`--label=NAME` 替换 `---`/`+++` 或 `***`/`---` 中的文件名。

退出码：`0` 相同，`1` 有差异，`2` 出错（无法读取文件或参数错误）。

```sh
diff old.txt new.txt
diff -u old.conf new.conf
diff -U 1 a b
diff -c a b
diff -q a b
diff -i -w file1 file2
diff -u --label old --label new a b
```

### 35.5.10 `xargs` —— 从输入构造并执行命令行

```text
xargs [-0] [-d DELIM] [-n MAX-ARGS] [-L MAX-LINES] [-I REPL]
      [-i[REPL]] [-r] [-t] [-s MAX-CHARS] [COMMAND [INITIAL-ARGS]...]
```

默认命令为 `echo`。未使用 `-0`/`-d`/`-L`/`-I` 时，按类 shell 引用规则
（单引号、双引号、反斜杠）把输入切成 token。`-0` 按 NUL 分隔；`-d CHAR`
自定义分隔符（支持 `-d '\n'`、`-d '\t'`、`-d '\0'`）；`-n` 限制每次调用的
参数个数；`-L` 限制每次调用的非空输入行数；`-I R` 把初始参数中的 `R`
替换为每个输入行（一行一个 item，去掉首尾空白；`-i` 默认占位符 `{}`）；
`-r` 输入为空时不执行；`-t` 向 stderr 打印执行的命令；`-s` 限制命令行长度。

退出码：命令未找到返回 `127`，任意一次调用非零返回 `123`，否则 `0`。

```sh
printf 'a b c d\n' | xargs -n 2 /bin/echo
printf 'one two\nthree four\n' | xargs -I{} echo 'item={}'
printf 'a b\0c\0' | xargs -0 /bin/echo
printf 'x,y,z' | xargs -d, /bin/echo
# token 模式下输入 `"a b" 'c d'` 会得到两个带空格参数
```

### 35.5.11 `less` —— 终端分页查看器

```text
less [-N] [-S] [-R] [-X] [-F] [-i] [+/PATTERN] [+N|+G] [FILE...]
```

当 stdin/stdout 不是终端时，`less` 直接原样输出所有行（指定 `-N` 时加行号），
适合管道和测试脚本。在终端中将 tty 切到原始模式并逐页显示。选项：`-N` 显示
行号，`-S` 把过长行截断到终端宽度，`-R` 原样输出控制字符（兼容接受），
`-X` 不使用终端初始化/还原转义（兼容接受），`-F` 内容不超过一屏时立即退出，
`-i` 搜索忽略大小写，`+/PATTERN` 初始跳到首个匹配行，`+N` 从第 N 行开始，
`+G` 从末尾开始。`LINES`、`COLUMNS` 环境变量可覆盖页面大小（默认 24×80）。

交互按键：空格/`f` 下一页，`b` 上一页，`d`/`u` 半页，`j`/`k` 或上下方向键
移动一行，`g`/`G` 首/尾，`/pattern` 搜索，`n` 下一个匹配，`q` 退出。

```sh
less README.md
less -N +/ERROR server.log
less +G -i notes.txt
less -F short.txt        # 一屏能放下时自动退出
```

### 35.5.12 `sed` —— 流编辑器

```text
sed [-n] [-e SCRIPT]... [-f FILE]... [-E|-r] [-i[SUFFIX]]
    [SCRIPT] [FILE...]
```

地址：行号、`$`（最后一行）、`/regex/`、`first,second` 范围以及 `!` 取反。
命令：

- `s/re/rep/flags` —— 替换；标志 `g`（全部匹配）、`p`（替换成功时打印）、
  `I`/`i`（忽略大小写）、数字 N（替换第 N 个匹配）。替换文本支持 `&`（整个
  匹配）、`\1`–`\9`（分组）、`\n \t \r`。
- `p` 打印，`d` 删除，`q`/`Q` 退出（可带退出码数字），`n` 打印后读取下一行，
  `N` 追加下一行，`=` 打印行号。
- 保持空间：`h H g G x`。
- `a TEXT` / `i TEXT` / `c TEXT` 追加/插入/替换行。
- `y/src/dst/` 字符转换；`r FILE` 读取文件内容到输出；`w FILE` 把模式空间
  写入文件。
- 标签/分支（`:`、`b`、`t`）可被解析，但不作为循环执行。

选项：`-n`/`--quiet`/`--silent` 关闭自动打印；`-e`/`--expression` 追加脚本
片段；`-f`/`--file` 从文件读取脚本；`-E`/`-r` 使用扩展正则；`-i[SUFFIX]`
原地修改文件，给出后缀时把原文件备份为 `FILE+SUFFIX`。正则中的 `\n`、`\t`、
`\r` 转义会被转换为真实字符参与匹配。

```sh
sed 's/foo/bar/' file.txt
sed 's/o/0/g' file.txt
sed -n '2,4p' file.txt
sed -E 's/([a-z]+) ([a-z]+)/\2 \1/' names.txt
sed -i.bak 's/old/new/g' config.txt
sed '2i HEADER' file.txt
sed -n '/BEGIN/,/END/p' file.txt
```

### 35.5.13 `awk` —— 模式扫描与处理语言

```text
awk [-F FS] [-v var=value]... [-f progfile | 'program'] [file ...]
```

支持的语言子集：

- **记录与字段**：`$0`、`$1`…`$NF`、`NF`、`NR`、`FNR`、`FILENAME`、`FS`、
  `OFS`、`ORS`、`SUBSEP`、`RSTART`、`RLENGTH`；给字段或 `NF` 赋值会按 `OFS`
  重建 `$0`。
- **规则**：`BEGIN { ... }`、`END { ... }`、`pattern { action }`、正则模式
  `/re/`、范围模式 `/start/,/end/`，以及只有模式没有动作（默认 `print $0`）。
  只有 `BEGIN`/`END` 规则的程序不会读取输入。
- **表达式**：`+ - * / % ^`、比较、`&& || !`、`~`/`!~` 正则匹配、字符串拼接、
  赋值与 `+= -= *= /= %= ^=`、`++`/`--`、三元 `?:`、数组下标、`in`。
- **控制流与函数**：`if`/`else`、`while`、`do … while`、`for(;;)`、
  `for (k in array)`、`break`、`continue`、`next`、`exit`、`return`；用户
  `function`（支持递归）。
- **输入输出**：`print`、`printf`，重定向 `> file` 与 `>> file`。
- **内建函数**：`length`、`substr`、`index`、`split`、`sub`、`gsub`、`match`、
  `sprintf`、`toupper`、`tolower`、`int`、`sqrt`、`exp`、`log`、`sin`、`cos`、
  `atan2`、`rand`、`srand`。

实现刻意保持紧凑：数字为双精度，不支持 `getline`、管道重定向、`nextfile`；
输入文件缺失或语法错误退出码为 2。`-F` 设置 `FS`，`-v name=value` 在
`BEGIN` 前赋值，`-f file` 从文件读取程序。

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

### 35.5.14 `bc` —— 计算器语言

```text
bc [-l] [--help] [--version] [file ...]
```

从文件或 stdin 读取表达式/语句并求值。`-l` 被接受（数学辅助函数始终可用）。
语言支持：

- 算术 `+ - * / % ^`、一元 `-`、括号、比较、`&& || !`、赋值与复合赋值、
  `++`/`--`、变量与数组 `a[index]`。
- 特殊变量 `scale`（保留的小数位数）、`ibase`（输入进制 2–16，接受大写
  `A`–`F` 数字）、`obase`（输出进制 2–16）、`last`（上一个打印的表达式值）。
- 控制流：`if`/`else`、`while`、`for`、`break`、`continue`、`quit`、
  `return`；`define name(params) { ... }` 定义递归函数。
- 语句：`print expr[, expr]...`（字符串和数字原样输出，不自动换行）、表达式
  语句、`"字符串"` 值；支持 `/* ... */` 与 `#` 注释。
- 内建：`sqrt(x)`、`length(x)`（数字位数/字符串长度）、`scale(x)`、`read()`。

输出约定遵循 bc：赋值语句不打印，其他顶层表达式打印并换行；小数前省略前导 0
（`.50`）；`x++` 打印旧值，`++x` 打印新值；按当前 `scale` 截断（例如
`scale=0; 1.5*1.5` → `2.2`）。算术基于 double，不是任意精度；除零输出运行时
错误。语法错误退出非零，`quit` 停止处理后续输入。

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

## 35.6 文件操作工具

### 35.6.1 `ln` —— 创建文件链接

```text
ln [-s] [-f] [-v] [-n] [-T] [-r] [-t DIR] TARGET... [LINK_NAME|DIRECTORY]
```

`-s` 创建符号链接（默认硬链接），`-f` 先删除已存在的目标，`-v` 输出
`'link' -> 'target'`，`-t DIR` 把链接放到目录 DIR，`-T` 即使目标是目录也把
它当作普通文件名，`-r`（配合 `-s`）计算相对于链接所在目录的目标路径，`-n`
为兼容而接受。单目标时链接名默认为当前目录下的目标基名；多目标或目标是已有
目录时链接创建在目标目录内。

**EwokOS 回退行为**：EwokOS VFS 没有链接，`link()`/`symlink()` 返回
`ENOSYS`。`ln` 检测到后改为复制普通文件，使依赖 `ln` 的脚本仍可使用：
`ln -s TARGET LINK` 的复制源按 LINK 所在目录解析。目录无法这样复制，会报错；
POSIX 宿主上使用真正的链接调用。

```sh
ln data.txt data_copy.txt
ln -s ../config/app.conf current.conf
ln -t /bin tool1 tool2
ln -sf target link
ln -sr /etc/app/config sub/config-link   # -> ../app/config
```

### 35.6.2 `touch` —— 修改文件时间戳与创建文件

```text
touch [-a] [-m] [-c] [-d DATE] [-t STAMP] [-r FILE]
      [--time=atime|access|use|mtime|modify] FILE...
```

文件不存在时创建空文件（`-c` 不创建）。`-a` 只改 atime，`-m` 只改 mtime；
二者都未指定时同时修改。`-d DATE` 设置指定时间：`YYYY-MM-DD [HH:MM[:SS]]`
（空格或 `T`）、`MM/DD/YYYY`、`YYYY/MM/DD`，或 `@epoch[.frac]`。
`-t STAMP` 接受 `[[CC]YY]MMDDhhmm[.ss]`。`-r FILE` 复制参考文件的时间：
不带 `-a`/`-m` 时分别复制 atime 和 mtime，带 `-a` 只复制 atime，带 `-m` 只
复制 mtime。`--time=WORD` 选择 `atime`/`access`/`use` 或
`mtime`/`modify`；`-h` 兼容接受。

**EwokOS 说明**：libc 的 `utime()` 接受调用但不生效，因为 VFS 没有时间戳
更新协议。`touch` 仍会创建文件并调用 `utime()`；在持久化时间戳的系统上
正常更新时间。

```sh
touch newfile.txt
touch -d '2020-01-02 03:04:05' file.txt
touch -d @1000000000 file.txt
touch -t 202203041122.33 file.txt
touch -r reference.txt target.txt
touch -a -d '2021-05-06 07:08:09' file.txt   # 只改 atime
touch -m --time=mtime file.txt
```

### 35.6.3 `du` —— 估算文件空间使用

```text
du [-a] [-h] [-b] [-k] [-m] [-s] [-c] [-d N] [-B SIZE]
   [-x] [--apparent-size] [--exclude=PATTERN] [FILE...]
```

递归遍历目录树，累加 `st_size`（表观大小；EwokOS VFS 不暴露分配块计数）。
目录自身 `st_size` 加上子项。默认以 KiB 块输出（`ceil(bytes/1024)`）。`-a`
同时输出文件，`-s` 每个参数只输出总计，`-c` 追加 `total` 行，`-d N` /
`--max-depth=N` 限制打印深度（仍继续累加更深子项），`-b` 输出字节，`-k`/`-m`
输出 KiB/MiB，`-B SIZE` 自定义块大小（`K/M/G/KB/MB/...`），`-h` 人类可读
（`B/K/M/G`，KiB 以上保留一位小数），`--exclude=PATTERN` 过滤文件/子目录名
（`*`、`?`），`-x` 不跨设备。路径不存在返回 1。

```sh
du -sh /data
du -b -s file.bin
du -a --exclude='*.tmp' project/
du -d 1 -h project/
du -c -b a b
du -B 512 file.bin
```

### 35.6.4 `dd` —— 转换并复制文件

```text
dd if=FILE of=FILE bs=N ibs=N obs=N count=N skip=N seek=N
   conv=LIST iflag=LIST oflag=LIST status=LEVEL
```

默认 stdin/stdout、`ibs=obs=512`。数字支持后缀 `c`（1）、`w`（2）、`b`
（512）、`k`/`K`/`KiB`（1024）、`KB`（1000）、`M`/`MiB`、`MB`、`G`/`GB`、
`T`/`TB`。`count` 限制输入块数（配合 `iflag=count_bytes` 则为字节数），
`skip` 丢弃输入的块/字节，`seek` 定位输出。`conv=` 支持 `notrunc`、
`noerror`、`sync`（把每个输入块用 NUL 补齐到 `ibs`）、`ucase`、`lcase`、
`swab`（交换字节对）、`excl`（`O_EXCL`）、`fsync`、`fdatasync`、`append`；
`iflag=` 支持 `count_bytes`、`skip_bytes`、`fullblock`；`oflag=` 支持
`seek_bytes`、`append`、`direct`（忽略）。`status=none` 关闭所有统计，
`status=noxfer` 只关闭 `bytes copied` 行；默认统计输出到 stderr：
`N+M records in` / `N+M records out`。

追加模式（`conv=append`/`oflag=append`）隐含不截断输出文件；
`oflag=seek_bytes` 使 `seek` 按字节计数而不是按块。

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

### 35.6.5 `which` —— 在 PATH 中查找命令

```text
which [-a] [-s] [--] COMMAND...
```

逐个搜索每个 `PATH` 元素（`PATH` 未设置时默认 `/bin:/sbin`），要求候选不是
目录且可执行（`stat` + `access(X_OK)`；若 `access` 返回 `ENOSYS` 则回退检查
权限位）。`-a`/`--all` 输出全部匹配，`-s`/`--silent` 不输出只用退出码表示；
参数中包含 `/` 时直接检查并按原样输出。所有命令都找到返回 0，否则返回 1。

```sh
which awk sed tar
which -a sh
which -s /bin/ls && echo found
which /usr/bin/env
```

### 35.6.6 `env` —— 在修改后的环境中运行程序

```text
env [-i|--ignore-environment] [-] [-u NAME]... [-C DIR]
    [NAME=VALUE]... [COMMAND [ARG]...]
```

没有 `COMMAND` 时按 `NAME=VALUE` 每行一个打印最终环境。`-i` 或开头的 `-`
从空环境开始；`-u NAME`/`--unset=NAME` 删除变量；`-C DIR`/`--chdir=DIR`
运行前切换工作目录；开头的 `NAME=VALUE` 参数替换或添加变量。通过
`execvp` 运行命令前会替换进程环境，因此变量顺序与重复项按参数顺序生效。
退出码：命令的退出码；命令未找到 `127`；其他执行失败 `126`；`env` 选项错误
或 `chdir` 失败 `125`。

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

## 35.7 归档与压缩工具

这五个工具都链接 `-lz`（EwokOS zlib），共用 `include/ct_zlib.h` 和
`include/ct_gzip_impl.h`。

### 35.7.1 `tar` —— 归档工具

```text
tar -c|-x|-t [-z] [-v] -f ARCHIVE [-C DIR]
    [--strip-components=N] [--exclude=PATTERN] [FILE...]
```

同时支持 GNU 风格短选项簇（`tar czvf archive.tgz dir`、`tar xzf ...`）和分开
的选项（`tar -c -z -v -f ...`）。归档采用 POSIX ustar 头；超过 100 字节的路径
或链接目标通过 GNU LongLink（`L`/`K`）扩展头保存。`-z` 通过 gzip 过滤（使用
zlib 生成）；读取时即使没有 `-z` 也会自动识别 gzip 魔数。`-v` 打印文件名
（与 `-t` 一起时为长格式），`-C DIR` 为创建/解压选择工作目录（解压时归档
路径在 chdir 之前解析），`--strip-components=N` 解压时去掉前 N 级路径，
`--exclude=PATTERN` 创建时跳过匹配名字（支持 `*`、`?`），其余操作数在解压/
列表时选择成员（精确名或目录前缀）。`-f -` 使用 stdin/stdout。解压会拒绝绝对
路径和含 `..` 的路径并返回非零状态。EwokOS 上若符号链接不可用，解压符号链接
会退化为复制目标文件。

```sh
tar -czvf backup.tgz -C work .
tar -tzvf backup.tgz
tar -tzf backup.tgz
tar -xzf backup.tgz -C restore --strip-components=1
tar -cf ex.tar --exclude='*.txt' src
tar -cf - src | tar -tf -
tar -xf archive.tar src/sub/file.txt
```

### 35.7.2 `gzip` —— 压缩或解压文件

```text
gzip [-c] [-d] [-f] [-k] [-l] [-n|-N] [-q] [-r] [-S SUF]
     [-t] [-v] [-1..-9] [FILE...]
```

把每个 FILE 压缩为 FILE+`.gz`（`-S` 指定后缀）并删除原文件，除非使用
`-k`/`--keep` 或 `-c`/`--stdout`。没有文件或文件为 `-` 时从 stdin 读、写到
stdout。`-d`/`--decompress` 解压；去除 `.gz`，`.tgz`/`.taz` 变为 `.tar`；
`-f`/`--force` 覆盖已有输出并允许处理已带后缀的文件名；`-t` 校验完整性；
`-l` 输出压缩大小、原始大小、压缩比和文件名；`-n` 不在 gzip 头中保存原始
文件名和时间；`-r` 递归目录（解压时只处理匹配压缩后缀的文件）；`-q` 关闭
警告；`-v` 输出操作信息；`-1`…`-9`、`--fast`、`--best` 选择压缩级别（默认
6）。串联的多成员 gzip 流可正确解压。任意失败返回 1。

```sh
gzip -k data.log                 # 保留原文件
gzip -9 -c data.log > data.log.gz
gzip -f data.log
gzip -t archive.tar.gz
gzip -l data.log.gz
gzip -r dir/
gzip -n -S .z file.txt
```

### 35.7.3 `gunzip` —— 解压 gzip 文件

`gunzip` 以解压为默认模式调用 gzip 的共用实现，接受与 `gzip` 相同的选项；
`-d` 冗余，`-c` 写 stdout，`-k` 保留压缩文件，`-f` 覆盖已有输出，`-t` 测试，
`-l` 列表，`-r` 递归，`-S`/`-n`/`-N`/`-q`/`-v` 行为相同。

```sh
gunzip file.gz
gunzip -k file.gz
gunzip -c file.gz | less
gunzip -t archive.tar.gz
gunzip -r backup_dir/
gunzip -S .z file.txt.z
```

### 35.7.4 `zip` —— 打包为 ZIP 归档

```text
zip [-r] [-q] [-v] [-0] [-1..-9] [-j] [-x PATTERN] ARCHIVE.zip FILE...
```

生成标准 ZIP 归档：local file header、central directory 与 EOCD。通过 zlib
使用裸 DEFLATE（方法 8）；指定 `-0` 或压缩后未变小（或空文件）时改用
stored（方法 0）。每个条目计算 CRC32，并在外部属性中保存 Unix 权限位。
`-r` 递归加入目录（含目录条目），`-j` 只保存基名，`-x PATTERN` 排除文件
（`*`、`?`），`-q` 关闭 `adding:` 信息，`-v` 输出压缩方法与大小，`-0`
强制 stored，`-1`…`-9` 选择压缩级别。每次运行都会新建归档（覆盖已存在的
归档路径）；没有增量更新模式，不支持 ZIP64 与加密。

```sh
zip -r archive.zip src/
zip -q -r archive.zip src/
zip -0 stored.zip a.txt
zip -j flat.zip dir/sub/file.txt
zip -r clean.zip src -x '*.tmp'
zip -v -9 best.zip big.txt
```

### 35.7.5 `unzip` —— 列出、测试与解压 ZIP 归档

```text
unzip [-l] [-t] [-v] [-p] [-d DIR] [-j] [-o] [-n] [-q]
      [-x PATTERN] ARCHIVE.zip [FILE...]
```

读取 ZIP 归档（支持带尾注释的归档，以及 Python `zipfile`/Info-ZIP 生成的
归档）。支持 stored（0）与 deflate（8）条目并做 CRC32 校验。`-l` 列出
长度/日期/名称，`-v` 详细列出方法/压缩大小/CRC，`-t` 测试选中条目并输出
`No errors detected...`，`-p` 把内容写到 stdout 而不创建文件，`-d DIR`
解压到 DIR，`-j` 只按基名解压，`-o` 覆盖已有文件，`-n` 跳过已有文件，
`-q` 关闭逐文件信息，`-x PATTERN` 排除条目。其余操作数按精确名字、目录
前缀或 `*`/`?` 通配选择条目。绝对路径和含 `..` 的路径会被拒绝并返回 1，
不会创建任何文件。加密条目报错；压缩方法非 0/8 时该条目失败。解压时根据
外部属性恢复 Unix 权限位。

```sh
unzip -l archive.zip
unzip -t archive.zip
unzip -q archive.zip -d out
unzip -q -j archive.zip -d flat
unzip -p archive.zip src/a.txt
unzip -q archive.zip 'src/sub/*' -d selected
unzip -q archive.zip -x '*.log' -d filtered
unzip -q -n archive.zip        # 保留已有文件
```

## 35.8 系统管理工具

五个 EwokOS 专用工具（`free`、`uptime`、`df`、`mount`、`umount`）使用 EwokOS
头文件中的 `sys_info_t`、`SYS_GET_SYS_STATE`、`SYS_PROC_GET_CMD`、VFS 挂载表
和 `DEV_CMD_UMOUNT`。宿主测试时通过 `tests/shims/` 编译。

### 35.8.1 `free` —— 显示内存使用

```text
free [-b|-k|-m|-g] [-h] [-t] [-s N] [-c N]
     [--kilo|--mega|--giga|--tera] [-w] [-l]
```

从 `sys_info_t` 与 `sys_state_t` 计算内存账目：

- `total` = 内核核心（`kernel_ram`，否则为保留前缀）+ 托管堆
  （`allocable_ram`，限制在可分配区间内）。
- `free` = `mem.free + free_1k + mem.kfree`（不超过 total），`used = total -
  free`，`shared = mem.shared`。
- `buff/cache` 恒为 `0`；`available` 等于 `free`。

列为 `total used free shared buff/cache available`，`Mem:` 后还有一行全零的
`Swap:`。选项：`-b` 字节，`-k` KiB（默认），`-m` MiB，`-g` GiB，
`--kilo/--mega/--giga/--tera` 十进制幂，`-h` 人类可读（`B/Ki/Mi/Gi`），
`-t` 增加 `Total:` 行，`-s N` 每 N 秒重复，`-c N` 输出 N 次（省略 `-s` 或
为 0 时立即重复），`-w`/`-l` 兼容接受。

```sh
free
free -m
free -h -t
free -c 2
```

### 35.8.2 `uptime` —— 显示系统运行时长

```text
uptime [-p|--pretty] [-s|--since]
```

从 `sys_state_t.kernel_usec / 1e6` 读取内核运行时长。默认输出
`HH:MM:SS up ... , 1 user, load average: x, x, x`：时长显示为
`D days, H:MM`、`H:MM` 或 `N min`；平均负载由 `sys_info_t.core_idles` 计算为
各核 `1 - idle/1e6` 之和（瞬时近似值，1/5/15 分钟三个槽输出同一个值）。
`-p` 输出 `up D days, H hours, M minutes`（只有不存在更大单位时才出现秒），
`-s` 以 `YYYY-MM-DD HH:MM:SS` 输出启动时间（当前本地时间减去 uptime）。

```sh
uptime
uptime -p
uptime -s
```

### 35.8.3 `df` —— 报告文件系统使用情况

```text
df [-a] [-h] [-k|-m|-b] [-i] [-T] [-t TYPE] [--total] [FILE...]
```

遍历 EwokOS VFS 挂载表（`vfs_get_mount_by_id`），解析挂载根
（`vfs_get_by_name`），通过 `SYS_PROC_GET_CMD` 获取所属 daemon 命令名，并
经 `vfs_kids` 递归累加 `st_size` 与节点数，跳过 `mount_pid` 不同的嵌套挂载
节点。EwokOS VFS 没有容量/剩余空间查询接口，因此列为：

```text
Filesystem                   Used    iused  Mounted on
```

`-h` 以 `K/M/G` 格式化（向上取整），`-k`/`-m`/`-b` 输出块数
（1024/1048576/1 字节，向上取整），`-i` 只显示 `iused`，`-T` 插入来自挂载
描述符的 `Type` 列，`-t TYPE` 按 daemon 命令名或描述符过滤，`--total` 增加
`total` 行，`-a` 包含非目录挂载。`FILE` 参数必须存在（`stat`），选择路径前缀
最长匹配的挂载点；路径不存在返回 1。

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

### 35.8.4 `mount` —— 列出挂载的文件系统

```text
mount [-t TYPE]
```

按如下格式列出 VFS 挂载表：

```text
<挂载点>   <pid>   <daemon 命令> (<desc>)
```

命令名为所属进程命令行第一个词。`-t TYPE` 保留 daemon 命令名或描述符等于
TYPE 的条目。不支持命令行挂载：EwokOS 文件系统由设备 daemon 挂载，因此传入
操作数会打印说明性错误并返回 2。

```sh
mount
mount -t tmpfs
```

### 35.8.5 `umount` —— 卸载文件系统

```text
umount [-l] [-f] MOUNTPOINT...
```

对每个挂载点查找 VFS 挂载项（规范化末尾 `/`），通过 `dev_cntl_by_pid` 向
`mnt.pid` 发送 `DEV_CMD_UMOUNT`（`0x80000001`）。成功输出
`<mountpoint>: unmounted`；失败输出 `busy or daemon not responding` 并返回 1；
未挂载输出 `not mounted`。多个挂载点按顺序处理；`-l`/`-f` 被接受（此实现中
daemon 立即 detach）。

```sh
umount /mnt/usb
umount -l /mnt/usb
umount /mnt/a /mnt/b
```

### 35.8.6 `whoami` —— 输出当前有效用户名

```text
whoami [--help] [--version]
```

输出与 `geteuid()` 关联的用户名：优先 `/etc/passwd` 的 `getpwuid()`，其次
EwokOS session daemon（`session_get_by_uid`），最后回退 `$USER`/`$LOGNAME`。
无法确定时向 stderr 报错并返回 1；多余操作数返回 2。

```sh
whoami
```

### 35.8.7 `uname` —— 输出系统信息

```text
uname [-a] [-s] [-n] [-r] [-v] [-m] [-p] [-i] [-o]
```

字段来自 `uname(2)`（EwokOS 上读取 `sys_info_t`）：

| 选项 | 字段 | EwokOS 上的值 |
| --- | --- | --- |
| `-s` / `--kernel-name` | 内核名 | `Ewok` |
| `-n` / `--nodename` | 节点名 | 机器名 |
| `-r` / `--kernel-release` | 发行版本 | `0.01` |
| `-v` / `--kernel-version` | 内核版本 | 架构字符串 |
| `-m` / `--machine` | 机器类型 | 架构字符串 |
| `-p` / `--processor` | 处理器类型 | 架构字符串 |
| `-i` / `--hardware-platform` | 硬件平台 | `unknown` |
| `-o` / `--operating-system` | 操作系统 | `EwokOS` |

多个选项按上表顺序以空格分隔输出；`-a` 选择全部字段；无选项默认 `-s`。

```sh
uname
uname -snr
uname -m
uname -a
uname -o
```

### 35.8.8 `date` —— 打印或设置系统日期时间

```text
date [-u] [-d STRING] [-r FILE] [-s STRING] [-R]
     [-I[FMT]|--iso-8601[=FMT]] [--rfc-3339=FMT] [+FORMAT]
```

默认输出格式为 `%a %b %e %H:%M:%S %Z %Y`（例如 `Thu Jan  1 00:00:00 UTC
1970`）。`-u` 使用 UTC（`gmtime`）；否则使用本地时间 `localtime`（遵循
EwokOS libc 的简单 `TZ` 支持）。`+FORMAT` 自定义格式；`-R`/`--rfc-email`
使用 RFC 5322；`-I[FMT]` / `--iso-8601[=FMT]` 支持 `date`、`hours`、
`minutes`、`seconds`、`ns`；`--rfc-3339=FMT` 支持 `date`、`seconds`、`ns`。

时间来源：`-d STRING` / `--date=STRING` 解析时间，`-r FILE` /
`--reference=FILE` 使用文件 mtime，`-s STRING` / `--set=STRING` 尝试设置
系统时钟（EwokOS 上 `clock_settime` 返回 `ENOSYS`，因此会输出
`cannot set date` 并返回 1）。`-d` 支持：

- `@epoch[.frac]` —— 1970-01-01 UTC 起的秒数（可为 `%N` 提供纳秒部分）；
- `now`、`today`、`yesterday`、`tomorrow`；
- 相对时间：`2 days ago`、`+1 hour`、`3 minutes`，单位
  `s/sec/second(s)`、`min/minute(s)`、`h/hr/hour(s)`、`d/day(s)`、
  `w/week(s)`、`month(s)`（30 天）、`year(s)`（365 天）；
- `HH:MM[:SS]` —— 今天该本地时间；
- ISO 风格 `YYYY-MM-DD[ T]HH:MM[:SS][.frac]`、`MM/DD/YYYY`、`YYYY/MM/DD`，
  可跟 `Z`、`UTC`、`GMT` 或 `±HH[:MM]` 时区偏移。

自定义格式指令：`%a %A %b %B %h %d %e %H %k %I %l %M %S %p %P %j %u %w %m %y
%Y %C %s %N %z %:z %Z %F %T %R %D %X %x %c %n %t %%`。`%N` 输出 9 位纳秒
（当前时间来自 `clock_gettime`，其他情况为 0），`%s` 输出 epoch 秒数，
`%z`/`%:z` 通过 `localtime` 与 UTC 的差值计算本地偏移，`%Z` 输出时区名
（`-u` 时为 `UTC`）。未知指令原样输出。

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

## 35.9 测试与验证

项目在
[`projects/clitools/tests/run_tests.py`](../../projects/clitools/tests/run_tests.py)
提供宿主端功能测试套件，共 153 个用例，覆盖全部 33 个工具：

- 选项解析、输出格式、二进制安全和退出码；
- `xargs` 的管道/引用规则，`less` 的 PTY 交互（翻页、搜索、初始位置、`-F`）；
- `sed` 正则/替换/原地编辑/备份；`awk` 语言特性；`bc` 算术、进制、控制流与
  递归；
- 与 Python `tarfile`/`gzip`/`zipfile` 的归档互通、CRC 与损坏检测、不支持的
  压缩方法，以及 `tar`/`unzip` 的路径穿越拒绝；
- `free`、`uptime`、`df`、`mount`、`umount` 针对 `tests/shims/` 的测试
  —— 模拟 `sys_info_t`/`sys_state_t`/VFS 挂载表/daemon；
- 编译检查：任一工具出现编译器警告即测试失败。

运行方式：

```sh
make -C projects/clitools test
# 或
python3 projects/clitools/tests/run_tests.py
```

EwokOS AArch64 构建单独验证（0 warning）：

```sh
make -C projects/clitools ARCH=aarch64 HW=virt -j8
```

宿主套件通过 shim 验证系统工具的逻辑；完整的 EwokOS 运行时集成（在包含
`/bin/<tool>` 的 QEMU 镜像中启动）仍属于端到端平台验证步骤。

## 35.10 实用配方

```sh
# 统计重复日志前缀
sed -n 's/^ERROR //p' app.log | sort | uniq -c | sort -nr

# 对一列整数求和
awk '{sum += $1} END {print sum}' numbers.txt

# 把 CSV 转为竖线分隔
awk -F, 'BEGIN{OFS="|"} {$1=$1; print}' data.csv

# 用 printf 格式化表格
printf '%-12s %6s\n' NAME COUNT

# 压缩、归档并恢复目录
tar -czf backup.tgz -C work .
tar -tzvf backup.tgz
tar -xzf backup.tgz -C restore

# 创建并检查 ZIP
zip -q -r out.zip src/
unzip -l out.zip
unzip -t out.zip
unzip -q out.zip -d out/

# 用 tee 保存同时继续管道处理
printf 'a=1\nb=2\n' | tee settings.txt | cut -d= -f2

# 在 EwokOS 上查看内存与挂载
free -h -t
df -h -T
mount
```

## 35.11 小结

`clitools` 为 EwokOS 提供了一套完整、自包含的日常命令行工具核心。每个工具
都是共享 `tool.mk` 构建的小型 C99 子项目，所有二进制沿用现有
`rootfs/bin` 安装流程，153 个宿主测试保证实现可靠。设计也体现了微内核哲学
的缩影：对于 EwokOS 并不具备的 Linux 内核设施（链接、容量查询、设置时钟），
工具会清楚说明，并给出最安全有用的行为，而不是假装该设施存在。
