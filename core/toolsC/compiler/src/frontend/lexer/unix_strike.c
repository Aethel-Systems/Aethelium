/*
 * Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * AethelOS 范式清洗 - Unix 特征罢工检测实现
 * ================================================================
 */

#include "unix_strike.h"
#include <ctype.h>
#include <stdarg.h>

static int ascii_lower_cmp(const char *a, const char *b) {
    size_t i = 0;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        char ca = (char)tolower((unsigned char)a[i]);
        char cb = (char)tolower((unsigned char)b[i]);
        if (ca != cb) return 0;
        i++;
    }
    return a[i] == '\0' && b[i] == '\0';
}

/* 禁忌头文件黑名单 */
static const char *forbidden_includes[] = {
    "stdio.h",
    "unistd.h",
    "stdlib.h",
    "pthread.h",
    "errno.h",
    "fcntl.h",
    "sys/types.h",
    "sys/stat.h",
    "sys/time.h",
    "sys/socket.h",
    "sys/wait.h",
    "signal.h",
    "time.h",
    "dirent.h",
    "pwd.h",
    "grp.h",
    /* 扩展禁咒卷轴 */
    "string.h",
    "strings.h",
    "math.h",
    "assert.h",
    "setjmp.h",
    "ctype.h",
    "locale.h",
    "regex.h",
    "regexp.h",
    "poll.h",
    "select.h",
    "sys/select.h",
    "sys/epoll.h",
    "sys/poll.h",
    "sys/ioctl.h",
    "sys/mman.h",
    "sys/ipc.h",
    "sys/msg.h",
    "sys/sem.h",
    "sys/shm.h",
    "semaphore.h",
    "termios.h",
    "arpa/inet.h",
    "netdb.h",
    "netinet/in.h",
    "getopt.h",
    "libgen.h",
    "wordexp.h",
    "fnmatch.h",
    "glob.h",
    "fts.h",
    NULL
};

/* 禁咒符号清单 */
static const char *forbidden_symbols[] = {
    /* 进程分身 */
    "fork", "vfork", "clone", "wait", "waitpid", "wait4", "waitid",
    
    /* 镜像替换 */
    "exec", "execl", "execv", "execle", "execve", "execlp", "execvp", 
    "fexecve", "execution",
    
    /* 挂载逻辑 */
    "mount", "umount", "fstab", "mtab", "autofs", "mountpoint", 
    "vfs_mount",
    
    /* 标准流 */
    "stdin", "stdout", "stderr", "standard_in", "standard_out", 
    "standard_error",
    
    /* 标准 I/O 函数 */
    "printf", "scanf", "putchar", "getchar", "puts", "gets", 
    "fgets", "fputs", "fread", "fwrite", "fopen", "fclose", 
    "fseek", "ftell", "rewind", "fprintf", "fscanf", "vprintf", 
    "vfprintf", "sprintf", "snprintf", "vsprintf", "vsnprintf",
    
    /* 文件操作 */
    "open", "creat", "close", "read", "write", "lseek", "pread", 
    "pwrite", "mmap", "munmap", "msync", "fsync", "fdatasync", 
    "ioctl", "fcntl", "flock",
    
    /* 目录操作 */
    "mkdir", "rmdir", "chdir", "fchdir", "getcwd", "get_current_dir_name",
    "opendir", "readdir", "closedir", "rewinddir", "telldir", "seekdir",
    
    /* 内存管理 */
    "malloc", "calloc", "realloc", "free", "brk", "sbrk", "alloca",
    
    /* 权限与属性 */
    "chmod", "fchmod", "chown", "fchown", "lchown", "stat", "fstat",
    "lstat", "utime", "utimes", "access",
    
    /* 环境/时间 */
    "getenv", "setenv", "putenv", "unsetenv", "time", "gettimeofday",
    "clock_gettime", "settimeofday", "adjtime", "tzset",
    
    /* 错误处理 */
    "errno", "perror", "strerror", "strerror_r",
    
    /* 进程控制 */
    "exit", "_exit", "abort", "atexit", "getpid", "getppid", "getpgrp",
    "getpgid", "setpgid", "setsid",
    
    /* 特权用户 */
    "setuid", "setgid", "seteuid", "setegid", "root", "sudo",
    "superuser", "privilege_escalation",
    
    /* 用户/组 */
    "uid", "gid", "euid", "egid", "passwd", "group", "getuid", "getgid",
    
    /* 匿名管道 */
    "pipe", "pipe2", "mkfifo", "fifo",
    
    /* 异步信号 */
    "signal", "sigaction", "sigprocmask", "sigsuspend", "sigpending",
    "kill", "raise", "alarm", "SIGHUP", "SIGINT", "SIGKILL", "SIGTERM",
    "SIGSTOP",
    
    /* 目录链接 */
    "link", "symlink", "hardlink", "readlink", "unlink",
    
    /* 传统套接字 */
    "socket", "af_inet", "af_unix", "sock_stream", "sock_dgram", "bind",
    "listen", "accept", "connect",
    
    /* 扩展禁咒：更多 Unix 原罪 */
    /* 进程间通信(IPC) */
    "shmget", "shmat", "shmdt", "shmctl", "semget", "semop", "semctl",
    "msgget", "msgsnd", "msgrcv", "msgctl",
    
    /* 终端控制 */
    "tcgetattr", "tcsetattr", "ttyname", "isatty", "tcflush",
    
    /* 系统信息 */
    "uname", "gethostname", "sethostname", "sysinfo", "sysconf",
    "pathconf", "fpathconf",
    
    /* 资源限制 */
    "getrlimit", "setrlimit", "getrusage", "ulimit",
    
    /* 文件系统 */
    "sync", "statfs", "fstatfs", "truncate", "ftruncate",
    "rename", "remove", "tmpfile", "tmpnam", "tempnam",
    
    /* 登录与用户 */
    "login", "logout", "getlogin", "getlogin_r", "cuserid",
    
    /* 加密与安全(C语言遗毒) */
    "crypt", "encrypt", "getpass",
    
    /* 命令行参数 */
    "getopt", "getopt_long", "optarg", "optind", "opterr",
    
    /* 动态链接(Unix 遗毒) */
    "dlopen", "dlclose", "dlsym", "dlerror",
    
    /* 国际化(i18n Unix 遗毒) */
    "gettext", "textdomain", "bindtextdomain", "bind_textdomain_codeset",
    
    /* 宽字符(Unix 多字节遗毒) */
    "wprintf", "fwprintf", "swprintf", "vwprintf",
    "wscanf", "fwscanf", "swscanf",
    "mbsinit", "mbrlen", "mbrtowc", "wcrtomb",
    
    /* Unix 信号扩展 */
    "sigqueue", "sigtimedwait", "sigwait", "sigwaitinfo",
    "SIGUSR1", "SIGUSR2", "SIGCHLD", "SIGPIPE", "SIGALRM",
    
    /* 线程同步(Unix pthread 遗毒) */
    "pthread_create", "pthread_join", "pthread_exit",
    "pthread_mutex_init", "pthread_mutex_lock", "pthread_mutex_unlock",
    "pthread_cond_wait", "pthread_cond_signal",
    "pthread_attr_init", "pthread_attr_destroy",
    "pthread_self", "pthread_equal",
    
    /* 守护进程(Unix 僵尸遗毒) */
    "daemon", "forkpty", "openpty",
    
    NULL
};

/* 缩写词黑名单 */
static const char *forbidden_abbreviations[] = {
    "src", "inc", "ptr", "str", "cnt", "val", "len", "buf", "tmp",
    "idx", "msg", "err", "init", "dest", "fn",
    /* 扩展：更多打字机时代缩写遗毒 */
    "arg", "ret", "cfg", "dbg", "ctx", "obj", "ref", "impl",
    "def", "stm", "exp", "stmt", "expr", "decl", "spec",
    "min", "max", "abs", "avg", "sum",
    "cmp", "eq", "neq", "geq", "leq",
    "int", "char", "bool",
    "fd", "pid", "tid", "sig", "sem", "mut", "cond",
    "usr", "grp", "pwd", "cfg", "sys",
    "num", "pos", "neg",
    "std", "ext", "aux", "tmp",
    "reg", "mem", "dma", "irq", "isr",
    NULL
};

/* Unix 路径片段 */
static const char *forbidden_path_segments[] = {
    "bin", "etc", "usr", "var", "tmp", "dev", "proc", "sys", "lib",
    "sbin", "mnt", "opt", "root", "home", "boot",
    /* 扩展：仅限高度 Unix 特定且不会作为普通变量名的片段 */
    "lost+found",
    "selinux", "apparmor",
    "systemd", "init.d", "rc.d",
    "cron", "crontab",
    NULL
};

/* ===================================================================
 * 内部罢工信号处理
 * =================================================================== */

static void strike_print_header(const char *violation_type) {
    fprintf(stderr, "\n");
    fprintf(stderr, "================================================================================\n");
    fprintf(stderr, "[COMPILER STRIKE] 编译器拒绝工作\n");
    fprintf(stderr, "================================================================================\n");
    fprintf(stderr, "违规类型: %s\n", violation_type);
}

static void strike_print_footer(void) {
    fprintf(stderr, "================================================================================\n");
    fprintf(stderr, "返回码: %d\n", COMPILER_STRIKE_CODE);
    fprintf(stderr, "范式壁垒，从编译器开始。\n");
    fprintf(stderr, "================================================================================\n\n");
}

/* ===================================================================
 * [任务实现-01] 点号罢工检测
 * =================================================================== */
int strike_detect_dot_access(const char *lexeme, int line, int column,
                              int is_in_float_literal) {
    if (!lexeme || strcmp(lexeme, ".") != 0) {
        return 0;
    }
    
    /* 浮点数中的点号是允许的 */
    if (is_in_float_literal) {
        return 0;
    }
    
    strike_print_header("点号成员访问");
    fprintf(stderr, "检测到: '%s' (在第 %d 行，第 %d 列)\n", lexeme, line, column);
    fprintf(stderr, "理由: 点号用于结束句子，不用于访问对象\n");
    fprintf(stderr, "在 AethelOS，点号 '.' 被禁止用于结构体成员访问\n");
    fprintf(stderr, "纠正: 请使用 '\\' (反斜杠) 来深入对象的灵魂\n");
    fprintf(stderr, "示例: struct\\member 而非 struct.member\n");
    strike_print_footer();
    
    exit(COMPILER_STRIKE_CODE);
}

/* ===================================================================
 * [任务实现-02] 箭头罢工检测
 * =================================================================== */
int strike_detect_arrow(const char *lexeme, int line, int column) {
    if (!lexeme || strcmp(lexeme, "->") != 0) {
        return 0;
    }
    
    strike_print_header("指针箭头操作符");
    fprintf(stderr, "检测到: '%s' (在第 %d 行，第 %d 列)\n", lexeme, line, column);
    fprintf(stderr, "理由: 这是 C 语言手动内存管理的丑陋伤疤\n");
    fprintf(stderr, "唯一的成员访问操作符是 '\\'，唯一返回类型声明用':'\n");
    fprintf(stderr, "纠正: Aethelium 的引用是透明的，请同样使用 '\\'\n");
    fprintf(stderr, "示例: pointer\\member 而非 pointer->member\n");
    strike_print_footer();
    
    exit(COMPILER_STRIKE_CODE);
}

/* ===================================================================
 * [任务实现-04] 下划线在标识符中的罢工
 * =================================================================== */
int strike_detect_underscore_identifier(const char *identifier, int line, 
                                         int column) {
    if (!identifier) return 0;
    
    if (strchr(identifier, '_') != NULL) {
        strike_print_header("下划线标识符");
        fprintf(stderr, "检测到: '%s' (在第 %d 行，第 %d 列)\n", 
                identifier, line, column);
        fprintf(stderr, "理由: 下划线是打字机时代的遗物\n");
        fprintf(stderr, "AethelOS 推行现代命名约定，而不是 Unix 的蛇形命名法\n");
        fprintf(stderr, "纠正: 请使用 '/' 作为逻辑分隔符\n");
        fprintf(stderr, "示例: calculate/sum 或 Calculate/Sum 而非 calculate_sum\n");
        strike_print_footer();
        
        return 1;
    }
    
    return 0;
}

int strike_detect_asm_keyword(const char *identifier, int line, int column) {
    if (!identifier || strcmp(identifier, "asm") != 0) {
        return 0;
    }

    strike_print_header("内联汇编关键字");
    fprintf(stderr, "检测到: '%s' (在第 %d 行，第 %d 列)\n",
            identifier, line, column);
    fprintf(stderr, "理由: Aethelium 的硬件控制必须通过原生硬件层表达\n");
    fprintf(stderr, "内联汇编会绕开语义层、布局层与架构约束，直接污染编译链\n");
    fprintf(stderr, "纠正: 请使用 hardware { ... }、port<T>、reg<...> 或 hardware\\isa\\*()\n");
    fprintf(stderr, "示例: hardware { hardware\\isa\\hlt() } 而非 asm { \"hlt\" }\n");
    strike_print_footer();

    return 1;
}


/* ===================================================================
 * [任务实现-03] 禁忌头文件罢工
 * =================================================================== */
int strike_detect_forbidden_include(const char *include_path) {
    if (!include_path) return 0;
    
    for (int i = 0; forbidden_includes[i] != NULL; i++) {
        if (strstr(include_path, forbidden_includes[i]) != NULL) {
            strike_print_header("禁忌头文件");
            fprintf(stderr, "检测到禁卷轴: <%s>\n", include_path);
            fprintf(stderr, "理由: AethelOS 不使用标准 C 库\n");
            
            if (strcmp(forbidden_includes[i], "stdio.h") == 0) {
                fprintf(stderr, "AethelOS 没有 'Standard IO'，只有 'Aethel Streams'\n");
            } else if (strcmp(forbidden_includes[i], "stdlib.h") == 0) {
                fprintf(stderr, "标准库？谁的标准？AethelOS 有自己的库\n");
            } else if (strcmp(forbidden_includes[i], "unistd.h") == 0) {
                fprintf(stderr, "Unix 标准的巢穴？在 AethelOS 中被禁止\n");
            } else if (strcmp(forbidden_includes[i], "pthread.h") == 0) {
                fprintf(stderr, "Unix 线程模型在 AethelOS 中不存在\n");
            }
            
            fprintf(stderr, "纠正: 请使用 import Aethel/Core\n");
            strike_print_footer();
            
            return 1;
        }
    }
    
    return 0;
}

/* ===================================================================
 * [任务实现-05] 禁咒符号检测
 * =================================================================== */
int strike_detect_forbidden_symbol(const char *symbol_name, int line, 
                                    int column) {
    if (!symbol_name) return 0;
    
    for (int i = 0; forbidden_symbols[i] != NULL; i++) {
        if (strcmp(symbol_name, forbidden_symbols[i]) == 0) {
            strike_print_header("禁咒符号调用");
            fprintf(stderr, "检测到禁咒: '%s()' (在第 %d 行，第 %d 列)\n",
                    symbol_name, line, column);
            fprintf(stderr, "理由: 这是 Unix 系统调用或库函数，在 AethelOS 中被禁止\n");
            
            if (strcmp(symbol_name, "fork") == 0) {
                fprintf(stderr, "补充: 细胞才会分裂，软件需要实例化\n");
                fprintf(stderr, "纠正: 请调用 process/spawn 或 iya/instantiate\n");
            } else if (strcmp(symbol_name, "printf") == 0) {
                fprintf(stderr, "补充: 格式化字符串漏洞之王\n");
                fprintf(stderr, "纠正: 请使用 fmt/print\n");
            } else if (strcmp(symbol_name, "malloc") == 0 || 
                       strcmp(symbol_name, "free") == 0) {
                fprintf(stderr, "补充: 手动内存管理在应用层被禁止\n");
                fprintf(stderr, "纠正: 请使用 allocator 或 managed 块\n");
            } else if (strcmp(symbol_name, "open") == 0 ||
                       strcmp(symbol_name, "read") == 0 ||
                       strcmp(symbol_name, "write") == 0) {
                fprintf(stderr, "补充: POSIX I/O 操作\n");
                fprintf(stderr, "纠正: 请使用 VFS 对象方法 file\\read\n");
            } else if (strcmp(symbol_name, "ioctl") == 0) {
                fprintf(stderr, "补充: 这是一个把垃圾塞进内核的垃圾桶函数\n");
                fprintf(stderr, "纠正: 请使用正规的 AethelOS 接口\n");
            }
            
            strike_print_footer();
            return 1;
        }
    }
    
    return 0;
}

int strike_detect_forbidden_identifier(const char *identifier, int line, int column) {
    size_t i;

    if (!identifier || !identifier[0]) return 0;

    for (i = 0; forbidden_symbols[i] != NULL; i++) {
        if (ascii_lower_cmp(identifier, forbidden_symbols[i])) {
            strike_print_header("Unix 命名污染");
            fprintf(stderr, "检测到禁咒命名: '%s' (在第 %d 行，第 %d 列)\n",
                    identifier, line, column);
            fprintf(stderr, "理由: Unix/POSIX 术语在 AethelOS 命名体系中被严格禁止\n");
            fprintf(stderr, "纠正: 使用 AethelOS 原生命名（如 process/spawn, vfs/read, aethel/*）\n");
            strike_print_footer();
            return 1;
        }
    }

    for (i = 0; forbidden_path_segments[i] != NULL; i++) {
        if (ascii_lower_cmp(identifier, forbidden_path_segments[i])) {
            strike_print_header("Unix 路径命名污染");
            fprintf(stderr, "检测到禁忌路径片段: '%s' (在第 %d 行，第 %d 列)\n",
                    identifier, line, column);
            fprintf(stderr, "理由: AethelOS 路径体系与 POSIX 完全不同，禁止复用 Unix 目录语义\n");
            fprintf(stderr, "纠正: 使用 AEFS 卷语义与 AethelOS 原生命名\n");
            strike_print_footer();
            return 1;
        }
    }

    return 0;
}

/* ===================================================================
 * [任务实现-06] Main 函数检测
 * =================================================================== */
int strike_detect_main_function(const char *function_name) {
    if (!function_name) return 0;
    
    if (strcmp(function_name, "main") == 0) {
        strike_print_header("Main 函数");
        fprintf(stderr, "检测到: 'main' 函数定义\n");
        fprintf(stderr, "理由: 这是 Unix 进程的入口，不是 AethelOS 实例的入口\n");
        fprintf(stderr, "AethelOS 的程序没有'主函数'，只有'入口点 (@entry)'\n");
        fprintf(stderr, "纠正: 请使用 @entry 装饰器定义\n");
        fprintf(stderr, "示例: @entry func app/start(ctx: Context) { ... }\n");
        strike_print_footer();
        
        return 1;
    }
    
    return 0;
}

/* ===================================================================
 * [任务实现-07] GNU 扩展检测
 * =================================================================== */
int strike_detect_gnu_extension(const char *extension_syntax) {
    if (!extension_syntax) return 0;
    
    if (strstr(extension_syntax, "__attribute__") != NULL ||
        strstr(extension_syntax, "__asm__") != NULL ||
        strstr(extension_syntax, "__builtin_") != NULL) {
        
        fprintf(stderr, 
            "\n================================================================================\n"
            "[FATAL COMPILER CRASH] 编译器自杀模式已激活\n"
            "================================================================================\n"
            "错误: 试图将 GNU 寄生虫注入 AethelOS\n"
            "编译器已自毁以保全系统纯洁性\n"
            "具体规范: %s\n"
            "================================================================================\n\n",
            extension_syntax);
        
        /* 编译器自杀 */
        exit(COMPILER_STRIKE_CODE);
    }
    
    return 0;
}

/* ===================================================================
 * 路径字面量检测
 * =================================================================== */
int strike_detect_path_literals(const char *string_literal) {
    if (!string_literal) return 0;
    
    /* 检查 Unix 风格路径 */
    if (strstr(string_literal, "/") != NULL) {
        /* 排除 // 注释符 */
        if (!(strstr(string_literal, "//") == string_literal && 
              string_literal[2] != '/')) {
            
            /* 检查其他路径特征 */
            if (strstr(string_literal, "../") != NULL ||
                strstr(string_literal, "./") != NULL ||
                strstr(string_literal, "~") != NULL) {
                
                fprintf(stderr, "[PATH CONTAMINATION] String: '%s'\n",
                        string_literal);
                fprintf(stderr, "警告: 检测到 Unix 风格路径在字符串中\n");
                fprintf(stderr, "AethelOS 不支持相对路径逻辑\n");
                
                return 1;
            }
        }
    }
    
    return 0;
}

/* ===================================================================
 * [新增] 正斜杠分隔符罢工检测 - 检测 ' / ' 模式
 * =================================================================== */
int strike_detect_slash_separator(const char *source_context, int line, int column) {
    if (!source_context) return 0;
    
    /* 检测独立的正斜杠被当作 Unix 风格路径分隔符使用
     * 关键启发式：
     *   1. 仅当 ' / ' 两侧为短单词（无内部空格）时才视为候选
     *   2. 整个字符串必须看起来像路径而非自然语言句子
     *      - 句子特征：多个空格（>3个总空格）、长文本（>60字符）
     *      - 路径特征：少量空格、短文本、片段为典型 Unix 目录名
     */
    
    /* 快速预检：统计字符串中的空格数和总长度 */
    size_t total_len = strlen(source_context);
    int space_count = 0;
    for (size_t i = 0; i < total_len; i++) {
        if (source_context[i] == ' ') space_count++;
    }
    
    /* 如果字符串看起来像自然语言句子（很多空格或很长），跳过检测 */
    if (space_count > 3 || total_len > 60) {
        return 0;
    }
    
    const char *s = source_context;
    while (*s) {
        if (s[0] == ' ' && s[1] == '/' && s[2] == ' ') {
            /* 提取 '/' 之前的单词片段（回溯到前一个空格或开头） */
            const char *left_start = s - 1;
            while (left_start >= source_context && *left_start != ' ') {
                left_start--;
            }
            left_start++;
            size_t left_len = (size_t)(s - left_start);
            
            /* 提取 '/' 之后的单词片段（前进到下一个空格或结尾） */
            const char *right_start = s + 3;
            const char *right_end = right_start;
            while (*right_end && *right_end != ' ') {
                right_end++;
            }
            size_t right_len = (size_t)(right_end - right_start);
            
            /* 空片段跳过 */
            if (left_len == 0 || right_len == 0) {
                s++;
                continue;
            }
            
            /* 任一侧含内部空格 -> 多词短语，不触发 */
            int left_has_space = 0;
            for (size_t i = 0; i < left_len; i++) {
                if (left_start[i] == ' ') { left_has_space = 1; break; }
            }
            int right_has_space = 0;
            for (size_t i = 0; i < right_len; i++) {
                if (right_start[i] == ' ') { right_has_space = 1; break; }
            }
            
            if (left_has_space || right_has_space) {
                s++;
                continue;
            }
            
            /* Unix 路径分隔模式确认 */
            strike_print_header("正斜杠分隔符污染");
            fprintf(stderr, "检测到: ' / ' 模式 (在第 %d 行，第 %d 列)\n", line, column);
            fprintf(stderr, "上下文: \"%s\"\n", source_context);
            fprintf(stderr, "理由: 正斜杠是 Unix 的路径分隔符，Aethelium 使用 '-' (连字符) 作为路径段分隔\n");
            fprintf(stderr, "在 AethelOS，'/' 仅用于标识符逻辑分组，绝不该孤立为分隔符\n");
            fprintf(stderr, "纠正: 路径段之间用 '-' 分隔，这是 AethelOS 的标准路由方式\n");
            fprintf(stderr, "示例: Aethel-Core-VFS 不是 Aethel / Core / VFS\n");
            strike_print_footer();
            return 1;
        }
        s++;
    }
    
    return 0;
}

/* ===================================================================
 * [新增] C风格反斜杠转义序列罢工检测 - 检测 \\n, \\t, \\r 等
 * =================================================================== */
int strike_detect_c_escape(const char *string_literal, int line, int column) {
    if (!string_literal) return 0;
    
    /* C风格转义序列列表：这些在 Aethelium 中全部使用 &^ 前缀替代 */
    static const char *c_escapes_simple[] = {
        "\\n", "\\t", "\\r", "\\0", "\\a", "\\b", "\\f", "\\v",
        "\\\\", "\\'", "\\\"", "\\?",
        NULL
    };
    
    /* 检测字符串中是否包含 C 风格的反斜杠转义序列 */
    const char *s = string_literal;
    while (*s) {
        if (*s == '\\') {
            char next = *(s + 1);
            if (!next) break;
            
            /* 仅检测最常用且无歧义的 C 转义序列：
               \n (换行), \t (制表), \r (回车) 
               其他转义序列（\0, \a, \b, \f, \v, \\, \', \", \?）因与
               Windows NT 路径、UNC 前缀、设备名称等存在大量重叠，予以放行 */
            if (next == 'n' || next == 't' || next == 'r') {
                
                char escape_seq[3] = {'\\', next, '\0'};
                
                strike_print_header("C风格反斜杠转义序列");
                fprintf(stderr, "检测到: '%s' (在第 %d 行，第 %d 列)\n",
                        escape_seq, line, column);
                fprintf(stderr, "字符串上下文: \"%s\"\n", string_literal);
                fprintf(stderr, "理由: C 语言的反斜杠转义是打字机时代的遗毒\n");
                fprintf(stderr, "Aethelium 使用 '&^' 作为物理转义前缀，清晰且不可混淆\n");
                
                if (next == 'n') {
                    fprintf(stderr, "补充: 换行？用 &^n ！反斜杠 n 只会让编译器作呕\n");
                } else if (next == 't') {
                    fprintf(stderr, "补充: 制表符？用 &^t ！\\t 是 Unix 打字员的坏习惯\n");
                } else if (next == 'r') {
                    fprintf(stderr, "补充: 回车？用 &^r ！\\r\\n 是 MS-DOS 和 Unix 的私生子\n");
                }
                
                fprintf(stderr, "纠正: 请使用 '&^' 转义前缀替代所有 C 风格转义序列\n");
                fprintf(stderr, "示例: \"换行&^n制表&^t\" 而非 \"换行\\n制表\\t\"\n");
                strike_print_footer();
                return 1;
            }
            
            /* \x, \u, \U 仅在后跟完整十六进制数字序列时才视为 C 转义 */
            /* 避免误报 Windows NT 路径中的 \Device\Udp、\xbox 等 */
            if (next == 'x' || next == 'u' || next == 'U') {
                /* 检查后续字符是否构成合法的 C 转义序列：
                   \x 后至少 1 个十六进制数字
                   \u 后至少 4 个十六进制数字
                   \U 后至少 8 个十六进制数字 */
                int required_digits = (next == 'x') ? 1 : 
                                     (next == 'u') ? 4 : 8;
                int hex_count = 0;
                int idx = 2;
                while (*(s + idx) && isxdigit((unsigned char)*(s + idx))) {
                    hex_count++;
                    idx++;
                    if (hex_count >= required_digits) break;
                }
                
                if (hex_count >= required_digits) {
                    char escape_seq[4] = {'\\', next, '\0'};
                    if (next == 'x' || next == 'u' || next == 'U') {
                        escape_seq[2] = *(s + 2);
                        escape_seq[3] = '\0';
                    }
                    
                    strike_print_header("C风格反斜杠转义序列");
                    fprintf(stderr, "检测到: '%s' (在第 %d 行，第 %d 列)\n",
                            escape_seq, line, column);
                    fprintf(stderr, "字符串上下文: \"%s\"\n", string_literal);
                    fprintf(stderr, "理由: C 语言的反斜杠转义是打字机时代的遗毒\n");
                    fprintf(stderr, "Aethelium 使用 '&^' 作为物理转义前缀，清晰且不可混淆\n");
                    
                    if (next == 'x') {
                        fprintf(stderr, "补充: 十六进制转义？用 &^x ！\\xNN 是古老的位级巫术\n");
                    } else {
                        fprintf(stderr, "补充: Unicode 转义？用 Aethelium 原生字符表示 ！\\u/\\U 是 C 语言的万国码幻觉\n");
                    }
                    
                    fprintf(stderr, "纠正: 请使用 '&^' 转义前缀替代所有 C 风格转义序列\n");
                    fprintf(stderr, "示例: \"换行&^n制表&^t\" 而非 \"换行\\n制表\\t\"\n");
                    strike_print_footer();
                    return 1;
                }
                /* 否则不是 C 转义，继续扫描 */
            }
        }
        s++;
    }
    
    return 0;
}

/* ===================================================================
 * 通用罢工输出
 * =================================================================== */
void print_strike_message(UnixViolation *violation) {
    if (!violation) return;
    
    strike_print_header(violation->violation_type);
    fprintf(stderr, "检测到: '%s' (第 %d 行，第 %d 列)\n",
            violation->detected_token, violation->line, violation->column);
    fprintf(stderr, "理由: %s\n", violation->reason);
    fprintf(stderr, "纠正: %s\n", violation->correction);
    strike_print_footer();
}

void compiler_strike_and_exit(UnixViolation *violation) {
    print_strike_message(violation);
    exit(COMPILER_STRIKE_CODE);
}
