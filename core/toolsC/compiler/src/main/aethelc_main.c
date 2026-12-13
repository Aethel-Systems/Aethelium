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
 * Aethel-Systems Aethelium Compiler - Main Driver
 * aethelc: 编译器主入口点
 */
//错误说法：{
/**
 * 从AETB格式中提取纯x86-64机器码 -- 错误
 * 
 * AETB是编译器后端的中间格式，有256字节的头部。 -- 错误
 * 此函数将code section（从0x100偏移开始）提取出来。 -- 错误
 *  -- 错误
 * 用于：AKI/HDA/SRV等格式，这些格式需要纯机器码而非AETB格式。 -- 错误
 * 
 * 参数：
 *   aetb_data: AETB格式的二进制数据指针 -- 错误
 *   aetb_size: 数据大小 -- 错误
 *   code_out: 输出的机器码指针 -- 错误
 *   code_size_out: 输出的机器码大小 -- 错误
 * 
 * 返回：0 成功，-1 失败  -- 错误
 * }
 */
//正确说法：{
/*
 AETB就是AETB，AETB是给iya目录（应用包）中的运行文件准备的，严禁用于中间文件，AethelOS在底层也不存在中间文件，更没有这番理念 -- 正确
 }
*/

#include "aec_lexer.h"
#include "aec_parser.h"
#include "semantic_checker.h"
#include "../frontend/import_resolver.h"
#include "../frontend/artifact_symbols.h"
#include "../frontend/aecf_parser.h"
#include "abi_profile.h"
#include "../frontend/abi_table.h"
#include <libgen.h>
#include <unistd.h>
#include "aec_codegen.h"
#include "let_gen.h"
#include "let_weaver_bridge.h"
#include "../include/aefs.h"
#include "../include/binary_format.h"
#include "../frontend/preprocessor.h"
#include "../frontend/lexer/unix_strike.h"
#include "../formats.h"
/* D-73: the AETB offsets the consumer below walks are frozen in exactly one
 * place -- `formats/aetb_layout.h`.  Never spell one out here. */
#include "aetb_layout.h"
#include "../formats/common/format_common.h"
#include "../formats/efi/pe.h"
#include "../formats/macho/macho_weaver.h"
#include "macho_exec.h"
#include "aecb.h"
#include "sha256.h"
#include "../formats/im4p/im4p_generator.h"
#include "../middleend/builtin_print.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <ctype.h>
#include <dirent.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif
#include <sys/stat.h>
#ifdef _WIN32
/* mingw-w64's winnt.h declares the enumerator `TokenType` inside
 * `_TOKEN_INFORMATION_CLASS`, which collides with the lexer's `TokenType`
 * typedef (aec_lexer.h).  Rename the enumerator for the duration of the
 * include so both declarations can coexist. */
#define TokenType AethelWinNT_TokenType
#include <windows.h>
#undef TokenType
#include <direct.h>
#include <io.h>
#include <fcntl.h>
#define strcasecmp _stricmp
#define mkdir(path) _mkdir(path)
#else
#include <limits.h>
#endif
#include <errno.h>
#include <strings.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

/* Portability: MinGW's `struct dirent` has no `d_type`, so fall back to
 * stat()ing the entry path there. */
#ifdef _WIN32
static int dirent_is_dir(const char *dir, const struct dirent *ent) {
    char path[4096];
    struct stat st;
    snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}
#define DIRENT_IS_DIR(dir, ent) dirent_is_dir((dir), (ent))
#else
#define DIRENT_IS_DIR(dir, ent) ((ent)->d_type == DT_DIR)
#endif

#define MAX_INPUT_FILES 128

/* 编译目标格式 */
#define FORMAT_AETB 0
#define FORMAT_AKI  1
#define FORMAT_SRV  2
#define FORMAT_HDA  3
#define FORMAT_EFI  4        /* UEFI PE32+ 嵌入式 AETB Bootloader */
#define FORMAT_LET  5
#define FORMAT_BIN  6
#define FORMAT_PE   7        /* UEFI PE32+ 工业级应用（新增） */
#define FORMAT_ROM  8        /* ROM 固件镜像（可直接刷写） */
#define FORMAT_MACHO 9       /* 裸机 Mach-O 固件镜像 (Apple Silicon) */
#define FORMAT_IM4P 10       /* Image4 Payload 容器 (iBoot + Apple Silicon) */
#define FORMAT_EXE  11       /* Windows PE32+ Console Executable (独立完整实现) */
#define FORMAT_WSYS 12       /* Windows Kernel Driver (.sys) 格式 */
/* E-0.5 / D-45: `.aeb` is a standalone loadable AETB core.  The core format is
 * byte-for-byte the same as `.aetb`; only the container extension differs (the
 * design document keeps `.aetb` = "always inside a .iya", so it is not changed).
 * It is a distinct compiler target only so that the extension can be sniffed,
 * reported, and asserted. */
#define FORMAT_AEB  13
#define FORMAT_MACOS 14      /* macOS arm64 dynamic MH_EXECUTE (libSystem/dyld) */
#define FORMAT_AECB  15      /* generic .aecb blueprint image */

#define EXE_PORTAL_IAT_MARK_NTWRITEFILE               0x11F1E1A1U
#define EXE_PORTAL_IAT_MARK_NTTERMINATEPROCESS        0x22F2E2A2U
#define EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORY     0x33F3E3B1U
#define EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORYEX   0x33F3E3B2U
#define EXE_HOST_IAT_MARK_NTFREEVIRTUALMEMORY         0x33F3E3B3U
#define EXE_HOST_IAT_MARK_NTPROTECTVIRTUALMEMORY      0x33F3E3B4U
#define EXE_HOST_IAT_MARK_NTQUERYVIRTUALMEMORY        0x33F3E3B5U
#define EXE_HOST_IAT_MARK_NTLOCKVIRTUALMEMORY         0x33F3E3B6U
#define EXE_HOST_IAT_MARK_NTUNLOCKVIRTUALMEMORY       0x33F3E3B7U
#define EXE_HOST_IAT_MARK_NTCREATETHREADEX            0x33F3E3B8U
#define EXE_HOST_IAT_MARK_NTCREATEFILE                0x33F3E3B9U
#define EXE_HOST_IAT_MARK_NTREADFILE                  0x33F3E3BAU
#define EXE_HOST_IAT_MARK_NTCREATEEVENT               0x33F3E3BBU
#define EXE_HOST_IAT_MARK_NTWAITFORSINGLEOBJECT       0x33F3E3BCU
#define EXE_HOST_IAT_MARK_NTDELAYEXECUTION            0x33F3E3BDU
#define EXE_HOST_IAT_MARK_NTREMOVEIOCOMPLETION        0x33F3E3BEU
#define EXE_HOST_IAT_MARK_REGISTERCLASSA              0x44F4E4C1U
#define EXE_HOST_IAT_MARK_CREATEWINDOWEXA             0x44F4E4C2U
#define EXE_HOST_IAT_MARK_DEFWINDOWPROCA              0x44F4E4C3U
#define EXE_HOST_IAT_MARK_SHOWWINDOW                  0x44F4E4C4U
#define EXE_HOST_IAT_MARK_UPDATEWINDOW                0x44F4E4C5U
#define EXE_HOST_IAT_MARK_GETMESSAGEA                 0x44F4E4C6U
#define EXE_HOST_IAT_MARK_TRANSLATEMESSAGE            0x44F4E4C7U
#define EXE_HOST_IAT_MARK_DISPATCHMESSAGEA            0x44F4E4C8U
#define EXE_HOST_IAT_MARK_POSTQUITMESSAGE             0x44F4E4C9U
#define EXE_HOST_IAT_MARK_LOADCURSORA                 0x44F4E4CAU
#define EXE_HOST_IAT_MARK_SETTIMER                    0x44F4E4CBU
#define EXE_HOST_IAT_MARK_KILLTIMER                   0x44F4E4CCU
#define EXE_HOST_IAT_MARK_SETWINDOWTEXTA              0x44F4E4CDU
#define EXE_HOST_IAT_MARK_MESSAGEBOXA                 0x44F4E4CEU
#define EXE_HOST_IAT_MARK_NTSETEVENT                  0x55F5E5D1U
#define EXE_HOST_IAT_MARK_NTRESETEVENT                0x55F5E5D2U
#define EXE_HOST_IAT_MARK_NTWAITFORMULTIPLEOBJECTS    0x55F5E5D3U
#define EXE_HOST_IAT_MARK_NTSIGNALANDWAIT             0x55F5E5D4U
#define EXE_HOST_IAT_MARK_NTOPENPROCESS               0x55F5E5D5U
#define EXE_HOST_IAT_MARK_NTQUERYINFORMATIONPROCESS   0x55F5E5D6U
#define EXE_HOST_IAT_MARK_NTQUERYSYSTEMINFORMATION    0x55F5E5D7U
#define EXE_HOST_IAT_MARK_RTLGETVERSION               0x55F5E5D8U
#define EXE_HOST_IAT_MARK_NTCREATESECTION             0x55F5E5D9U
#define EXE_HOST_IAT_MARK_NTMAPVIEWOFSECTION          0x55F5E5DAU
#define EXE_HOST_IAT_MARK_NTUNMAPVIEWOFSECTION        0x55F5E5DBU
#define EXE_HOST_IAT_MARK_NTQUERYINFORMATIONFILE      0x55F5E5DCU
#define EXE_HOST_IAT_MARK_NTDEVICEIOCONTROLFILE       0x55F5E5DDU
#define EXE_HOST_IAT_MARK_NTOPENFILE                  0x55F5E5DEU
#define EXE_HOST_IAT_MARK_NTCREATEUSERPROCESS         0x55F5E5DFU
#define EXE_HOST_IAT_MARK_LDRLOADDLL                  0x66F6E6A1U
#define EXE_HOST_IAT_MARK_LDRGETPROCEDUREADDRESS      0x66F6E6A2U
#define EXE_HOST_IAT_MARK_RTLINITUNICODESTRING        0x66F6E6A3U
#define EXE_HOST_IAT_MARK_REGISTERHOTKEY              0x66F6E6A4U
#define EXE_HOST_IAT_MARK_UNREGISTERHOTKEY            0x66F6E6A5U
#define EXE_HOST_IAT_MARK_GETCURSORPOS                0x66F6E6A6U
#define EXE_HOST_IAT_MARK_SETWINDOWPOS                0x66F6E6A7U
#define EXE_HOST_IAT_MARK_SETFOREGROUNDWINDOW         0x66F6E6A8U
#define EXE_HOST_IAT_MARK_BRINGWINDOWTOTOP            0x66F6E6A9U
#define EXE_HOST_IAT_MARK_GETSYSTEMMETRICS            0x66F6E6AAU

typedef struct {
    const char *dll_name;
    const char *function_name;
    uint32_t marker;
    int gui_import;
} ExeImportPatchSpec;

static const ExeImportPatchSpec g_exe_import_patch_specs[] = {
    { EXE_IMPORT_NTDLL, "NtWriteFile", EXE_PORTAL_IAT_MARK_NTWRITEFILE, 0 },
    { EXE_IMPORT_NTDLL, "NtTerminateProcess", EXE_PORTAL_IAT_MARK_NTTERMINATEPROCESS, 0 },
    { EXE_IMPORT_NTDLL, "NtAllocateVirtualMemory", EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORY, 0 },
    { EXE_IMPORT_NTDLL, "NtAllocateVirtualMemoryEx", EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORYEX, 0 },
    { EXE_IMPORT_NTDLL, "NtFreeVirtualMemory", EXE_HOST_IAT_MARK_NTFREEVIRTUALMEMORY, 0 },
    { EXE_IMPORT_NTDLL, "NtProtectVirtualMemory", EXE_HOST_IAT_MARK_NTPROTECTVIRTUALMEMORY, 0 },
    { EXE_IMPORT_NTDLL, "NtQueryVirtualMemory", EXE_HOST_IAT_MARK_NTQUERYVIRTUALMEMORY, 0 },
    { EXE_IMPORT_NTDLL, "NtLockVirtualMemory", EXE_HOST_IAT_MARK_NTLOCKVIRTUALMEMORY, 0 },
    { EXE_IMPORT_NTDLL, "NtUnlockVirtualMemory", EXE_HOST_IAT_MARK_NTUNLOCKVIRTUALMEMORY, 0 },
    { EXE_IMPORT_NTDLL, "NtCreateThreadEx", EXE_HOST_IAT_MARK_NTCREATETHREADEX, 0 },
    { EXE_IMPORT_NTDLL, "NtCreateFile", EXE_HOST_IAT_MARK_NTCREATEFILE, 0 },
    { EXE_IMPORT_NTDLL, "NtReadFile", EXE_HOST_IAT_MARK_NTREADFILE, 0 },
    { EXE_IMPORT_NTDLL, "NtCreateEvent", EXE_HOST_IAT_MARK_NTCREATEEVENT, 0 },
    { EXE_IMPORT_NTDLL, "NtSetEvent", EXE_HOST_IAT_MARK_NTSETEVENT, 0 },
    { EXE_IMPORT_NTDLL, "NtResetEvent", EXE_HOST_IAT_MARK_NTRESETEVENT, 0 },
    { EXE_IMPORT_NTDLL, "NtWaitForSingleObject", EXE_HOST_IAT_MARK_NTWAITFORSINGLEOBJECT, 0 },
    { EXE_IMPORT_NTDLL, "NtWaitForMultipleObjects", EXE_HOST_IAT_MARK_NTWAITFORMULTIPLEOBJECTS, 0 },
    { EXE_IMPORT_NTDLL, "NtSignalAndWaitForSingleObject", EXE_HOST_IAT_MARK_NTSIGNALANDWAIT, 0 },
    { EXE_IMPORT_NTDLL, "NtDelayExecution", EXE_HOST_IAT_MARK_NTDELAYEXECUTION, 0 },
    { EXE_IMPORT_NTDLL, "NtRemoveIoCompletion", EXE_HOST_IAT_MARK_NTREMOVEIOCOMPLETION, 0 },
    { EXE_IMPORT_NTDLL, "NtOpenProcess", EXE_HOST_IAT_MARK_NTOPENPROCESS, 0 },
    { EXE_IMPORT_NTDLL, "NtQueryInformationProcess", EXE_HOST_IAT_MARK_NTQUERYINFORMATIONPROCESS, 0 },
    { EXE_IMPORT_NTDLL, "NtQuerySystemInformation", EXE_HOST_IAT_MARK_NTQUERYSYSTEMINFORMATION, 0 },
    { EXE_IMPORT_NTDLL, "RtlGetVersion", EXE_HOST_IAT_MARK_RTLGETVERSION, 0 },
    { EXE_IMPORT_NTDLL, "NtCreateSection", EXE_HOST_IAT_MARK_NTCREATESECTION, 0 },
    { EXE_IMPORT_NTDLL, "NtMapViewOfSection", EXE_HOST_IAT_MARK_NTMAPVIEWOFSECTION, 0 },
    { EXE_IMPORT_NTDLL, "NtUnmapViewOfSection", EXE_HOST_IAT_MARK_NTUNMAPVIEWOFSECTION, 0 },
    { EXE_IMPORT_NTDLL, "NtQueryInformationFile", EXE_HOST_IAT_MARK_NTQUERYINFORMATIONFILE, 0 },
    { EXE_IMPORT_NTDLL, "NtDeviceIoControlFile", EXE_HOST_IAT_MARK_NTDEVICEIOCONTROLFILE, 0 },
    { EXE_IMPORT_NTDLL, "NtOpenFile", EXE_HOST_IAT_MARK_NTOPENFILE, 0 },
    { EXE_IMPORT_NTDLL, "NtCreateUserProcess", EXE_HOST_IAT_MARK_NTCREATEUSERPROCESS, 0 },
    { EXE_IMPORT_NTDLL, "LdrLoadDll", EXE_HOST_IAT_MARK_LDRLOADDLL, 0 },
    { EXE_IMPORT_NTDLL, "LdrGetProcedureAddress", EXE_HOST_IAT_MARK_LDRGETPROCEDUREADDRESS, 0 },
    { EXE_IMPORT_NTDLL, "RtlInitUnicodeString", EXE_HOST_IAT_MARK_RTLINITUNICODESTRING, 0 },
    { EXE_IMPORT_USER32, "RegisterClassA", EXE_HOST_IAT_MARK_REGISTERCLASSA, 1 },
    { EXE_IMPORT_USER32, "CreateWindowExA", EXE_HOST_IAT_MARK_CREATEWINDOWEXA, 1 },
    { EXE_IMPORT_USER32, "DefWindowProcA", EXE_HOST_IAT_MARK_DEFWINDOWPROCA, 1 },
    { EXE_IMPORT_USER32, "ShowWindow", EXE_HOST_IAT_MARK_SHOWWINDOW, 1 },
    { EXE_IMPORT_USER32, "UpdateWindow", EXE_HOST_IAT_MARK_UPDATEWINDOW, 1 },
    { EXE_IMPORT_USER32, "GetMessageA", EXE_HOST_IAT_MARK_GETMESSAGEA, 1 },
    { EXE_IMPORT_USER32, "TranslateMessage", EXE_HOST_IAT_MARK_TRANSLATEMESSAGE, 1 },
    { EXE_IMPORT_USER32, "DispatchMessageA", EXE_HOST_IAT_MARK_DISPATCHMESSAGEA, 1 },
    { EXE_IMPORT_USER32, "PostQuitMessage", EXE_HOST_IAT_MARK_POSTQUITMESSAGE, 1 },
    { EXE_IMPORT_USER32, "LoadCursorA", EXE_HOST_IAT_MARK_LOADCURSORA, 1 },
    { EXE_IMPORT_USER32, "SetTimer", EXE_HOST_IAT_MARK_SETTIMER, 1 },
    { EXE_IMPORT_USER32, "KillTimer", EXE_HOST_IAT_MARK_KILLTIMER, 1 },
    { EXE_IMPORT_USER32, "SetWindowTextA", EXE_HOST_IAT_MARK_SETWINDOWTEXTA, 1 },
    { EXE_IMPORT_USER32, "MessageBoxA", EXE_HOST_IAT_MARK_MESSAGEBOXA, 1 },
    { EXE_IMPORT_USER32, "RegisterHotKey", EXE_HOST_IAT_MARK_REGISTERHOTKEY, 1 },
    { EXE_IMPORT_USER32, "UnregisterHotKey", EXE_HOST_IAT_MARK_UNREGISTERHOTKEY, 1 },
    { EXE_IMPORT_USER32, "GetCursorPos", EXE_HOST_IAT_MARK_GETCURSORPOS, 1 },
    { EXE_IMPORT_USER32, "SetWindowPos", EXE_HOST_IAT_MARK_SETWINDOWPOS, 1 },
    { EXE_IMPORT_USER32, "SetForegroundWindow", EXE_HOST_IAT_MARK_SETFOREGROUNDWINDOW, 1 },
    { EXE_IMPORT_USER32, "BringWindowToTop", EXE_HOST_IAT_MARK_BRINGWINDOWTOTOP, 1 },
    { EXE_IMPORT_USER32, "GetSystemMetrics", EXE_HOST_IAT_MARK_GETSYSTEMMETRICS, 1 }
};

static const char *g_argv0 = "aethelc";

/* Locate a compiler-shipped .ae module (core/runtime/...) using the same
 * installation-relative search order as the ABI profiles. */
static int file_is_readable(const char *path) {
    return path && access(path, R_OK) == 0;
}

/* The executable's own location is the installation anchor.  The core library
 * is always <install-root>/Library -- never a cwd guess and never an
 * environment variable.  This is what makes the portable repository work
 * after setup.sh/setup.bat has put the AELibrary checkout there. */
static int aethel_executable_path(char *out, size_t out_size) {
    if (!out || out_size == 0) return -1;
    out[0] = '\0';
#ifdef _WIN32
    {
        DWORD n = GetModuleFileNameA(NULL, out, (DWORD)out_size);
        if (n == 0 || n >= out_size) {
            snprintf(out, out_size, "%s", g_argv0 ? g_argv0 : "aethelc.exe");
        }
        return 0;
    }
#elif defined(__APPLE__)
    {
        char raw[PATH_MAX];
        uint32_t size = (uint32_t)sizeof(raw);
        char resolved[PATH_MAX];
        if (_NSGetExecutablePath(raw, &size) == 0 && realpath(raw, resolved)) {
            snprintf(out, out_size, "%s", resolved);
        } else if (g_argv0 && realpath(g_argv0, resolved)) {
            snprintf(out, out_size, "%s", resolved);
        } else {
            snprintf(out, out_size, "%s", g_argv0 ? g_argv0 : "aethelc");
        }
        return 0;
    }
#else
    {
        char raw[4096];
        ssize_t n = readlink("/proc/self/exe", raw, sizeof(raw) - 1);
        if (n > 0) {
            raw[n] = '\0';
            snprintf(out, out_size, "%s", raw);
        } else if (g_argv0 && realpath(g_argv0, raw)) {
            snprintf(out, out_size, "%s", raw);
        } else {
            snprintf(out, out_size, "%s", g_argv0 ? g_argv0 : "aethelc");
        }
        return 0;
    }
#endif
}

static void path_parent_inplace(char *path) {
    char *slash;
    char *backslash;
    if (!path || !path[0]) return;
    slash = strrchr(path, '/');
    backslash = strrchr(path, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
    if (!slash) {
        path[0] = '\0';
        return;
    }
    if (slash == path) {
        path[1] = '\0';
        return;
    }
    *slash = '\0';
}

/* Locate the AELibrary root that belongs to this compiler installation.
 * Search order is entirely installation-relative: the executable's directory,
 * its parents (build/output -> build -> install root), and the conventional
 * lib/share install prefixes. */
static int find_aelibrary_root(char *out, size_t out_size) {
    char exe[4096];
    char dir[4096];
    char candidate[8192];
    int depth;
    if (!out || out_size == 0) return -1;
    out[0] = '\0';
    if (aethel_executable_path(exe, sizeof(exe)) != 0 || !exe[0]) {
        snprintf(exe, sizeof(exe), "%s", g_argv0 ? g_argv0 : "aethelc");
    }
    snprintf(dir, sizeof(dir), "%s", exe);
    path_parent_inplace(dir);

    for (depth = 0; depth < 6 && dir[0]; depth++) {
        const char *suffixes[] = {
            "/Library/Library.aecf",
            "/lib/aethelium/Library/Library.aecf",
            "/share/aethelium/Library/Library.aecf",
            "/local/lib/aethelium/Library/Library.aecf"
        };
        size_t i;
        for (i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
            const char *suffix = suffixes[i];
            size_t need = strlen(dir) + strlen(suffix) + 1;
            if (need > sizeof(candidate)) continue;
            snprintf(candidate, sizeof(candidate), "%s%s", dir, suffix);
            if (file_is_readable(candidate)) {
                char root_dir[4096];
                snprintf(root_dir, sizeof(root_dir), "%s", candidate);
                path_parent_inplace(root_dir);
                snprintf(out, out_size, "%s", root_dir);
                return 0;
            }
        }
        path_parent_inplace(dir);
    }
    return -1;
}
static int library_manifest_lookup(const char *root, const char *target,
                                   const char *key, char *out, size_t out_size) {
    char path[2048], line[1024];
    FILE *f;
    int in_target = 0;
    if (!root || !target || !key || !out || out_size == 0) return -1;
    snprintf(path, sizeof(path), "%s/Library.aecf", root);
    f = fopen(path, "r");
    if (!f) return -1;
    while (fgets(line, sizeof(line), f)) {
        char *t = line;
        char *close;
        while (*t == ' ' || *t == '\t') t++;
        if (!strncmp(t, "> [Target/", 10)) {
            close = strchr(t, ']');
            if (close) {
                *close = '\0';
                in_target = (strcasecmp(t + 10, target) == 0);
            }
            continue;
        }
        if (!in_target) continue;
        if (*t == '[') {
            char *k = t + 1;
            char *kc = strchr(k, ']');
            char *v;
            if (!kc) continue;
            *kc = '\0';
            if (strcasecmp(k, key) != 0) continue;
            v = kc + 1;
            while (*v == ' ' || *v == '\t' || *v == ':') v++;
            if (*v == '[') {
                char *vc = strchr(v, ']');
                char *end;
                if (!vc) continue;
                v++;
                end = vc;
                while (end > v && (end[-1] == ' ' || end[-1] == '\t')) end--;
                {
                    size_t n = (size_t)(end - v);
                    if (n >= out_size) n = out_size - 1;
                    memcpy(out, v, n);
                    out[n] = '\0';
                }
            } else {
                snprintf(out, out_size, "%s", v);
            }
            fclose(f);
            return 0;
        }
    }
    fclose(f);
    return -1;
}


/* ------------------------------------------------------------------------- */
/* AECF / Library manifest module map                                         */
/* ------------------------------------------------------------------------- */
/*
 * AELibrary is the core library and its Library.aecf owns the *logical* module
 * names.  `CORE\String` never becomes a filesystem path by string surgery:
 * CORE is only a prefix, and `String` is looked up here.
 *
 *   > [Module]
 *   [String]: [Core/String.ae]
 *
 *   > [Target/Darwin]
 *   [Module/IO/File]: [Darwin/Core/IO/File.ae]
 *
 * Target entries override global entries.  A third-party package uses the same
 * [Module] / [Target/X] shape in its Package.aecf, so one resolver serves both.
 */
#define MANIFEST_MAX_MODULES 512

typedef struct {
    char name[256];
    char path[2048];
} ManifestModuleEntry;

static char *manifest_trim(char *s) {
    char *end;
    if (!s) return s;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return s;
    end = s + strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end)) end--;
    end[1] = '\0';
    return s;
}

static void manifest_strip_comment(char *line) {
    char *p;
    if (!line) return;
    for (p = line; (p = strstr(p, "//")) != NULL; p += 2) {
        if (p == line || isspace((unsigned char)p[-1])) { *p = '\0'; return; }
    }
}

static int manifest_bracket(const char *line, char *out, size_t out_size) {
    const char *open = line;
    const char *close;
    size_t n;
    if (!line || !out || out_size == 0) return -1;
    while (*open && isspace((unsigned char)*open)) open++;
    if (*open != '[') return -1;
    close = strchr(open, ']');
    if (!close) return -1;
    n = (size_t)(close - open - 1);
    if (n >= out_size) n = out_size - 1;
    memcpy(out, open + 1, n);
    out[n] = '\0';
    {
        char *t = manifest_trim(out);
        if (t != out) memmove(out, t, strlen(t) + 1);
    }
    return 0;
}

/* Translate one AECF path value against a manifest directory.  `>` routing is
 * the AethelOS spelling; raw paths are accepted for third-party manifests. */
static int manifest_resolve_path(const char *raw, const char *base_dir,
                                 char *out, size_t out_size) {
    char tmp[4096];
    char joined[4096];
    const char *rest = NULL;
    size_t i, n = 0;
    if (!raw || !out || out_size == 0) return -1;
    out[0] = '\0';
    if (!strncmp(raw, ">:home-", 7)) {
        const char *home = getenv("HOME");
        if (!home) home = getenv("USERPROFILE");
        if (!home) home = ".";
        snprintf(tmp, sizeof(tmp), "%s/", home);
        rest = raw + 7;
    } else if (!strncmp(raw, ">|-", 3)) {
        snprintf(tmp, sizeof(tmp), "/");
        rest = raw + 3;
    } else if (!strncmp(raw, ">:", 2)) {
        tmp[0] = '\0';
        rest = raw + 2;
    } else {
        snprintf(tmp, sizeof(tmp), "%s", raw);
    }
    if (rest) {
        n = strlen(tmp);
        for (i = 0; rest[i] && n + 1 < sizeof(tmp); i++) {
            tmp[n++] = (rest[i] == '-') ? '/' : rest[i];
        }
        tmp[n] = '\0';
    }
    if (tmp[0] == '\0') return -1;
    if (tmp[0] == '/' || (isalpha((unsigned char)tmp[0]) && tmp[1] == ':')) {
        snprintf(out, out_size, "%s", tmp);
        return 0;
    }
    if (base_dir && base_dir[0]) {
        snprintf(joined, sizeof(joined), "%s/%s", base_dir, tmp);
    } else {
        snprintf(joined, sizeof(joined), "%s", tmp);
    }
    snprintf(out, out_size, "%s", joined);
    return 0;
}

/* Return the target spelling used in Library.aecf / Package.aecf. */
static const char *manifest_target_name(int target_format, const void *aecb_doc) {
    switch (target_format) {
        case FORMAT_MACOS: return "Darwin";
        case FORMAT_EXE:
        case FORMAT_WSYS: return "Windows";
        case FORMAT_EFI:
        case FORMAT_PE: return "UEFI";
        case FORMAT_AECB: {
            const AecbDocument *doc = (const AecbDocument *)aecb_doc;
            const char *runtime = doc ? aecb_runtime(doc) : NULL;
            if (runtime && strcasecmp(runtime, "darwin") == 0) return "Darwin";
            if (runtime && strcasecmp(runtime, "windows") == 0) return "Windows";
            return "Linux";
        }
        default: return "Linux";
    }
}

static int manifest_module_lookup(const char *manifest_path, const char *target,
                                  const char *logical, char *out, size_t out_size) {
    FILE *f;
    char line[4096];
    char base_dir[2048];
    char section[256];
    int in_module = 0;
    int in_target = 0;
    ManifestModuleEntry *entries;
    size_t count = 0;
    size_t i;
    int rc = -1;
    if (!manifest_path || !logical || !out || out_size == 0) return -1;
    out[0] = '\0';
    entries = (ManifestModuleEntry *)calloc(MANIFEST_MAX_MODULES, sizeof(*entries));
    if (!entries) return -1;
    snprintf(base_dir, sizeof(base_dir), "%s", manifest_path);
    path_parent_inplace(base_dir);
    f = fopen(manifest_path, "r");
    if (!f) { free(entries); return -1; }
    while (fgets(line, sizeof(line), f)) {
        char *t;
        manifest_strip_comment(line);
        t = manifest_trim(line);
        if (!*t) continue;
        if (*t == '>') {
            char name[256];
            if (manifest_bracket(t + 1, name, sizeof(name)) != 0) continue;
            in_module = (strcasecmp(name, "Module") == 0);
            in_target = (!strncasecmp(name, "Target/", 7) &&
                         strcasecmp(name + 7, target) == 0);
            snprintf(section, sizeof(section), "%s", name);
            continue;
        }
        if (!in_module && !in_target) continue;
        {
            char *colon = strchr(t, ':');
            char *k;
            char *v;
            char key[256];
            char path[2048];
            if (!colon) continue;
            *colon = '\0';
            k = manifest_trim(t);
            v = manifest_trim(colon + 1);
            if (*k != '[') continue;
            if (manifest_bracket(k, key, sizeof(key)) != 0) continue;
            if (in_target) {
                size_t kn = strlen(key);
                size_t ki;
                for (ki = 0; ki < kn; ki++) if (key[ki] == '\\') key[ki] = '/';
                if (strncasecmp(key, "Module/", 7) != 0) continue;
                memmove(key, key + 7, strlen(key + 7) + 1);
            } else {
                size_t kn = strlen(key);
                size_t ki;
                for (ki = 0; ki < kn; ki++) if (key[ki] == '\\') key[ki] = '/';
            }
            {
                char raw[2048];
                char *rawp = v;
                size_t rn;
                if (*rawp == '[') {
                    char *close = strrchr(rawp, ']');
                    if (!close) continue;
                    rawp++;
                    rn = (size_t)(close - rawp);
                } else {
                    rn = strlen(rawp);
                }
                if (rn >= sizeof(raw)) rn = sizeof(raw) - 1;
                memcpy(raw, rawp, rn);
                raw[rn] = '\0';
                {
                    char *rt = manifest_trim(raw);
                    if (rt != raw) memmove(raw, rt, strlen(rt) + 1);
                }
                if (manifest_resolve_path(raw, base_dir, path, sizeof(path)) != 0) continue;
            }
            /* Target overrides win; keep the first entry per name. */
            {
                int found = 0;
                for (i = 0; i < count; i++) {
                    if (strcasecmp(entries[i].name, key) == 0) { found = 1; break; }
                }
                if (!found && count < MANIFEST_MAX_MODULES) {
                    snprintf(entries[count].name, sizeof(entries[count].name), "%s", key);
                    snprintf(entries[count].path, sizeof(entries[count].path), "%s", path);
                    count++;
                } else if (found && in_target) {
                    snprintf(entries[i].path, sizeof(entries[i].path), "%s", path);
                }
            }
        }
    }
    fclose(f);
    for (i = 0; i < count; i++) {
        if (strcasecmp(entries[i].name, logical) == 0) {
            snprintf(out, out_size, "%s", entries[i].path);
            rc = 0;
            break;
        }
    }
    free(entries);
    (void)section;
    return rc;
}

static int resolve_tool_ae_file(const char *relative, char *out, size_t out_size) {
    const char *env = getenv("AETHELIUM_RUNTIME_DIR");
    char candidate[1024];
    char exe_dir[1024];
    char *slash;
    if (!relative || !out || out_size == 0) return -1;
    if (env && env[0]) {
        snprintf(candidate, sizeof(candidate), "%s/%s", env, relative);
        if (access(candidate, R_OK) == 0) { snprintf(out, out_size, "%s", candidate); return 0; }
    }
    snprintf(candidate, sizeof(candidate), "core/%s", relative);
    if (access(candidate, R_OK) == 0) { snprintf(out, out_size, "%s", candidate); return 0; }
    snprintf(candidate, sizeof(candidate), "%s", relative);
    if (access(candidate, R_OK) == 0) { snprintf(out, out_size, "%s", candidate); return 0; }
    if (g_argv0 && g_argv0[0]) {
        snprintf(exe_dir, sizeof(exe_dir), "%s", g_argv0);
        slash = strrchr(exe_dir, '/');
        if (slash) *slash = '\0'; else snprintf(exe_dir, sizeof(exe_dir), ".");
        snprintf(candidate, sizeof(candidate), "%s/../../core/%s", exe_dir, relative);
        if (access(candidate, R_OK) == 0) { snprintf(out, out_size, "%s", candidate); return 0; }
        snprintf(candidate, sizeof(candidate), "%s/../share/aethelium/%s", exe_dir, relative);
        if (access(candidate, R_OK) == 0) { snprintf(out, out_size, "%s", candidate); return 0; }
    }
    return -1;
}

static int create_temp_file_path(char *path_out, size_t path_out_sz, const char *prefix) {
    if (!path_out || path_out_sz == 0 || !prefix) {
        return -1;
    }
#ifdef _WIN32
    {
        const char *tmp_dir;
        int n;
        int temp_handle;

        tmp_dir = getenv("TEMP");
        if (!tmp_dir || tmp_dir[0] == '\0') {
            tmp_dir = getenv("TMP");
        }
        if (!tmp_dir || tmp_dir[0] == '\0') {
            tmp_dir = ".";
        }
        n = snprintf(path_out, path_out_sz, "%s\\%s-XXXXXX", tmp_dir, prefix);
        if (n < 0 || (size_t)n >= path_out_sz) {
            return -1;
        }
        if (_mktemp_s(path_out, path_out_sz) != 0) {
            return -1;
        }
        temp_handle = _open(path_out, _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
        if (temp_handle < 0) {
            unlink(path_out);
            return -1;
        }
        return temp_handle;
    }
#else
    {
        int n;
        n = snprintf(path_out, path_out_sz, "/tmp/%s-XXXXXX", prefix);
        if (n < 0 || (size_t)n >= path_out_sz) {
            return -1;
        }
        return mkstemp(path_out);
    }
#endif
}

static EXE_Section_Data *find_exe_section(EXE_Binary_Weaver_Context *ctx, const char *name) {
    uint32_t i;
    if (!ctx || !name) return NULL;
    for (i = 0; i < ctx->section_count; ++i) {
        if (strncmp(ctx->sections[i].name, name, sizeof(ctx->sections[i].name)) == 0) {
            return &ctx->sections[i];
        }
    }
    return NULL;
}

static uint32_t find_exe_import_iat_rva(const EXE_Binary_Weaver_Context *ctx,
                                        const char *dll_name,
                                        const char *function_name) {
    uint32_t i;
    if (!ctx || !dll_name || !function_name) return 0U;
    for (i = 0; i < ctx->import_library_count; ++i) {
        uint32_t j;
        const EXE_Import_Library *lib = &ctx->imports[i];
        if (strncmp(lib->dll_name, dll_name, sizeof(lib->dll_name)) != 0) continue;
        for (j = 0; j < lib->function_count; ++j) {
            if (strncmp(lib->functions[j].function_name, function_name, sizeof(lib->functions[j].function_name)) == 0) {
                return lib->functions[j].iat_rva;
            }
        }
    }
    return 0U;
}

static int exe_code_contains_marker(const uint8_t *code, size_t code_size, uint32_t marker) {
    size_t i;
    if (!code || code_size < 4) return 0;
    for (i = 0; i + 4 <= code_size; ++i) {
        uint32_t value = ((uint32_t)code[i]) |
                         ((uint32_t)code[i + 1] << 8) |
                         ((uint32_t)code[i + 2] << 16) |
                         ((uint32_t)code[i + 3] << 24);
        if (value == marker) return 1;
    }
    return 0;
}

static void exe_import_dll_name(const char *in, char *out, size_t out_size) {
    const char *base;
    size_t n;
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!in || !in[0]) return;
    base = strrchr(in, '/');
    base = base ? base + 1 : in;
    base = strrchr(base, '\\') ? strrchr(base, '\\') + 1 : base;
    n = strlen(base);
    if (n + 5 > out_size) n = out_size - 5;
    memcpy(out, base, n);
    out[n] = '\0';
    if (!strchr(out, '.')) strncat(out, ".dll", out_size - strlen(out) - 1);
}

static void write_u32le_at(uint8_t *data, size_t size, size_t off, uint32_t v) {
    if (!data || off + 4 > size) return;
    data[off + 0] = (uint8_t)(v & 0xFF);
    data[off + 1] = (uint8_t)((v >> 8) & 0xFF);
    data[off + 2] = (uint8_t)((v >> 16) & 0xFF);
    data[off + 3] = (uint8_t)((v >> 24) & 0xFF);
}

static int exe_code_uses_gui_imports(const uint8_t *code, size_t code_size) {
    size_t i;
    for (i = 0; i < sizeof(g_exe_import_patch_specs) / sizeof(g_exe_import_patch_specs[0]); ++i) {
        if (!g_exe_import_patch_specs[i].gui_import) continue;
        if (exe_code_contains_marker(code, code_size, g_exe_import_patch_specs[i].marker)) {
            return 1;
        }
    }
    return 0;
}

static int exe_name_equals_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        int ca = (*a >= 'A' && *a <= 'Z') ? (*a + 32) : *a;
        int cb = (*b >= 'A' && *b <= 'Z') ? (*b + 32) : *b;
        if (ca != cb) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* True when a registered PE import library is a GUI toolkit DLL.
 *
 * `exe_code_uses_gui_imports` looks for in-code markers from the legacy portal
 * import table.  AELibrary instead binds user32/gdi32/dwmapi through real AECB
 * [Dll/...] contracts, which produce ordinary FF 15 IAT call sites, so the
 * marker scan cannot see them and every AethUI app was linked as a CONSOLE
 * image (a black console window beside the real window).  Ask the registered
 * imports directly. */
static int exe_imports_use_gui(CodeGenerator *gen) {
    static const char *gui_dlls[] = {
        "user32", "gdi32", "dwmapi", "comctl32", "uxtheme",
        "d3d11", "d3d12", "dcomp", "d2d1", "gdiplus"
    };
    size_t count = 0;
    size_t i;
    size_t k;
    const CodegenPeImportCall *calls;
    if (!gen) return 0;
    calls = codegen_pe_import_calls(gen, &count);
    for (i = 0; i < count; i++) {
        char base[128];
        const char *name = calls[i].dll ? calls[i].dll : "";
        const char *slice = strrchr(name, '\\');
        char *slash;
        size_t len;
        slice = slice ? slice + 1 : name;
        slash = strrchr(slice, '/');
        if (slash) slice = slash + 1;
        snprintf(base, sizeof(base), "%s", slice);
        len = strlen(base);
        if (len > 4 && exe_name_equals_ci(base + len - 4, ".dll")) base[len - 4] = '\0';
        for (k = 0; k < sizeof(gui_dlls) / sizeof(gui_dlls[0]); k++) {
            if (exe_name_equals_ci(base, gui_dlls[k])) return 1;
        }
    }
    return 0;
}

static int patch_exe_portal_iat_displacements(uint8_t *code, size_t code_size, uint32_t text_rva, const EXE_Binary_Weaver_Context *ctx) {
    size_t i;
    size_t patched = 0;
    if (!code || code_size < 4 || text_rva == 0U || !ctx) {
        return -1;
    }
    for (i = 0; i + 4 <= code_size; ++i) {
        uint32_t marker = ((uint32_t)code[i]) |
                          ((uint32_t)code[i + 1] << 8) |
                          ((uint32_t)code[i + 2] << 16) |
                          ((uint32_t)code[i + 3] << 24);
        size_t j;
        for (j = 0; j < sizeof(g_exe_import_patch_specs) / sizeof(g_exe_import_patch_specs[0]); ++j) {
            if (marker == g_exe_import_patch_specs[j].marker) {
                uint32_t target_rva = find_exe_import_iat_rva(ctx,
                                                              g_exe_import_patch_specs[j].dll_name,
                                                              g_exe_import_patch_specs[j].function_name);
                int32_t disp32;
                if (target_rva == 0U) {
                    return -1;
                }
                disp32 = (int32_t)((int64_t)target_rva - ((int64_t)text_rva + (int64_t)i + 4));
                code[i + 0] = (uint8_t)(disp32 & 0xFF);
                code[i + 1] = (uint8_t)((disp32 >> 8) & 0xFF);
                code[i + 2] = (uint8_t)((disp32 >> 16) & 0xFF);
                code[i + 3] = (uint8_t)((disp32 >> 24) & 0xFF);
                patched++;
                i += 3;
                break;
            }
        }
    }
    /* 强制返回0：哪怕没有任何 IAT 魔数也意味着该程序没有直接依赖外部符号，这是完全合法的 */
    return 0;
}

// ============================================================================
// 二进制格式生成函数 - 直接从编译输出生成目标格式
// ============================================================================

// ============================================================================
// 从二进制数据中提取三个Zone的辅助函数
// ============================================================================

static int extract_zones_from_binary(const uint8_t *binary_data, size_t binary_size,
                                    const uint8_t **code_out, size_t *code_size_out,
                                    const uint8_t **mirror_out, size_t *mirror_size_out,
                                    const uint8_t **constant_out, size_t *constant_size_out) {
    if (!binary_data || binary_size < AETHEL_HEADER_SIZE) {
        fprintf(stderr, "Error: Invalid binary data size\n");
        return -1;
    }
    
    /* 从数据中读取header */
    AethelBinaryHeader *hdr = (AethelBinaryHeader *)binary_data;
    
    /* 提取ActFlow Zone */
    if (hdr->act_flow_size > 0 && hdr->act_flow_offset + hdr->act_flow_size <= binary_size) {
        *code_out = binary_data + hdr->act_flow_offset;
        *code_size_out = hdr->act_flow_size;
    } else {
        *code_out = NULL;
        *code_size_out = 0;
    }
    
    /* 提取MirrorState Zone */
    if (hdr->mirror_state_size > 0 && hdr->mirror_state_offset + hdr->mirror_state_size <= binary_size) {
        *mirror_out = binary_data + hdr->mirror_state_offset;
        *mirror_size_out = hdr->mirror_state_size;
    } else {
        *mirror_out = NULL;
        *mirror_size_out = 0;
    }
    
    /* 提取ConstantTruth Zone */
    if (hdr->constant_truth_size > 0 && hdr->constant_truth_offset + hdr->constant_truth_size <= binary_size) {
        *constant_out = binary_data + hdr->constant_truth_offset;
        *constant_size_out = hdr->constant_truth_size;
    } else {
        *constant_out = NULL;
        *constant_size_out = 0;
    }
    
    return 0;
}

/* PE 格式已迁移到模块化pe_gen.c中实现 */



/* ============================================================================
 * RETIRED / DO-NOT-WIRE.
 *
 * `.ae -> .aki` is `aki_generate_image()` (`formats/aki/aki_gen.c`, which builds
 * the buffers in C) followed by `weave_aki_structure()`
 * (`core/toolsASM/src/core/binary_weaver.asm`, which writes the header, the zone
 * layout and the file).  That pair is the authoritative direct path and it is
 * boot-verified: AethelOS loads `.aki` images produced by it (owner acceptance:
 * "Kernel ready.").
 *
 * This function is a leftover from before that pair existed.  It has ZERO
 * callers, and if anyone wires it up it produces an AKI whose header does not
 * follow `aki_header_t`:
 *   - the zone table is right (act/flow 0x40/0x48, mirror/state 0x50/0x58,
 *     constant/truth 0x60/0x68), but
 *   - build/timestamp, build/version and compiler/version are written at
 *     0xE0/0xE8/0xEC, which are the AETB positions, while `aki_header_t`
 *     declares them at 0xC8/0xD0/0xD4, and
 *   - the "checksum" at 0xD8 is an XOR of the header bytes, not CRC32.
 *
 * The owner's standing rule is that a source file is deleted only when it is
 * useless; a retired path is therefore kept and made to FAIL LOUDLY instead of
 * being removed here.  Deletion is the owner's call.
 * ========================================================================== */
static int __attribute__((unused)) generate_aki_image_from_buffer(const char *output_file, const uint8_t *code, size_t code_size) {
    fprintf(stderr,
            "[AKI] REFUSED: this is the retired hard-coded AKI header writer.\n"
            "      `.ae -> .aki` is served by `aki_generate_image()` +\n"
            "      `weave_aki_structure()`, which is the boot-verified path.\n"
            "      This function writes build/version at the AETB offsets\n"
            "      (0xE0/0xE8/0xEC, aki_header_t says 0xC8/0xD0/0xD4) and an XOR\n"
            "      instead of CRC32, so it must never produce an artifact.\n"
            "      See docs/E0-COMPILER.md §8.6.\n");
    (void)output_file;
    (void)code;
    (void)code_size;
    return -1;
}

static int __attribute__((unused))
generate_aki_image_from_buffer_unused_body(const char *output_file, const uint8_t *code, size_t code_size) {
    FILE *out = fopen(output_file, "wb");
    if (!out) {
        fprintf(stderr, "Error: Cannot create output file '%s'\n", output_file);
        return 1;
    }
    
    /* 检测输入是否为AETB格式 - 如果是则提取机器码 */
    const uint8_t *actflow_code = code;
    size_t actflow_size = code_size;
    int aetb_detected = 0;
    
    if (code_size >= 128) {
        uint32_t magic = *(uint32_t*)code;
        if (magic == AETB_MAGIC) {
            aetb_detected = 1;
            /* AETB格式：读取code_size从偏移0x14处 (小端序32位) */
            uint32_t aetb_code_size = *(uint32_t*)&code[0x14];
            
            fprintf(stderr, "[DEBUG] Detected AETB format; code_size_in_header=%u\n", aetb_code_size);
            
            /* 验证code_size不超过AETB文件大小 */
            if (0x80 + aetb_code_size <= code_size) {
                /* 提取实际的x86-64机器码（从偏移0x80 = 128字节之后） */
                actflow_code = &code[0x80];
                actflow_size = aetb_code_size;
                
                if (actflow_size == 0) {
                    /* 如果AETB内的code_size为0，使用整个剩余size */
                    actflow_size = code_size - 0x80;
                }
                fprintf(stderr, "[DEBUG] Extracted x86-64 code: %zu bytes\n", actflow_size);
            }
        }
    }
    
    if (!aetb_detected) {
        fprintf(stderr, "[DEBUG] No AETB detected; using code directly: %zu bytes\n", code_size);
    }
    
    /* 构建标准 256 字节 AKI 头部 */
    uint8_t header[256] = {0};
    
    /* 0x00-0x03: 魔数 */
    header[0] = 0x41;  /* A */
    header[1] = 0x4b;  /* K */
    header[2] = 0x49;  /* I */
    header[3] = 0x21;  /* ! */
    
    /* 0x04-0x07: 版本 */
    uint32_t version = 1;
    memcpy(&header[4], &version, 4);
    
    /* 0x40-0x47: ActFlow offset (紧跟头部) */
    uint64_t act_flow_offset = 256;
    memcpy(&header[0x40], &act_flow_offset, 8);
    
    /* 0x48-0x4F: ActFlow size (提取的机器码) */
    uint64_t act_flow_size = actflow_size;
    memcpy(&header[0x48], &act_flow_size, 8);
    
    /* 0x50-0x57: MirrorState offset (紧跟ActFlow) */
    uint64_t mirror_state_offset = 256 + actflow_size;
    memcpy(&header[0x50], &mirror_state_offset, 8);
    
    /* 0x58-0x5F: MirrorState size (暂为0，由.ae编译扩展) */
    uint64_t mirror_state_size = 0;
    memcpy(&header[0x58], &mirror_state_size, 8);
    
    /* 0x60-0x67: ConstantTruth offset (紧跟MirrorState) */
    uint64_t constant_truth_offset = 256 + actflow_size;
    memcpy(&header[0x60], &constant_truth_offset, 8);
    
    /* 0x68-0x6F: ConstantTruth size (暂为0，由.ae编译扩展) */
    uint64_t constant_truth_size = 0;
    memcpy(&header[0x68], &constant_truth_size, 8);
    
    /* 0xD8-0xDB: Header CRC */
    uint32_t header_crc = 0;
    for (int i = 0; i < 0xD8; i++) {
        header_crc ^= header[i];
    }
    memcpy(&header[0xD8], &header_crc, 4);
    
    /* 0xE0-0xE7: Build timestamp */
    uint64_t build_time = time(NULL);
    memcpy(&header[0xE0], &build_time, 8);
    
    /* 0xE8-0xEB: Build version */
    uint32_t build_version = 1;
    memcpy(&header[0xE8], &build_version, 4);
    
    /* 0xEC-0xEF: Compiler version */
    uint32_t compiler_version = 2;  /* Pure AE compilation chain */
    memcpy(&header[0xEC], &compiler_version, 4);
    
    /* 写入 256 字节头部 */
    if (fwrite(header, 1, 256, out) != 256) {
        fprintf(stderr, "Error: Failed to write AKI header\n");
        fclose(out);
        return 1;
    }
    
    /* 写入 ActFlow 段 (AE编译产生的x86-64机器码，零C代码) */
    if (actflow_code && actflow_size > 0) {
        if (fwrite(actflow_code, 1, actflow_size, out) != actflow_size) {
            fprintf(stderr, "Error: Failed to write ActFlow segment\n");
            fclose(out);
            return 1;
        }
    }
    
    /* MirrorState和ConstantTruth留待后续.ae编译扩展 */
    
    fclose(out);
    return 0;
}


/* RETIRED / DO-NOT-WIRE -- see the banner on `generate_aki_image_from_buffer`.
 * Zero callers; refuses instead of emitting (docs/E0-COMPILER.md §8.6). */
static int __attribute__((unused)) generate_aki_image(const char *input_file, const char *output_file) {
    fprintf(stderr,
            "[AKI] REFUSED: retired AKI writer (zero callers).  `.ae -> .aki` goes\n"
            "      through `aki_generate_image()` + `weave_aki_structure()`.\n");
    (void)input_file;
    (void)output_file;
    return -1;
}

static int __attribute__((unused))
generate_aki_image_unused_body(const char *input_file, const char *output_file) {
    // 读取编译产生的二进制
    FILE *in = fopen(input_file, "rb");
    if (!in) {
        fprintf(stderr, "Error: Cannot read compiled binary '%s'\n", input_file);
        return 1;
    }
    
    // 获取大小
    fseek(in, 0, SEEK_END);
    size_t code_size = ftell(in);
    fseek(in, 0, SEEK_SET);
    
    // 读取二进制
    uint8_t *code = malloc(code_size);
    if (!code) {
        fprintf(stderr, "Error: Out of memory\n");
        fclose(in);
        return 1;
    }
    
    if (fread(code, 1, code_size, in) != code_size) {
        fprintf(stderr, "Error: Failed to read compiled binary\n");
        free(code);
        fclose(in);
        return 1;
    }
    fclose(in);
    
    FILE *out = fopen(output_file, "wb");
    if (!out) {
        fprintf(stderr, "Error: Cannot create output file '%s'\n", output_file);
        free(code);
        return 1;
    }
    
    /* 检测输入是否为AETB格式 - 如果是则提取机器码 */
    const uint8_t *actflow_code = code;
    size_t actflow_size = code_size;
    
    if (code_size >= 128) {
        uint32_t magic = *(uint32_t*)code;
        if (magic == AETB_MAGIC) {
            /* AETB格式：读取code_size从偏移0x14处 (小端序32位) */
            uint32_t aetb_code_size = *(uint32_t*)&code[0x14];
            
            /* 验证code_size不超过AETB文件大小 */
            if (0x80 + aetb_code_size <= code_size) {
                /* 提取实际的x86-64机器码（从偏移0x80 = 128字节之后） */
                actflow_code = &code[0x80];
                actflow_size = aetb_code_size;
                
                if (actflow_size == 0) {
                    /* 如果AETB内的code_size为0，使用整个剩余size */
                    actflow_size = code_size - 0x80;
                }
            }
        }
    }
    
    /* 构建标准 256 字节 AKI 头部（按文档规范） */
    uint8_t header[256] = {0};
    
    /* 0x00-0x03: 魔数 */
    header[0] = 0x41;   /* A */
    header[1] = 0x4b;   /* K */
    header[2] = 0x49;   /* I */
    header[3] = 0x21;   /* ! */
    
    /* 0x04-0x07: 版本 */
    uint32_t version = 1;
    memcpy(&header[4], &version, 4);
    
    /* 0x40-0x47: ActFlow offset */
    uint64_t act_flow_offset = 256;
    memcpy(&header[0x40], &act_flow_offset, 8);
    
    /* 0x48-0x4F: ActFlow size */
    uint64_t act_flow_size = actflow_size;
    memcpy(&header[0x48], &act_flow_size, 8);
    
    /* 0x50-0x57: MirrorState offset */
    uint64_t mirror_state_offset = 256 + actflow_size;
    memcpy(&header[0x50], &mirror_state_offset, 8);
    
    /* 0x58-0x5F: MirrorState size (暂为0) */
    uint64_t mirror_state_size = 0;
    memcpy(&header[0x58], &mirror_state_size, 8);
    
    /* 0x60-0x67: ConstantTruth offset */
    uint64_t constant_truth_offset = 256 + actflow_size;
    memcpy(&header[0x60], &constant_truth_offset, 8);
    
    /* 0x68-0x6F: ConstantTruth size (暂为0) */
    uint64_t constant_truth_size = 0;
    memcpy(&header[0x68], &constant_truth_size, 8);
    
    /* 写入 256 字节头部 */
    if (fwrite(header, 1, 256, out) != 256) {
        fprintf(stderr, "Error: Failed to write AKI header\n");
        free(code);
        fclose(out);
        return 1;
    }
    
    /* 写入 ActFlow 段 (AE编译产生的x86-64机器码) */
    if (actflow_code && actflow_size > 0) {
        if (fwrite(actflow_code, 1, actflow_size, out) != actflow_size) {
            fprintf(stderr, "Error: Failed to write ActFlow segment\n");
            free(code);
            fclose(out);
            return 1;
        }
    }
    
    fclose(out);
    free(code);
    
    return 0;
}

/* 验证内核：禁止 C 导出 */
static int validate_no_foreign_c(const char *source_file, const char *target_mode) {
    if (strcmp(target_mode, "kernel") != 0) {
        return 0;  /* 仅在内核模式检查 */
    }
    
    FILE *f = fopen(source_file, "r");
    if (!f) return 0;
    
    char line[1024];
    int line_num = 0;
    int found_error = 0;
    
    while (fgets(line, sizeof(line), f)) {
        line_num++;
        
        /* 检查 @foreign("C") 模式 */
        if (strstr(line, "@foreign") && strstr(line, "\"C\"")) {
            fprintf(stderr, "ERROR [Line %d]: Kernel modules cannot export C interfaces!\n", line_num);
            fprintf(stderr, "  Found: @foreign(\"C\")\n");
            fprintf(stderr, "  Hint: Remove all C export interfaces from kernel code\n");
            found_error = 1;
        }
    }
    
    fclose(f);
    return found_error ? 1 : 0;
}


typedef struct {
    char *input_files[MAX_INPUT_FILES];
    int input_count;
    const char *output_file;
    const char *entry_point;
    const char *mode;         /* "compile" or "link" */
    int optimize_level;
    int verbose;
    int debug;                /* 新增：--debug 标志 */
    const char *output_format;  /* "aetb", "let", "aki", "hda", "srv", "efi", "bin", "rom" */
    const char *target_mode;    /* "application" or "kernel" */
    const char *emit_format;    /* --emit override */
    const char *aecb_file;      /* --aecb <blueprint> */
    char *use_files[64];        /* `use "artifact"` external binaries */
    int use_count;
    int machine_bits;           /* 16/32/64 */
    const char *isa;            /* x86|x86_64|aarch64 */
    int isa_explicit;           /* user/AECF selected an ISA, not the default */
    int bin_flat;               /* --bin-flat */
    int bin_with_map;           /* --bin-with-map */
    const char *bin_entry;      /* --bin-entry <offset|symbol> */
    int has_bin_entry_offset;
    uint64_t bin_entry_offset;
    int verify_let_mode;        /* --verify-let-contract */
    const char *verify_let_file;
    int dump_reloc_mode;        /* --dump-reloc-dna */
    const char *dump_reloc_file;
    const char *dump_reloc_output;
    int force_gui;              /* --gui / /gui: force the Windows GUI subsystem */
    /* 新增：ISO生成选项 */
    int is_iso_mode;
    const char *kernel_file;
    const char *efi_boot_file;
    uint64_t iso_size_mb;
    /* 新增：编译标志（链接标志） */
    int freestanding;           /* --freestanding: 自由运行模式 */
    int no_stack_check;         /* --no-stack-check: 禁用堆栈检查 */
    int no_default_libs;        /* --no-default-libs: 不链接默认库 */
    int no_shared_libs;         /* --no-shared-libs: 不使用共享库 */
    int bundle_dependencies;    /* --bundle-dependencies: 绑定依赖 */
    int bundle_all_dependencies; /* --bundle-all-dependencies: 绑定所有依赖 */
    int static_only;            /* --static-only: 仅静态链接 */
    int static_complete;        /* --static-complete: 静态链接完整性 */
    int app_package;            /* --app-package: 应用包格式（IYA） */
    /* ROM 镜像选项 */
    int rom_mode;               /* --rom: 生成ROM镜像 */
    uint64_t rom_size_bytes;    /* --side <size> (default 8MB) */
    uint8_t rom_fill_byte;      /* ROM填充字节 (默认0xFF) */
    /* 新增：库包含支持 (for library source inlining) */
    char *include_libs[32];     /* 库名称列表（如 "std", "auraui"） */
    int include_lib_count;      /* 包含库的数量 */
    /* Mach-O 及 IM4P 支持 */
    uint64_t macho_phys_base;   /* --base <addr>: Mach-O 物理基址 (default: 0x800000000) */
    const char *im4p_identifier; /* --is im4p <name>: IM4P 标识符名称 (default: "krnl") */
    const char *config_file;     /* --config 或 /config */
    AecfConfig *project_config;  /* parsed config.aecf (imports / [External] / [AECB]) */
    /* E-0.3 ABI 前置模块（ICC/EightCC + ABI 常量唯一来源） */
    int no_abi_prelude;          /* --no-abi-prelude: 不隐式编译 ABI 前置模块 */
    const char *dump_abi_prelude; /* --dump-abi-prelude <path|->: 导出内嵌前置模块文本 */
    /* E-0.4 .srv 真实输入（消灭恒 0 占位；缺必填项即报错） */
    const char *srv_domain;      /* --srv-domain <D>     -> sphere/id 派生 */
    const char *srv_function;    /* --srv-function <F>   -> sphere/id 派生 */
    int srv_has_sip_policy;      /* --srv-sip-policy 是否给出 */
    uint64_t srv_sip_policy;     /* --srv-sip-policy <hex> -> design 0x38 */
    int srv_privilege_level;     /* --srv-privilege <n>  -> design 0x70（-1 = 未给出） */
    int srv_mode_behavior;       /* --srv-mode <0|1|2>   -> design 0x74（-1 = 未给出） */
} CompilerOptions;

static int compiler_append_input_file(CompilerOptions *opts, char *path) {
    if (!opts || !path) return -1;
    if (opts->input_count >= MAX_INPUT_FILES) {
        fprintf(stderr, "Error: Too many input files\n");
        return -1;
    }
    opts->input_files[opts->input_count++] = path;
    return 0;
}

static char *dup_lib_normalized_path(const char *path) {
    size_t i;
    size_t len;
    char *out;
    if (!path) return NULL;
    len = strlen(path);
    out = (char *)malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, path, len + 1);
    for (i = 0; i < len; ++i) {
        if (out[i] == '\\') out[i] = '/';
    }
    return out;
}

static char *join_lib_root_path(const char *root, const char *relative) {
    char *norm_root;
    char *norm_rel;
    char *joined;
    size_t root_len;
    size_t rel_len;
    int need_sep;
    if (!root || !relative) return NULL;
    norm_root = dup_lib_normalized_path(root);
    norm_rel = dup_lib_normalized_path(relative);
    if (!norm_root || !norm_rel) {
        free(norm_root);
        free(norm_rel);
        return NULL;
    }
    while (*norm_rel == '/' || *norm_rel == '.') {
        if (*norm_rel == '.' && norm_rel[1] == '/') {
            memmove(norm_rel, norm_rel + 2, strlen(norm_rel + 2) + 1);
            continue;
        }
        if (*norm_rel == '/') {
            memmove(norm_rel, norm_rel + 1, strlen(norm_rel + 1) + 1);
            continue;
        }
        break;
    }
    root_len = strlen(norm_root);
    rel_len = strlen(norm_rel);
    need_sep = (root_len > 0 && norm_root[root_len - 1] != '/');
    joined = (char *)malloc(root_len + rel_len + (need_sep ? 2 : 1));
    if (!joined) {
        free(norm_root);
        free(norm_rel);
        return NULL;
    }
    memcpy(joined, norm_root, root_len);
    if (need_sep) joined[root_len++] = '/';
    memcpy(joined + root_len, norm_rel, rel_len + 1);
    free(norm_root);
    free(norm_rel);
    return joined;
}

static int path_is_directory(const char *path) {
    struct stat st;
    if (!path) return 0;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

static int path_is_regular_file(const char *path) {
    struct stat st;
    if (!path) return 0;
    if (stat(path, &st) != 0) return 0;
    return S_ISREG(st.st_mode) ? 1 : 0;
}

static int path_has_ae_suffix(const char *path) {
    size_t len;
    if (!path) return 0;
    len = strlen(path);
    return len >= 3 && strcmp(path + len - 3, ".ae") == 0;
}

static int append_lib_directory_recursive(CompilerOptions *opts, const char *dir_path) {
    DIR *dir;
    struct dirent *ent;
    if (!opts || !dir_path) return -1;
    dir = opendir(dir_path);
    if (!dir) {
        fprintf(stderr, "Error: Cannot open library directory '%s'\n", dir_path);
        return -1;
    }
    while ((ent = readdir(dir)) != NULL) {
        char *child;
        size_t base_len;
        size_t name_len;
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        
        /* [修复]: 一律排除库文件中所有的 examples 目录及 examples 目录内的所有东西 */
        if (strcasecmp(ent->d_name, "examples") == 0) {
            continue;
        }

        base_len = strlen(dir_path);
        name_len = strlen(ent->d_name);
        child = (char *)malloc(base_len + name_len + 2);
        if (!child) {
            closedir(dir);
            return -1;
        }
        memcpy(child, dir_path, base_len);
        if (base_len == 0 || dir_path[base_len - 1] != '/') child[base_len++] = '/';
        memcpy(child + base_len, ent->d_name, name_len + 1);

        if (path_is_directory(child)) {
            if (append_lib_directory_recursive(opts, child) != 0) {
                free(child);
                closedir(dir);
                return -1;
            }
            free(child);
            continue;
        }
        if (path_is_regular_file(child) && path_has_ae_suffix(child)) {
            if (compiler_append_input_file(opts, child) != 0) {
                free(child);
                closedir(dir);
                return -1;
            }
            continue;
        }
        free(child);
    }
    closedir(dir);
    return 0;
}

static int append_library_path_under(CompilerOptions *opts, const char *lib_root,
                                     const char *lib_spec) {
    char *resolved;
    if (!opts || !lib_root || !lib_root[0] || !lib_spec || lib_spec[0] == '\0') return -1;
    resolved = join_lib_root_path(lib_root, lib_spec);
    if (!resolved) return -1;
    if (path_is_directory(resolved)) {
        int rc = append_lib_directory_recursive(opts, resolved);
        free(resolved);
        return rc;
    }
    if (path_is_regular_file(resolved) && path_has_ae_suffix(resolved)) {
        int rc = compiler_append_input_file(opts, resolved);
        free(resolved);
        return rc;
    }
    fprintf(stderr, "Error: library target '%s' was not found under %s\n", lib_spec, lib_root);
    free(resolved);
    return -1;
}

static int append_env_library_path(CompilerOptions *opts, const char *lib_spec) {
    const char *lib_root = NULL;
    char install_root[1024];
    if (!opts || !lib_spec || lib_spec[0] == '\0') return -1;
    fprintf(stderr,
            "[AECF] warning: --lib is deprecated and kept only for compatibility; "
            "use `import CORE\\<module>` (or an [External] package) instead.\n");

    /* --lib is the ONLY place an environment variable still wins, so existing
     * builds keep working.  Without it, use the installed core library. */
    lib_root = getenv("AELibraryPATH");
    if (!lib_root || lib_root[0] == '\0') {
        lib_root = getenv("AELibraryPath");
    }
    if (!lib_root || lib_root[0] == '\0') {
        if (find_aelibrary_root(install_root, sizeof(install_root)) == 0) {
            lib_root = install_root;
        }
    }
    if (!lib_root || lib_root[0] == '\0') {
        fprintf(stderr, "Error: --lib requires a core library: install it at "
                        "<install-root>/Library (run setup.sh/setup.bat) or set "
                        "AELibraryPATH for legacy compatibility.\n");
        return -1;
    }
    return append_library_path_under(opts, lib_root, lib_spec);
}

static int parse_u64(const char *text, uint64_t *out) {
    char *endp = NULL;
    unsigned long long v;
    if (!text || !out || text[0] == '\0') return -1;
    v = strtoull(text, &endp, 0);
    if (!endp || *endp != '\0') return -1;
    *out = (uint64_t)v;
    return 0;
}

static int parse_rom_size_bytes(const char *text, uint64_t *out_bytes) {
    char buf[64];
    char *endp = NULL;
    double value;
    size_t len;
    if (!text || !out_bytes) return -1;
    len = strlen(text);
    if (len == 0 || len >= sizeof(buf)) return -1;
    snprintf(buf, sizeof(buf), "%s", text);
    for (size_t i = 0; i < len; i++) {
        buf[i] = (char)tolower((unsigned char)buf[i]);
    }
    value = strtod(buf, &endp);
    if (!endp || endp == buf) return -1;
    while (*endp && isspace((unsigned char)*endp)) endp++;
    if (*endp == '\0') {
        *out_bytes = (uint64_t)(value * 1024.0 * 1024.0);
        return 0;
    }
    if (strcmp(endp, "k") == 0 || strcmp(endp, "kb") == 0) {
        *out_bytes = (uint64_t)(value * 1024.0);
        return 0;
    }
    if (strcmp(endp, "m") == 0 || strcmp(endp, "mb") == 0) {
        *out_bytes = (uint64_t)(value * 1024.0 * 1024.0);
        return 0;
    }
    if (strcmp(endp, "g") == 0 || strcmp(endp, "gb") == 0) {
        *out_bytes = (uint64_t)(value * 1024.0 * 1024.0 * 1024.0);
        return 0;
    }
    return -1;
}

static void print_usage(const char *prog) {
#ifdef _WIN32
    fprintf(stderr, "Aethelium Compiler\n");
    fprintf(stderr, "Usage:\n");
    fprintf(stderr, "  Compile: %s <input.ae> /o:<output> [options]\n", prog);
    fprintf(stderr, "  Verify:  %s /verify-let-contract:<input.let>\n", prog);
    fprintf(stderr, "  Dump:    %s /dump-reloc-dna:<input.let> [/o:<output.txt>]\n", prog);
    fprintf(stderr, "  ISO:     %s /iso /o:<output.iso> /kernel:<kernel> /efi:<boot.efi> [/size:<MB>]\n", prog);
    fprintf(stderr, "  Build:   %s build [/config:<config.aecf>] [/v]\n", prog);
    fprintf(stderr, "\nOutput Formats:\n");
    fprintf(stderr, "  /format:<aetb|aeb|let|aki|srv|hda|efi|pe|exe|bin|rom|macho|macos|im4p|wsys>\n");
    fprintf(stderr, "  /emit:<aetb|aeb|let|aki|srv|hda|efi|pe|exe|bin|rom|macho|macos|im4p|wsys>\n");
    fprintf(stderr, "  /gui                Force the Windows GUI subsystem for /emit:exe (no console window)\n");
    fprintf(stderr, "\nICC / ABI Options:\n");
    fprintf(stderr, "  /dump-abi-prelude:<path|->  Write the embedded ABI prelude and exit\n");
    fprintf(stderr, "  /no-abi-prelude             Do not implicitly compile the ABI prelude\n");
    fprintf(stderr, "\nSRV Options (E-0.4):\n");
    fprintf(stderr, "  /srv-domain:<D>      sphere/id domain\n");
    fprintf(stderr, "  /srv-function:<F>    sphere/id function\n");
    fprintf(stderr, "  /srv-sip-policy:<n>  sip/policy bitmap (default 0 = deny-by-default)\n");
    fprintf(stderr, "  /srv-privilege:<n>   privilege/lvl (default 0)\n");
    fprintf(stderr, "  /srv-mode:<0|1|2>    mode/behavior (0 sandbox / 1 architect / 2 shared)\n");
    fprintf(stderr, "\nBare-metal Mach-O (Apple Silicon) Options:\n");
    fprintf(stderr, "  /emit:macho         Generate bare-metal Mach-O firmware image\n");
    fprintf(stderr, "  /base:<address>     Physical load address (default: 0x800000000)\n");
    fprintf(stderr, "\nIM4P Image4 Payload (iBoot) Options:\n");
    fprintf(stderr, "  /emit:im4p          Generate Image4 container for iBoot\n");
    fprintf(stderr, "  /is:im4p:<name>     Payload identifier (default: krnl)\n");
    fprintf(stderr, "\nCompiler Architecture:\n");
    fprintf(stderr, "  .ae -> AETB         Direct compile path for application runtime binaries\n");
    fprintf(stderr, "  .ae -> LET          Logical Embryo (the only intermediate format)\n");
    fprintf(stderr, "  .ae -> LET -> BIN   Contract-validated pure machine code path\n");
    fprintf(stderr, "  .let -> aki/srv/hda/aetb/bin  Assembly weaver path using Gene-Table metadata\n");
    fprintf(stderr, "  /verify-let-contract   Validate LET machine contract\n");
    fprintf(stderr, "  /dump-reloc-dna        Dump relocation DNA list from LET\n");
    fprintf(stderr, "\nTarget Modes:\n");
    fprintf(stderr, "  /target:application   Application mode (default)\n");
    fprintf(stderr, "  /target:kernel        Kernel mode (prohibits C exports)\n");
    fprintf(stderr, "\nMachine Contract:\n");
    fprintf(stderr, "  /machine-bits:16|32|64   (default 64)\n");
    fprintf(stderr, "  /isa:x86|x86_64|aarch64  (default x86)\n");
    fprintf(stderr, "  /bin-entry:<offset|symbol>\n");
    fprintf(stderr, "  /bin-flat\n");
    fprintf(stderr, "  /bin-with-map\n");
    fprintf(stderr, "\nROM Generation Options:\n");
    fprintf(stderr, "  /rom                Generate flashable ROM image (.rom)\n");
    fprintf(stderr, "  /side:<size>        ROM size (default: 8MB). Supports KB/MB/GB\n");
    fprintf(stderr, "  /lib:<path>         Include AE library file or directory from AELibraryPATH root\n");
    fprintf(stderr, "\nDebug and Help Options:\n");
    fprintf(stderr, "  /debug              Enable debug output during compilation\n");
    fprintf(stderr, "  /? or /help         Display this help message\n");
    fprintf(stderr, "\nOther Options:\n");
    fprintf(stderr, "  /o:<file>           Output file\n");
    fprintf(stderr, "  /mode:<mode>        sandbox or architect (default: sandbox)\n");
    fprintf(stderr, "  /O<level>           Optimization level (0-3)\n");
    fprintf(stderr, "  /optimize:<lvl>     Same as /O\n");
    fprintf(stderr, "  /v                  Verbose output\n");
    fprintf(stderr, "  /entry:<sym>        Set entry point symbol (link mode only)\n");
    fprintf(stderr, "\nProject Configuration:\n");
    fprintf(stderr, "  /config [file]      Use AECF configuration file (default: config.aecf)\n");
    fprintf(stderr, "\nExamples:\n");
    fprintf(stderr, "  Compile to EXE:\n");
    fprintf(stderr, "    aethelc app.ae /o:app.exe /emit:exe /lib:GUI\\aura\n");
    fprintf(stderr, "  Compile from AECF:\n");
    fprintf(stderr, "    aethelc /config\n");
#else
    fprintf(stderr, "Aethelium Compiler\n");
    fprintf(stderr, "Usage:\n");
    fprintf(stderr, "  Compile: %s <input.ae> -o <output> [options]\n", prog);
    fprintf(stderr, "  Verify:  %s --verify-let-contract <input.let>\n", prog);
    fprintf(stderr, "  Dump:    %s --dump-reloc-dna <input.let> [-o <output.txt>]\n", prog);
    fprintf(stderr, "  ISO:     %s --iso -o <output.iso> --kernel <kernel> --efi <boot.efi> [--size <MB>]\n", prog);
    fprintf(stderr, "  Build:   %s build [--config <config.aecf>] [-v]\n", prog);
    fprintf(stderr, "\nOutput Formats:\n");
    fprintf(stderr, "  --emit aetb|aeb|let|aki|srv|hda|efi|pe|exe|bin|rom|macho|macos|im4p|wsys\n");
    fprintf(stderr, "                       aeb = standalone loadable AETB core (D-45; byte-identical to aetb)\n");
    fprintf(stderr, "  --gui               Force the Windows GUI subsystem for --emit exe (no console window)\n");
    fprintf(stderr, "\nICC / ABI Options:\n");
    fprintf(stderr, "  --dump-abi-prelude <path|->  Write the embedded ABI prelude (single ABI source) and exit\n");
    fprintf(stderr, "  --no-abi-prelude             Do not implicitly compile the ABI prelude\n");
    fprintf(stderr, "\nSRV Options (E-0.4; identity and life point are required, never placeholders):\n");
    fprintf(stderr, "  --srv-domain <D>      sphere/id domain  (id decrypts to Aethel/Srv/Domain/Function)\n");
    fprintf(stderr, "  --srv-function <F>    sphere/id function\n");
    fprintf(stderr, "  --srv-sip-policy <n>  sip/policy bitmap (design 0x38; default 0 = deny-by-default)\n");
    fprintf(stderr, "  --srv-privilege <n>   privilege/lvl (design 0x70; default 0)\n");
    fprintf(stderr, "  --srv-mode <0|1|2>    mode/behavior (design 0x74; 0 sandbox / 1 architect / 2 shared; default 2)\n");
    fprintf(stderr, "\nBare-metal Mach-O (Apple Silicon) Options:\n");
    fprintf(stderr, "  --emit macho         Generate bare-metal Mach-O firmware image\n");
    fprintf(stderr, "  --base <address>     Physical load address (default: 0x800000000)\n");
    fprintf(stderr, "                       Example: aethelc kernel.ae --emit macho --base 0x800000000\n");
    fprintf(stderr, "\nIM4P Image4 Payload (iBoot) Options:\n");
    fprintf(stderr, "  --emit im4p          Generate Image4 container for iBoot\n");
    fprintf(stderr, "  --is im4p <name>     Payload identifier (default: krnl)\n");
    fprintf(stderr, "                       Example: aethelc kernel.ae --emit im4p --is im4p krnl\n");
    fprintf(stderr, "\nCompiler Architecture:\n");
    fprintf(stderr, "  .ae -> AETB         Direct compile path for application runtime binaries\n");
    fprintf(stderr, "  .ae -> LET          Logical Embryo (the only intermediate format)\n");
    fprintf(stderr, "  .ae -> LET -> BIN   Contract-validated pure machine code path\n");
    fprintf(stderr, "  .let -> aki/srv/hda/aetb/bin  Assembly weaver path using Gene-Table metadata\n");
    fprintf(stderr, "  --verify-let-contract  Validate LET machine contract\n");
    fprintf(stderr, "  --dump-reloc-dna       Dump relocation DNA list from LET\n");
    fprintf(stderr, "\nTarget Modes:\n");
    fprintf(stderr, "  --target application   Application mode (default)\n");
    fprintf(stderr, "  --target kernel        Kernel mode (prohibits C exports)\n");
    fprintf(stderr, "\nMachine Contract:\n");
    fprintf(stderr, "  --machine-bits 16|32|64   (default 64)\n");
    fprintf(stderr, "  --isa x86|x86_64|aarch64  (default x86)\n");
    fprintf(stderr, "  --bin-entry <offset|symbol>\n");
    fprintf(stderr, "  --bin-flat\n");
    fprintf(stderr, "  --bin-with-map\n");
    fprintf(stderr, "\nROM Generation Options:\n");
    fprintf(stderr, "  --rom                Generate flashable ROM image (.rom)\n");
    fprintf(stderr, "  --side <size>        ROM size (default: 8MB). Supports KB/MB/GB; no suffix means MB\n");
    fprintf(stderr, "  --lib <path>         Include AE library file or directory from AELibraryPATH root\n");
    fprintf(stderr, "                       Use Windows-style relative paths, e.g. --lib GUI\\\\aura or --lib IO\\\\win\\\\winDiskIo.ae\n");
    fprintf(stderr, "\nDebug and Help Options:\n");
    fprintf(stderr, "  --debug              Enable debug output during compilation\n");
    fprintf(stderr, "  -h, --help           Display this help message\n");
    fprintf(stderr, "\nOther Options:\n");
    fprintf(stderr, "  -o <file>        Output file\n");
    fprintf(stderr, "  --mode <mode>    sandbox or architect (default: sandbox)\n");
    fprintf(stderr, "  -O <level>       Optimization level (0-3)\n");
    fprintf(stderr, "  --optimize <lvl> Same as -O (e.g. --optimize 2)\n");
    fprintf(stderr, "  -v               Verbose output\n");
    fprintf(stderr, "  --entry <sym>    Set entry point symbol (link mode only)\n");
#endif
}

static void compiler_options_init(CompilerOptions *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->input_count = 0;
    opts->output_file = "a.out";
    opts->entry_point = "main";
    opts->mode = "sandbox";
    opts->optimize_level = 2;
    opts->verbose = 0;
    opts->debug = 0;
    opts->output_format = "aetb";
    opts->target_mode = "application";
    opts->emit_format = NULL;
    opts->aecb_file = NULL;
    opts->use_count = 0;
    opts->machine_bits = 64;
    opts->isa = "x86";
    opts->bin_flat = 0;
    opts->bin_with_map = 0;
    opts->bin_entry = NULL;
    opts->has_bin_entry_offset = 0;
    opts->bin_entry_offset = 0;
    opts->verify_let_mode = 0;
    opts->verify_let_file = NULL;
    opts->dump_reloc_mode = 0;
    opts->dump_reloc_file = NULL;
    opts->dump_reloc_output = NULL;
    opts->is_iso_mode = 0;
    opts->kernel_file = NULL;
    opts->efi_boot_file = NULL;
    opts->iso_size_mb = 512;
    opts->freestanding = 0;
    opts->no_stack_check = 0;
    opts->no_default_libs = 0;
    opts->no_shared_libs = 0;
    opts->bundle_dependencies = 0;
    opts->bundle_all_dependencies = 0;
    opts->static_only = 0;
    opts->static_complete = 0;
    opts->app_package = 0;
    opts->rom_mode = 0;
    opts->rom_size_bytes = 8ULL * 1024ULL * 1024ULL;
    opts->rom_fill_byte = 0xFF;
    opts->include_lib_count = 0;
    memset(opts->include_libs, 0, sizeof(opts->include_libs));
    opts->macho_phys_base = 0x800000000ULL;
    opts->im4p_identifier = "krnl";
    opts->config_file = NULL; // [新增此行] 显式初始化为 NULL
    /* E-0.4 .srv 真实输入缺省：身份必填（NULL → 报错），其余给出显式且保守的缺省 */
    opts->no_abi_prelude = 0;
    opts->dump_abi_prelude = NULL;
    opts->srv_domain = NULL;
    opts->srv_function = NULL;
    opts->srv_has_sip_policy = 0;
    opts->srv_sip_policy = 0;          /* 缺省 = 默认拒绝（fail-closed），可显式给出 */
    opts->srv_privilege_level = 0;     /* 缺省 = 最低权限等级 */
    opts->srv_mode_behavior = 2;       /* 缺省 = 共有（与既有 .srv 行为一致） */
}

#ifdef _WIN32
/* ---------------------------------------------------------------------------
 * Windows command line normalization.
 *
 * The canonical Windows spelling is the forward-slash form (`/format:exe`,
 * `/o:app.exe`, `/help`).  That is the form setup.bat, the release notes and
 * every Windows build script use.  Historically this file also accepted the
 * POSIX spelling on non-Windows hosts, and the two dialects drifted: `--help`
 * was treated as an input file on Windows, and value options such as
 * `--aecb`/`--srv-domain` did not exist at all.
 *
 * `win_normalize_argv` rewrites the POSIX spelling into the canonical
 * `/name:value` form before the single Windows parser below sees it, so the
 * Windows parser remains the only definition of option semantics.  The
 * returned strings live for the whole process because CompilerOptions keeps
 * pointers into argv.
 * ------------------------------------------------------------------------- */
static char *win_arg_dup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static char *win_arg_join(const char *a, const char *b) {
    size_t na = strlen(a), nb = strlen(b);
    char *p = (char *)malloc(na + nb + 1);
    if (!p) return NULL;
    memcpy(p, a, na);
    memcpy(p + na, b, nb);
    p[na + nb] = '\0';
    return p;
}

static int win_option_takes_value(const char *name) {
    static const char *const names[] = {
        "verify-let-contract", "dump-reloc-dna", "kernel", "efi", "size",
        "side", "rom-size", "entry", "mode", "aecb", "emit", "format",
        "machine-bits", "isa", "bin-entry", "target", "include-lib", "lib",
        "base", "srv-domain", "srv-function", "srv-sip-policy",
        "srv-privilege", "srv-mode", "dump-abi-prelude", NULL
    };
    size_t i;
    for (i = 0; names[i]; i++) {
        if (strcmp(names[i], name) == 0) return 1;
    }
    return 0;
}

static int win_normalize_argv(int argc, char **argv, char ***out_argv, int *out_argc) {
    char **dst;
    int i;
    int n = 0;

    if (!argv || !out_argv) return -1;
    dst = (char **)calloc((size_t)argc + 2, sizeof(char *));
    if (!dst) return -1;
    dst[n++] = argv[0];

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        char *made = NULL;

        if (strcmp(a, "-h") == 0) {
            made = win_arg_dup("/help");
        } else if (strcmp(a, "-v") == 0) {
            made = win_arg_dup("/v");
        } else if (strcmp(a, "-o") == 0) {
            if (i + 1 < argc) made = win_arg_join("/o:", argv[++i]);
            else made = win_arg_dup("/o:");
        } else if (strcmp(a, "-c") == 0 || strcmp(a, "--config") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '-' && argv[i + 1][0] != '/') {
                made = win_arg_join("/config:", argv[++i]);
            } else {
                made = win_arg_dup("/config");
            }
        } else if (strncmp(a, "-O", 2) == 0) {
            made = win_arg_join("/O", a + 2);
        } else if (strcmp(a, "--is") == 0 && i + 2 < argc) {
            /* `--is im4p <identifier>` -> `/is:im4p:<identifier>` */
            size_t need = strlen("/is:") + strlen(argv[i + 1]) +
                          strlen(argv[i + 2]) + 3;
            char *triple = (char *)malloc(need);
            if (triple) {
                snprintf(triple, need, "/is:%s:%s", argv[i + 1], argv[i + 2]);
                made = triple;
                i += 2;
            }
        } else if (strncmp(a, "--", 2) == 0) {
            const char *name = a + 2;
            const char *eq = strchr(name, '=');
            size_t nl = eq ? (size_t)(eq - name) : strlen(name);
            if (nl > 0 && nl < 96) {
                char namebuf[96];
                memcpy(namebuf, name, nl);
                namebuf[nl] = '\0';
                if (win_option_takes_value(namebuf)) {
                    if (eq) {
                        char *prefix = win_arg_join("/", namebuf);
                        if (prefix) {
                            char *sep = win_arg_join(prefix, ":");
                            if (sep) made = win_arg_join(sep, eq + 1);
                            free(sep);
                            free(prefix);
                        }
                    } else if (i + 1 < argc) {
                        char *prefix = win_arg_join("/", namebuf);
                        if (prefix) {
                            char *sep = win_arg_join(prefix, ":");
                            if (sep) made = win_arg_join(sep, argv[++i]);
                            free(sep);
                            free(prefix);
                        }
                    } else {
                        char *prefix = win_arg_join("/", namebuf);
                        if (prefix) {
                            char *sep = win_arg_join(prefix, ":");
                            free(prefix);
                            made = sep;
                        }
                    }
                } else {
                    char *prefix = win_arg_join("/", namebuf);
                    made = prefix;
                }
            }
        }

        if (!made) made = win_arg_dup(a);
        if (!made) {
            size_t k;
            for (k = 0; k < (size_t)n; k++) free(dst[k]);
            free(dst);
            return -1;
        }
        dst[n++] = made;
    }

    dst[n] = NULL;
    *out_argv = dst;
    if (out_argc) *out_argc = n;
    return 0;
}
#endif /* _WIN32 */

static int parse_args(int argc, char **argv, CompilerOptions *opts) {
#ifdef _WIN32
    {
        char **normalized = NULL;
        int normalized_argc = 0;
        if (win_normalize_argv(argc, argv, &normalized, &normalized_argc) == 0 && normalized) {
            argv = normalized;
            argc = normalized_argc;
        }
    }
#endif
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }
    
    compiler_options_init(opts);
    
    for (int i = 1; i < argc; i++) {
#ifdef _WIN32
        if (strcmp(argv[i], "/?") == 0 || strcmp(argv[i], "/help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 1;
        } else if (strcmp(argv[i], "/debug") == 0) {
            opts->debug = 1;
            opts->verbose = 1;
        } else if (strcmp(argv[i], "/iso") == 0) {
            opts->is_iso_mode = 1;
        } else if (strcmp(argv[i], "/rom") == 0) {
            opts->rom_mode = 1;
            opts->output_format = "rom";
            opts->emit_format = "rom";
        } else if (strncmp(argv[i], "/verify-let-contract:", 21) == 0) {
            opts->verify_let_mode = 1;
            opts->verify_let_file = argv[i] + 21;
        } else if (strncmp(argv[i], "/dump-reloc-dna:", 16) == 0) {
            opts->dump_reloc_mode = 1;
            opts->dump_reloc_file = argv[i] + 16;
            if (i + 1 < argc && strncmp(argv[i+1], "/o:", 3) == 0) {
                opts->dump_reloc_output = argv[++i] + 3;
            } else if (i + 1 < argc && strncmp(argv[i+1], "/out:", 5) == 0) {
                opts->dump_reloc_output = argv[++i] + 5;
            }
        } else if (strncmp(argv[i], "/o:", 3) == 0) {
            opts->output_file = argv[i] + 3;
        } else if (strncmp(argv[i], "/out:", 5) == 0) {
            opts->output_file = argv[i] + 5;
        } else if (strncmp(argv[i], "/kernel:", 8) == 0) {
            opts->kernel_file = argv[i] + 8;
        } else if (strncmp(argv[i], "/efi:", 5) == 0) {
            opts->efi_boot_file = argv[i] + 5;
        } else if (strncmp(argv[i], "/size:", 6) == 0) {
            opts->iso_size_mb = atoll(argv[i] + 6);
        } else if (strncmp(argv[i], "/side:", 6) == 0) {
            uint64_t bytes = 0;
            if (parse_rom_size_bytes(argv[i] + 6, &bytes) != 0 || bytes == 0) {
                fprintf(stderr, "Error: /side: expects size like 8MB/16MB/512KB\n");
                return 1;
            }
            opts->rom_size_bytes = bytes;
        } else if (strncmp(argv[i], "/rom-size:", 10) == 0) {
            uint64_t bytes = 0;
            if (parse_rom_size_bytes(argv[i] + 10, &bytes) != 0 || bytes == 0) {
                fprintf(stderr, "Error: /rom-size: expects size like 8MB/16MB/512KB\n");
                return 1;
            }
            opts->rom_size_bytes = bytes;
        } else if (strncmp(argv[i], "/entry:", 7) == 0) {
            opts->entry_point = argv[i] + 7;
        } else if (strncmp(argv[i], "/mode:", 6) == 0) {
            opts->mode = argv[i] + 6;
        } else if (strncmp(argv[i], "/emit:", 6) == 0) {
            const char *fmt = argv[i] + 6;
            if (strcmp(fmt, "aetb") == 0 || strcmp(fmt, "let") == 0 || strcmp(fmt, "aki") == 0 ||
                strcmp(fmt, "efi") == 0 || strcmp(fmt, "uefi_app") == 0 || strcmp(fmt, "pe") == 0 ||
                strcmp(fmt, "hda") == 0 || strcmp(fmt, "srv") == 0 || strcmp(fmt, "bin") == 0 ||
                strcmp(fmt, "rom") == 0 || strcmp(fmt, "macho") == 0 || strcmp(fmt, "macos") == 0 || strcmp(fmt, "im4p") == 0 || strcmp(fmt, "exe") == 0 || strcmp(fmt, "wsys") == 0 ||
                strcmp(fmt, "aeb") == 0) {
                opts->output_format = fmt;
                opts->emit_format = fmt;
            } else {
                fprintf(stderr, "Error: unsupported emit format '%s'\n", fmt);
                return 1;
            }
        } else if (strncmp(argv[i], "/format:", 8) == 0) {
            /* /format: is the canonical Windows output selector; validate it
             * with the same list as /emit: so a typo fails here instead of
             * silently producing the default format. */
            const char *fmt = argv[i] + 8;
            if (strcmp(fmt, "aetb") == 0 || strcmp(fmt, "aeb") == 0 || strcmp(fmt, "let") == 0 ||
                strcmp(fmt, "aki") == 0 || strcmp(fmt, "efi") == 0 || strcmp(fmt, "uefi_app") == 0 ||
                strcmp(fmt, "pe") == 0 || strcmp(fmt, "hda") == 0 || strcmp(fmt, "srv") == 0 ||
                strcmp(fmt, "bin") == 0 || strcmp(fmt, "rom") == 0 || strcmp(fmt, "macho") == 0 ||
                strcmp(fmt, "macos") == 0 || strcmp(fmt, "im4p") == 0 || strcmp(fmt, "exe") == 0 ||
                strcmp(fmt, "wsys") == 0) {
                opts->output_format = fmt;
                opts->emit_format = fmt;
            } else {
                fprintf(stderr, "Error: unsupported format '%s'\n", fmt);
                return 1;
            }
        } else if (strncmp(argv[i], "/machine-bits:", 14) == 0) {
            opts->machine_bits = atoi(argv[i] + 14);
            if (!(opts->machine_bits == 16 || opts->machine_bits == 32 || opts->machine_bits == 64)) {
                fprintf(stderr, "Error: /machine-bits: must be 16/32/64\n");
                return 1;
            }
        } else if (strncmp(argv[i], "/isa:", 5) == 0) {
            opts->isa = argv[i] + 5;
            opts->isa_explicit = 1;
            if (strcmp(opts->isa, "x86") != 0 &&
                strcmp(opts->isa, "x86_64") != 0 &&
                strcmp(opts->isa, "aarch64") != 0) {
                fprintf(stderr, "Error: /isa: must be x86|x86_64|aarch64\n");
                return 1;
            }
        } else if (strncmp(argv[i], "/bin-entry:", 11) == 0) {
            opts->bin_entry = argv[i] + 11;
            if (parse_u64(opts->bin_entry, &opts->bin_entry_offset) == 0) {
                opts->has_bin_entry_offset = 1;
            } else {
                opts->has_bin_entry_offset = 0;
            }
        } else if (strcmp(argv[i], "/bin-flat") == 0) {
            opts->bin_flat = 1;
        } else if (strcmp(argv[i], "/bin-with-map") == 0) {
            opts->bin_with_map = 1;
        } else if (strcmp(argv[i], "/config") == 0 || strcmp(argv[i], "--config") == 0) {
            if (i + 1 < argc && argv[i+1][0] != '/' && argv[i+1][0] != '-') {
                opts->config_file = argv[++i];
            } else {
                opts->config_file = "config.aecf";
            }
        } else if (strncmp(argv[i], "/config:", 8) == 0) {
            opts->config_file = argv[i] + 8;
        } else if (strncmp(argv[i], "/target:", 8) == 0) {
            const char *target = argv[i] + 8;
            if (strcmp(target, "application") == 0 || strcmp(target, "kernel") == 0) {
                opts->target_mode = target;
            } else {
                fprintf(stderr, "Error: /target: must be application or kernel\n");
                return 1;
            }
        } else if (strncmp(argv[i], "/aecb:", 6) == 0) {
            if (argv[i][6] == '\0') {
                fprintf(stderr, "Error: /aecb: requires a blueprint path\n");
                return 1;
            }
            opts->aecb_file = argv[i] + 6;
        } else if (strcmp(argv[i], "/no-abi-prelude") == 0) {
            opts->no_abi_prelude = 1;
        } else if (strncmp(argv[i], "/dump-abi-prelude:", 18) == 0) {
            opts->dump_abi_prelude = argv[i] + 18;
        } else if (strncmp(argv[i], "/srv-domain:", 12) == 0) {
            opts->srv_domain = argv[i] + 12;
        } else if (strncmp(argv[i], "/srv-function:", 14) == 0) {
            opts->srv_function = argv[i] + 14;
        } else if (strncmp(argv[i], "/srv-sip-policy:", 16) == 0) {
            opts->srv_sip_policy = strtoull(argv[i] + 16, NULL, 0);
            opts->srv_has_sip_policy = 1;
        } else if (strncmp(argv[i], "/srv-privilege:", 15) == 0) {
            opts->srv_privilege_level = atoi(argv[i] + 15);
        } else if (strncmp(argv[i], "/srv-mode:", 10) == 0) {
            opts->srv_mode_behavior = atoi(argv[i] + 10);
        } else if (strcmp(argv[i], "/freestanding") == 0) {
            opts->freestanding = 1;
        } else if (strcmp(argv[i], "/no-stack-check") == 0) {
            opts->no_stack_check = 1;
        } else if (strcmp(argv[i], "/no-default-libs") == 0) {
            opts->no_default_libs = 1;
        } else if (strcmp(argv[i], "/no-shared-libs") == 0) {
            opts->no_shared_libs = 1;
        } else if (strcmp(argv[i], "/bundle-dependencies") == 0) {
            opts->bundle_dependencies = 1;
        } else if (strcmp(argv[i], "/bundle-all-dependencies") == 0) {
            opts->bundle_all_dependencies = 1;
        } else if (strcmp(argv[i], "/static-only") == 0) {
            opts->static_only = 1;
        } else if (strcmp(argv[i], "/static-complete") == 0) {
            opts->static_complete = 1;
        } else if (strcmp(argv[i], "/app-package") == 0) {
            opts->app_package = 1;
        } else if (strncmp(argv[i], "/include-lib:", 13) == 0) {
            if (opts->include_lib_count < 32) {
                opts->include_libs[opts->include_lib_count++] = argv[i] + 13;
            } else {
                fprintf(stderr, "Error: Too many libraries to include (max 32)\n");
                return 1;
            }
        } else if (strncmp(argv[i], "/lib:", 5) == 0) {
            if (append_env_library_path(opts, argv[i] + 5) != 0) {
                return 1;
            }
        } else if (strncmp(argv[i], "/is:im4p:", 9) == 0) {
            opts->emit_format = "im4p";
            opts->output_format = "im4p";
            opts->im4p_identifier = argv[i] + 9;
        } else if (strncmp(argv[i], "/base:", 6) == 0) {
            if (parse_u64(argv[i] + 6, &opts->macho_phys_base) != 0) {
                fprintf(stderr, "Error: /base: requires a valid hexadecimal address\n");
                return 1;
            }
        } else if (strncmp(argv[i], "/O", 2) == 0) {
            opts->optimize_level = atoi(argv[i] + 2);
        } else if (strncmp(argv[i], "/optimize:", 10) == 0) {
            opts->optimize_level = atoi(argv[i] + 10);
        } else if (strcmp(argv[i], "/v") == 0 || strcmp(argv[i], "/verbose") == 0) {
            opts->verbose = 1;
        } else if (strcmp(argv[i], "/gui") == 0) {
            /* Force the Windows GUI subsystem (no console window). */
            opts->force_gui = 1;
        } else if (argv[i][0] == '/') {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        } else {
            if (opts->input_count < MAX_INPUT_FILES) {
                opts->input_files[opts->input_count++] = argv[i];
            } else {
                fprintf(stderr, "Error: Too many input files\n");
                return 1;
            }
        }
#else
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 1;
        } else if (strcmp(argv[i], "--debug") == 0) {
            opts->debug = 1;
            opts->verbose = 1;
        } else if (strcmp(argv[i], "--iso") == 0) {
            opts->is_iso_mode = 1;
        } else if (strcmp(argv[i], "--rom") == 0) {
            opts->rom_mode = 1;
            opts->output_format = "rom";
            opts->emit_format = "rom";
        } else if (strcmp(argv[i], "--verify-let-contract") == 0) {
            if (i + 1 < argc) {
                opts->verify_let_mode = 1;
                opts->verify_let_file = argv[++i];
            } else {
                fprintf(stderr, "Error: --verify-let-contract requires a .let file\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--dump-reloc-dna") == 0) {
            if (i + 1 < argc) {
                opts->dump_reloc_mode = 1;
                opts->dump_reloc_file = argv[++i];
            } else {
                fprintf(stderr, "Error: --dump-reloc-dna requires a .let file\n");
                return 1;
            }
        } else if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 < argc) opts->output_file = argv[++i];
        } else if (strcmp(argv[i], "--kernel") == 0) {
            if (i + 1 < argc) opts->kernel_file = argv[++i];
        } else if (strcmp(argv[i], "--efi") == 0) {
            if (i + 1 < argc) opts->efi_boot_file = argv[++i];
        } else if (strcmp(argv[i], "--size") == 0) {
            if (i + 1 < argc) opts->iso_size_mb = atoll(argv[++i]);
        } else if (strcmp(argv[i], "--side") == 0 || strcmp(argv[i], "--rom-size") == 0) {
            if (i + 1 < argc) {
                uint64_t bytes = 0;
                if (parse_rom_size_bytes(argv[++i], &bytes) != 0 || bytes == 0) {
                    fprintf(stderr, "Error: --side expects size like 8MB/16MB/512KB\n");
                    return 1;
                }
                opts->rom_size_bytes = bytes;
            }
        } else if (strcmp(argv[i], "--entry") == 0) {
            if (i + 1 < argc) opts->entry_point = argv[++i];
        } else if (strcmp(argv[i], "--mode") == 0) {
            if (i + 1 < argc) opts->mode = argv[++i];
        } else if (strcmp(argv[i], "--aecb") == 0) {
            if (i + 1 < argc) {
                opts->aecb_file = argv[++i];
            } else {
                fprintf(stderr, "Error: --aecb requires a blueprint path\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--emit") == 0 || strcmp(argv[i], "--format") == 0) {
            if (i + 1 < argc) {
                const char *fmt = argv[++i];
                if (strcmp(fmt, "aetb") == 0 || strcmp(fmt, "let") == 0 || strcmp(fmt, "aki") == 0 ||
                    strcmp(fmt, "efi") == 0 || strcmp(fmt, "uefi_app") == 0 || strcmp(fmt, "pe") == 0 ||
                    strcmp(fmt, "hda") == 0 || strcmp(fmt, "srv") == 0 || strcmp(fmt, "bin") == 0 ||
                    strcmp(fmt, "rom") == 0 || strcmp(fmt, "macho") == 0 || strcmp(fmt, "macos") == 0 || strcmp(fmt, "im4p") == 0 || strcmp(fmt, "exe") == 0 || strcmp(fmt, "wsys") == 0 ||
                    strcmp(fmt, "aeb") == 0) {
                    opts->output_format = fmt;
                    opts->emit_format = fmt;
                } else {
                    fprintf(stderr, "Error: unsupported emit format '%s'\n", fmt);
                    return 1;
                }
            }
        } else if (strcmp(argv[i], "--gui") == 0) {
            /* Force EXE_WIN64_SUBSYSTEM_WINDOWS_GUI for a --format exe image.
             * Without this the subsystem is CONSOLE unless a GUI import is
             * detected, so a real GUI app would open a console window. */
            opts->force_gui = 1;
        } else if (strcmp(argv[i], "--machine-bits") == 0) {
            if (i + 1 < argc) {
                opts->machine_bits = atoi(argv[++i]);
                if (!(opts->machine_bits == 16 || opts->machine_bits == 32 || opts->machine_bits == 64)) {
                    fprintf(stderr, "Error: --machine-bits must be 16/32/64\n");
                    return 1;
                }
            }
        } else if (strcmp(argv[i], "--isa") == 0) {
            if (i + 1 < argc) {
                opts->isa = argv[++i];
                opts->isa_explicit = 1;
                if (strcmp(opts->isa, "x86") != 0 &&
                    strcmp(opts->isa, "x86_64") != 0 &&
                    strcmp(opts->isa, "aarch64") != 0) {
                    fprintf(stderr, "Error: --isa must be x86|x86_64|aarch64\n");
                    return 1;
                }
            }
        } else if (strcmp(argv[i], "--bin-entry") == 0) {
            if (i + 1 < argc) {
                opts->bin_entry = argv[++i];
                if (parse_u64(opts->bin_entry, &opts->bin_entry_offset) == 0) {
                    opts->has_bin_entry_offset = 1;
                } else {
                    opts->has_bin_entry_offset = 0;
                }
            }
        } else if (strcmp(argv[i], "--bin-flat") == 0) {
            opts->bin_flat = 1;
        } else if (strcmp(argv[i], "--bin-with-map") == 0) {
            opts->bin_with_map = 1;
        } else if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "-c") == 0) {
            if (i + 1 < argc && argv[i+1][0] != '-') {
                opts->config_file = argv[++i];
            } else {
                opts->config_file = "config.aecf";
            }
        } else if (strcmp(argv[i], "--target") == 0) {
            if (i + 1 < argc) {
                const char *target = argv[++i];
                if (strcmp(target, "application") == 0 || strcmp(target, "kernel") == 0) {
                    opts->target_mode = target;
                } else {
                    fprintf(stderr, "Error: Invalid target '%s'. Valid: application, kernel\n", target);
                    return 1;
                }
            }
        } else if (strcmp(argv[i], "--freestanding") == 0) {
            opts->freestanding = 1;
        } else if (strcmp(argv[i], "--no-stack-check") == 0) {
            opts->no_stack_check = 1;
        } else if (strcmp(argv[i], "--no-abi-prelude") == 0) {
            /* E-0.3 escape hatch: suppress the implicit ABI prelude.  Used by the
             * compiler's own tests to prove that the built-in ABI table alone
             * resolves the same names, and by anyone who wants a prelude-free
             * compilation. */
            opts->no_abi_prelude = 1;
        } else if (strcmp(argv[i], "--dump-abi-prelude") == 0) {
            if (i + 1 < argc) opts->dump_abi_prelude = argv[++i];
        } else if (strcmp(argv[i], "--srv-domain") == 0) {
            if (i + 1 < argc) opts->srv_domain = argv[++i];
        } else if (strcmp(argv[i], "--srv-function") == 0) {
            if (i + 1 < argc) opts->srv_function = argv[++i];
        } else if (strcmp(argv[i], "--srv-sip-policy") == 0) {
            if (i + 1 < argc) {
                opts->srv_sip_policy = strtoull(argv[++i], NULL, 0);
                opts->srv_has_sip_policy = 1;
            }
        } else if (strcmp(argv[i], "--srv-privilege") == 0) {
            if (i + 1 < argc) opts->srv_privilege_level = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--srv-mode") == 0) {
            if (i + 1 < argc) opts->srv_mode_behavior = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--no-default-libs") == 0) {
            opts->no_default_libs = 1;
        } else if (strcmp(argv[i], "--no-shared-libs") == 0) {
            opts->no_shared_libs = 1;
        } else if (strcmp(argv[i], "--bundle-dependencies") == 0) {
            opts->bundle_dependencies = 1;
        } else if (strcmp(argv[i], "--bundle-all-dependencies") == 0) {
            opts->bundle_all_dependencies = 1;
        } else if (strcmp(argv[i], "--static-only") == 0) {
            opts->static_only = 1;
        } else if (strcmp(argv[i], "--static-complete") == 0) {
            opts->static_complete = 1;
        } else if (strcmp(argv[i], "--app-package") == 0) {
            opts->app_package = 1;
        } else if (strcmp(argv[i], "--include-lib") == 0) {
            if (i + 1 < argc && opts->include_lib_count < 32) {
                opts->include_libs[opts->include_lib_count++] = argv[++i];
            } else if (opts->include_lib_count >= 32) {
                fprintf(stderr, "Error: Too many libraries to include (max 32)\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--lib") == 0) {
            if (i + 1 < argc) {
                if (append_env_library_path(opts, argv[++i]) != 0) {
                    return 1;
                }
            } else {
                fprintf(stderr, "Error: --lib requires a file or directory path\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--is") == 0) {
            /* --is im4p <identifier>: 指定 IM4P 标识符 */
            if (i + 2 < argc && strcmp(argv[i+1], "im4p") == 0) {
                opts->emit_format = "im4p";
                opts->output_format = "im4p";
                opts->im4p_identifier = argv[i+2];
                i += 2;
            } else {
                fprintf(stderr, "Error: --is requires 'im4p <identifier>'\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--base") == 0) {
            /* --base <address>: Mach-O 物理基址 (16进制格式) */
            if (i + 1 < argc) {
                if (parse_u64(argv[++i], &opts->macho_phys_base) != 0) {
                    fprintf(stderr, "Error: --base requires a valid hexadecimal address\n");
                    return 1;
                }
            } else {
                fprintf(stderr, "Error: --base requires an address argument\n");
                return 1;
            }
        } else if (strncmp(argv[i], "-O", 2) == 0) {
            // 处理 -O2
            if (strlen(argv[i]) > 2) {
                opts->optimize_level = atoi(&argv[i][2]);
            } else if (i + 1 < argc) {
                opts->optimize_level = atoi(argv[++i]);
            }
        } else if (strcmp(argv[i], "--optimize") == 0) {
            // 处理 --optimize O2
            if (i + 1 < argc) {
                char *val = argv[++i];
                if (val[0] == 'O') {
                    opts->optimize_level = atoi(val + 1);
                } else {
                    opts->optimize_level = atoi(val);
                }
            }
        } else if (strcmp(argv[i], "-v") == 0) {
            opts->verbose = 1;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        } else {
            // 输入文件
            if (opts->input_count < MAX_INPUT_FILES) {
                opts->input_files[opts->input_count++] = argv[i];
            } else {
                fprintf(stderr, "Error: Too many input files\n");
                return 1;
            }
        }
#endif
    }
    return 0;
}

static char* read_file(const char *filename) {
    FILE *f = fopen(filename, "rb");
    if (!f) {
        fprintf(stderr, "Error: Cannot open file '%s'\n", filename);
        return NULL;
    }
    
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    
    char *content = malloc(size + 1);
    if (!content) {
        fclose(f);
        fprintf(stderr, "Error: Out of memory\n");
        return NULL;
    }
    
    if (fread(content, 1, size, f) != (size_t)size) {
        free(content);
        fclose(f);
        fprintf(stderr, "Error: Failed to read file '%s'\n", filename);
        return NULL;
    }
    
    content[size] = '\0';
    fclose(f);
    
    return content;
}

static char *trim_inplace(char *s) {
    char *end;
    if (!s) return s;
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s == '\0') return s;
    end = s + strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end)) {
        *end = '\0';
        end--;
    }
    return s;
}

static int append_asm_line(char ***lines, size_t *count, size_t *cap, const char *line) {
    char **grown;
    char *dup;
    if (!lines || !count || !cap || !line) return -1;
    if (*count >= *cap) {
        size_t new_cap = (*cap == 0) ? 64 : (*cap * 2);
        grown = (char **)realloc(*lines, new_cap * sizeof(char *));
        if (!grown) return -1;
        *lines = grown;
        *cap = new_cap;
    }
    dup = strdup(line);
    if (!dup) return -1;
    (*lines)[(*count)++] = dup;
    return 0;
}

static void free_asm_lines(char **lines, size_t count) {
    size_t i;
    if (!lines) return;
    for (i = 0; i < count; i++) free(lines[i]);
    free(lines);
}

static int is_word_boundary_char(char c) {
    return !(isalnum((unsigned char)c) || c == '_');
}

static int extract_asm_strings_from_source(const char *src, char ***out_lines, size_t *out_count) {
    const char *p;
    char **lines = NULL;
    size_t count = 0, cap = 0;
    if (!src || !out_lines || !out_count) return -1;
    *out_lines = NULL;
    *out_count = 0;
    p = src;
    while (*p) {
        if ((p == src || is_word_boundary_char(*(p - 1))) &&
            p[0] == 'a' && p[1] == 's' && p[2] == 'm' &&
            is_word_boundary_char(p[3])) {
            const char *q = p + 3;
            int depth = 0;
            while (*q && isspace((unsigned char)*q)) q++;
            if (*q != '{') {
                p++;
                continue;
            }
            depth = 1;
            q++;
            while (*q && depth > 0) {
                if (*q == '/' && q[1] == '/') {
                    q += 2;
                    while (*q && *q != '\n') q++;
                    continue;
                }
                if (*q == '/' && q[1] == '*') {
                    q += 2;
                    while (*q && !(q[0] == '*' && q[1] == '/')) q++;
                    if (*q) q += 2;
                    continue;
                }
                if (*q == '"') {
                    char buf[8192];
                    size_t bi = 0;
                    q++;
                    while (*q && *q != '"') {
                        if (*q == '\\' && q[1] != '\0') {
                            if (q[1] == 'n') {
                                if (bi + 1 < sizeof(buf)) buf[bi++] = '\n';
                                q += 2;
                                continue;
                            }
                            if (bi + 1 < sizeof(buf)) buf[bi++] = q[1];
                            q += 2;
                            continue;
                        }
                        if (bi + 1 < sizeof(buf)) buf[bi++] = *q;
                        q++;
                    }
                    buf[bi] = '\0';
                    if (bi > 0) {
                        char *trimmed;
                        char tmp[8192];
                        snprintf(tmp, sizeof(tmp), "%s", buf);
                        trimmed = trim_inplace(tmp);
                        if (*trimmed != '\0') {
                            if (append_asm_line(&lines, &count, &cap, trimmed) != 0) {
                                free_asm_lines(lines, count);
                                return -1;
                            }
                        }
                    }
                    if (*q == '"') q++;
                    continue;
                }
                if (*q == '{') depth++;
                else if (*q == '}') depth--;
                q++;
            }
            p = q;
            continue;
        }
        p++;
    }
    *out_lines = lines;
    *out_count = count;
    return 0;
}

static void replace_slash_with_underscore(char *s) {
    char *p;
    if (!s) return;
    p = s;
    while (*p) {
        if (*p == '/') {
            char prev = (p == s) ? ' ' : *(p - 1);
            if (p == s ||
                prev == ' ' || prev == '\t' || prev == ',' ||
                prev == '[' || prev == '+' || prev == '-' ||
                prev == '(' || prev == ':') {
                memmove(p, p + 1, strlen(p));
                continue;
            }
            *p = '_';
        }
        p++;
    }
}

static int asm_line_needs_64(const char *line) {
    static const char *needles[] = {
        " rsp", " rbp", " rsi", " rdi", " rip", " r8", " r9", " r10", " r11", " r12", " r13", " r14", " r15"
    };
    size_t i;
    if (!line) return 0;
    for (i = 0; i < sizeof(needles) / sizeof(needles[0]); i++) {
        if (strstr(line, needles[i]) != NULL) return 1;
    }
    if (strstr(line, "aethel2_long_mode_entry:") != NULL) return 1;
    return 0;
}

static int normalize_asm_line(const char *in, char *out, size_t out_sz) {
    char buf[8192];
    char *t;
    char symbuf[8192];
    size_t si = 0, i = 0;
    if (!in || !out || out_sz == 0) return -1;
    snprintf(buf, sizeof(buf), "%s", in);
    t = trim_inplace(buf);
    if (*t == '\0') {
        out[0] = '\0';
        return 0;
    }
    replace_slash_with_underscore(t);
    if (strncmp(t, ".org", 4) == 0 && isspace((unsigned char)t[4])) {
        snprintf(out, out_sz, "org%s", t + 4);
        return 0;
    }
    if (strncmp(t, ".byte", 5) == 0 && isspace((unsigned char)t[5])) {
        snprintf(out, out_sz, "db%s", t + 5);
        return 0;
    }
    if (strncmp(t, ".word", 5) == 0 && isspace((unsigned char)t[5])) {
        snprintf(out, out_sz, "dw%s", t + 5);
        return 0;
    }
    if (strncmp(t, ".long", 5) == 0 && isspace((unsigned char)t[5])) {
        snprintf(out, out_sz, "dd%s", t + 5);
        return 0;
    }
    if (strncmp(t, ".align", 6) == 0 && isspace((unsigned char)t[6])) {
        char *arg = trim_inplace(t + 6);
        snprintf(out, out_sz, "align %s, db 0", arg);
        return 0;
    }
    while (t[i] != '\0' && si + 1 < sizeof(symbuf)) {
        if (t[i] == '.' &&
            (i == 0 || t[i - 1] == ' ' || t[i - 1] == '\t' || t[i - 1] == ',' || t[i - 1] == ':') &&
            (isalnum((unsigned char)t[i + 1]) || t[i + 1] == '_')) {
            i++;
            continue;
        }
        symbuf[si++] = t[i++];
    }
    symbuf[si] = '\0';
    snprintf(out, out_sz, "%s", symbuf);
    return 0;
}

static long file_size_or_neg(const char *path) {
    struct stat st;
    if (!path) return -1;
    if (stat(path, &st) != 0) return -1;
    return (long)st.st_size;
}

static int compile_inline_asm_to_bin(const char *input_file,
                                     const char *output_file,
                                     int machine_bits,
                                     int verbose) {
    char *source = NULL;
    char **lines = NULL;
    size_t line_count = 0;
    char asm_tmp[512];
    int asm_fd = -1;
    FILE *asm_fp = NULL;
    int rc = -1;
    int status = 0;
    int switched64 = 0;
    size_t i;
#ifndef _WIN32
    pid_t child_handle;
#endif

    if (!input_file || !output_file) return 0;
    source = read_file(input_file);
    if (!source) return -1;
    if (extract_asm_strings_from_source(source, &lines, &line_count) != 0) {
        free(source);
        return -1;
    }
    free(source);
    if (line_count == 0) {
        free_asm_lines(lines, line_count);
        return 0;
    }

    asm_fd = create_temp_file_path(asm_tmp, sizeof(asm_tmp), "aasm");
    if (asm_fd < 0) {
        free_asm_lines(lines, line_count);
        return -1;
    }
    asm_fp = fdopen(asm_fd, "w");
    if (!asm_fp) {
        close(asm_fd);
        unlink(asm_tmp);
        free_asm_lines(lines, line_count);
        return -1;
    }

    fprintf(asm_fp, "; auto-generated from %s\n", input_file);
    if (machine_bits == 16) fprintf(asm_fp, "bits 16\n");
    else if (machine_bits == 32) fprintf(asm_fp, "bits 32\n");
    else fprintf(asm_fp, "bits 64\n");

    for (i = 0; i < line_count; i++) {
        char norm[8192];
        if (normalize_asm_line(lines[i], norm, sizeof(norm)) != 0) {
            fclose(asm_fp);
            unlink(asm_tmp);
            free_asm_lines(lines, line_count);
            return -1;
        }
        if (norm[0] == '\0') continue;
        if (!switched64 && machine_bits != 64 && asm_line_needs_64(norm)) {
            fprintf(asm_fp, "bits 64\n");
            switched64 = 1;
        }
        fprintf(asm_fp, "%s\n", norm);
    }
    fclose(asm_fp);

    if (verbose) {
        fprintf(stderr, "[ASM-BIN] direct NASM pipeline: %s -> %s\n", input_file, output_file);
    }

#ifdef _WIN32
    {
        char cmd[8192];
        int n = snprintf(cmd, sizeof(cmd), "nasm -f bin -o \"%s\" \"%s\"", output_file, asm_tmp);
        if (n < 0 || (size_t)n >= sizeof(cmd)) {
            unlink(asm_tmp);
            free_asm_lines(lines, line_count);
            return -1;
        }
        status = system(cmd);
        if (status == 0 && file_size_or_neg(output_file) >= 0) {
            rc = 1;
        } else {
            unlink(output_file);
            rc = -1;
        }
    }
#else
    child_handle = fork();
    if (child_handle == 0) {
        execlp("nasm", "nasm", "-f", "bin", "-o", output_file, asm_tmp, (char *)NULL);
        _exit(127);
    }
    if (child_handle < 0) {
        unlink(asm_tmp);
        free_asm_lines(lines, line_count);
        return -1;
    }
    if (waitpid(child_handle, &status, 0) < 0) {
        unlink(asm_tmp);
        free_asm_lines(lines, line_count);
        return -1;
    }

    if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && file_size_or_neg(output_file) >= 0) {
        rc = 1;
    } else {
        unlink(output_file);
        rc = -1;
    }
#endif

    unlink(asm_tmp);
    free_asm_lines(lines, line_count);
    return rc;
}

static int merge_semantic_result(SemanticResult *dst, const SemanticResult *src) {
    size_t i;
    if (!dst || !src) return -1;

    dst->error_count += src->error_count;
    dst->warning_count += src->warning_count;
    dst->has_metal_block |= src->has_metal_block;
    dst->requires_architect_mode |= src->requires_architect_mode;
    dst->has_rimport |= src->has_rimport;
    dst->trap_hint_count += src->trap_hint_count;
    dst->reloc_dna_count += src->reloc_dna_count;
    dst->ipc_contract_count += src->ipc_contract_count;
    if (src->identity_contract_min_sip > dst->identity_contract_min_sip) {
        dst->identity_contract_min_sip = src->identity_contract_min_sip;
    }

    for (i = 0; i < src->import_count; i++) {
        if (dst->import_count >= 256) {
            fprintf(stderr, "Error: Semantic import table overflow while merging\n");
            return -1;
        }
        dst->imports[dst->import_count++] = src->imports[i];
    }

    return 0;
}

static int merge_program_ast(ASTNode *dst, ASTNode *src) {
    ASTNode **merged_decls;
    int new_count;
    int i;

    if (!dst || !src) return -1;
    if (dst->type != AST_PROGRAM || src->type != AST_PROGRAM) return -1;
    if (src->data.program.decl_count == 0) return 0;

    new_count = dst->data.program.decl_count + src->data.program.decl_count;
    merged_decls = realloc(dst->data.program.declarations, sizeof(ASTNode*) * (size_t)new_count);
    if (!merged_decls) {
        return -1;
    }

    dst->data.program.declarations = merged_decls;
    for (i = 0; i < src->data.program.decl_count; i++) {
        dst->data.program.declarations[dst->data.program.decl_count + i] =
            src->data.program.declarations[i];
    }
    dst->data.program.decl_count = new_count;
    return 0;
}

static uint16_t map_isa_to_contract(const char *isa, int machine_bits) {
    if (!isa) return (machine_bits == 64) ? LET_ISA_X86_64 : LET_ISA_X86;
    if (strcmp(isa, "x86") == 0) {
        return (machine_bits == 64) ? LET_ISA_X86_64 : LET_ISA_X86;
    }
    if (strcmp(isa, "aarch64") == 0) return LET_ISA_AARCH64;
    if (strcmp(isa, "x86_64") == 0 && machine_bits == 64) return LET_ISA_X86_64;
    if (strcmp(isa, "x86_64") == 0) return LET_ISA_X86;
    return LET_ISA_UNKNOWN;
}

static uint8_t default_reloc_width_for_bits(int machine_bits) {
    if (machine_bits <= 16) return 16;
    if (machine_bits <= 32) return 32;
    return 64;
}

/* Canonicalize a file path for dedupe and comparison. */
static int canonical_file_path(const char *in, char *out, size_t out_size) {
    char resolved[4096];
    if (!in || !out || out_size == 0) return -1;
#ifdef _WIN32
    if (_fullpath(resolved, in, sizeof(resolved))) {
        snprintf(out, out_size, "%s", resolved);
        return 0;
    }
#else
    if (realpath(in, resolved)) {
        snprintf(out, out_size, "%s", resolved);
        return 0;
    }
#endif
    snprintf(out, out_size, "%s", in);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Project import resolver                                                    */
/* ------------------------------------------------------------------------- */

static int module_prefix(const char *module, const char *prefix) {
    size_t n;
    if (!module || !prefix) return 0;
    n = strlen(prefix);
    return strncasecmp(module, prefix, n) == 0;
}

/* The source spelling uses backslashes for hierarchy; manifests and disk use
 * forward slashes.  `.` is never a separator. */
static int module_logical_name(const char *module, const char *prefix,
                               char *out, size_t out_size) {
    size_t i, n = 0;
    const char *p = module;
    if (!module || !out || out_size == 0) return -1;
    if (prefix && prefix[0]) {
        size_t plen = strlen(prefix);
        if (!module_prefix(module, prefix)) return -1;
        p = module + plen;
    }
    if (!*p) return -1;
    for (i = 0; p[i]; i++) {
        char c = p[i];
        if (c == '.') return -1;
        if (c == '\\') c = '/';
        if (n + 1 >= out_size) return -1;
        out[n++] = c;
    }
    out[n] = '\0';
    return 0;
}

static int aecf_find_external(const AecfConfig *aecf, const char *alias,
                              const char **value) {
    int i;
    if (!aecf || !alias || !value) return -1;
    for (i = 0; i < aecf->external_count; i++) {
        if (strcasecmp(aecf->external_names[i], alias) == 0) {
            *value = aecf->external_urls[i];
            return 0;
        }
    }
    return -1;
}

static int aecf_find_aecb(const AecfConfig *aecf, const char *name,
                          const char **path) {
    int i;
    if (!aecf || !name || !path) return -1;
    for (i = 0; i < aecf->aecb_count; i++) {
        if (strcasecmp(aecf->aecb_names[i], name) == 0) {
            *path = aecf->aecb_paths[i];
            return 0;
        }
    }
    return -1;
}

static int ensure_directory(const char *path) {
    char tmp[4096];
    char *p;
    if (!path || !path[0]) return -1;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
#ifdef _WIN32
            if (mkdir(tmp) != 0 && errno != EEXIST) return -1;
#else
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
#endif
            *p = saved;
        }
    }
#ifdef _WIN32
    return (mkdir(tmp) != 0 && errno != EEXIST) ? -1 : 0;
#else
    return (mkdir(tmp, 0755) != 0 && errno != EEXIST) ? -1 : 0;
#endif
}

static char *shell_quote(const char *s) {
    size_t i, n = 0;
    char *out;
    if (!s) return NULL;
    out = (char *)malloc(strlen(s) * 4 + 3);
    if (!out) return NULL;
    out[n++] = '\'';
    for (i = 0; s[i]; i++) {
        if (s[i] == '\'') {
            memcpy(out + n, "'\\''", 4);
            n += 4;
        } else {
            out[n++] = s[i];
        }
    }
    out[n++] = '\'';
    out[n] = '\0';
    return out;
}

static int command_succeeded(int rc) {
    if (rc == -1) return 0;
#ifdef _WIN32
    return rc == 0;
#else
    if (WIFEXITED(rc) && WEXITSTATUS(rc) == 0) return 1;
    return 0;
#endif
}

static void sha256_hex(const char *text, char out[65]) {
    uint8_t digest[AETHEL_SHA256_DIGEST_SIZE];
    size_t i;
    aethel_sha256((const uint8_t *)text, strlen(text), digest);
    for (i = 0; i < AETHEL_SHA256_DIGEST_SIZE; i++) {
        snprintf(out + i * 2, 3, "%02x", digest[i]);
    }
    out[64] = '\0';
}

/* Download/cache one [External] URL.  git is the primary transport; a GitHub
 * codeload zip is the fallback.  The cache is content-addressed by URL and is
 * reused without touching the network, so repeat builds work offline. */
static int external_url_root(const AecfConfig *aecf, const char *url,
                             char *out, size_t out_size) {
    char digest[65];
    char cache_dir[4096];
    char cache_root[4096];
    char probe[8192];
    char tmp[4096];
    char command[16384];
    const char *base;
    if (!aecf || !aecf->config_dir || !url || !out || out_size == 0) return -1;
    sha256_hex(url, digest);
    snprintf(cache_dir, sizeof(cache_dir), "%s/.aethelium/cache", aecf->config_dir);
    snprintf(cache_root, sizeof(cache_root), "%s/%s", cache_dir, digest);
    snprintf(probe, sizeof(probe), "%s/Package.aecf", cache_root);
    if (file_is_readable(probe)) {
        snprintf(out, out_size, "%s", cache_root);
        return 0;
    }
    if (ensure_directory(cache_dir) != 0) {
        fprintf(stderr, "[AECF] Error: cannot create external cache '%s'\n", cache_dir);
        return -1;
    }
    if (path_is_directory(cache_root)) {
        char rmcmd[16384];
        char *qr = shell_quote(cache_root);
        if (qr) { snprintf(rmcmd, sizeof(rmcmd), "rm -rf %s", qr); (void)system(rmcmd); free(qr); }
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", cache_root, (long)getpid());
    if (ensure_directory(tmp) != 0) {
        fprintf(stderr, "[AECF] Error: cannot create temporary fetch directory '%s'\n", tmp);
        return -1;
    }
    {
        char rmcmd[16384];
        char *qt0 = shell_quote(tmp);
        if (qt0) { snprintf(rmcmd, sizeof(rmcmd), "rm -rf %s", qt0); (void)system(rmcmd); free(qt0); }
    }
    {
        char *q = shell_quote(url);
        char *qt = shell_quote(tmp);
        if (!q || !qt) { free(q); free(qt); return -1; }
        snprintf(command, sizeof(command), "git clone --depth 1 -- %s %s", q, qt);
        free(q); free(qt);
    }
    if (command_succeeded(system(command))) {
        if (rename(tmp, cache_root) != 0) {
            /* A concurrent builder may have won the race; reuse it if valid. */
            snprintf(probe, sizeof(probe), "%s/Package.aecf", cache_root);
            if (!file_is_readable(probe)) {
                fprintf(stderr, "[AECF] Error: cannot publish external cache '%s'\n", cache_root);
                return -1;
            }
        }
    } else {
        /* GitHub codeload fallback. */
        const char *gh = NULL;
        char owner_repo[1024];
        char zip_url[2048];
        char zip_path[4096];
        int ok = 0;
        if (strncmp(url, "https://github.com/", 19) == 0) gh = url + 19;
        else if (strncmp(url, "http://github.com/", 18) == 0) gh = url + 18;
        if (gh) {
            size_t n = strlen(gh);
            while (n > 0 && (gh[n - 1] == '/' || gh[n - 1] == '\n')) n--;
            if (n >= 4 && strcmp(gh + n - 4, ".git") == 0) n -= 4;
            if (n > 0 && n < sizeof(owner_repo)) {
                memcpy(owner_repo, gh, n);
                owner_repo[n] = '\0';
                snprintf(zip_path, sizeof(zip_path), "%s.zip", tmp);
                {
                    const char *branches[] = { "main", "master" };
                    size_t bi;
                    for (bi = 0; bi < 2 && !ok; bi++) {
                        char *qz = NULL;
                        char *qzp = NULL;
                        snprintf(zip_url, sizeof(zip_url),
                                 "https://codeload.github.com/%s/zip/refs/heads/%s",
                                 owner_repo, branches[bi]);
                        qz = shell_quote(zip_url);
                        qzp = shell_quote(zip_path);
                        if (qz && qzp) {
                            snprintf(command, sizeof(command),
                                     "curl -fL --retry 2 -o %s %s || wget -q -O %s %s",
                                     qzp, qz, qzp, qz);
                            if (command_succeeded(system(command))) {
                                char unzip_cmd[16384];
                                char *qu = shell_quote(tmp);
                                char *qzp2 = shell_quote(zip_path);
                                if (qu && qzp2) {
                                    snprintf(unzip_cmd, sizeof(unzip_cmd),
                                             "unzip -q -o %s -d %s", qzp2, qu);
                                    if (command_succeeded(system(unzip_cmd))) ok = 1;
                                }
                                free(qu); free(qzp2);
                            }
                        }
                        free(qz); free(qzp);
                    }
                }
                if (ok) {
                    /* The zip expands to <repo>-<branch>/; flatten it. */
                    DIR *d = opendir(tmp);
                    if (d) {
                        struct dirent *ent;
                        char only[4096] = {0};
                        int dirs = 0;
                        while ((ent = readdir(d)) != NULL) {
                            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
                            if (DIRENT_IS_DIR(tmp, ent)) {
                                dirs++;
                                snprintf(only, sizeof(only), "%s/%s", tmp, ent->d_name);
                            }
                        }
                        closedir(d);
                        if (dirs == 1) {
                            char promote[4096];
                            snprintf(promote, sizeof(promote), "%s.promote", tmp);
                            if (rename(only, promote) == 0) {
                                char rmcmd[16384];
                                char *qt = shell_quote(tmp);
                                if (qt) {
                                    snprintf(rmcmd, sizeof(rmcmd), "rm -rf %s", qt);
                                    (void)system(rmcmd);
                                    free(qt);
                                }
                                if (rename(promote, tmp) != 0) ok = 0;
                            }
                        }
                    }
                }
            }
        }
        if (ok) {
            if (rename(tmp, cache_root) != 0) {
                snprintf(probe, sizeof(probe), "%s/Package.aecf", cache_root);
                if (!file_is_readable(probe)) {
                    fprintf(stderr, "[AECF] Error: cannot publish external cache '%s'\n", cache_root);
                    return -1;
                }
            }
        } else {
            char rmcmd[16384];
            char *qt = shell_quote(tmp);
            if (qt) { snprintf(rmcmd, sizeof(rmcmd), "rm -rf %s", qt); (void)system(rmcmd); free(qt); }
            fprintf(stderr,
                    "[AECF] Error: cannot fetch external library '%s'. "
                    "Provide a local directory or make the URL reachable.\n", url);
            return -1;
        }
    }
    base = cache_root;
    snprintf(probe, sizeof(probe), "%s/Package.aecf", base);
    if (!file_is_readable(probe)) {
        fprintf(stderr, "[AECF] Error: external library '%s' has no Package.aecf at its root\n", url);
        return -1;
    }
    snprintf(out, out_size, "%s", base);
    return 0;
}

static int external_package_root(const AecfConfig *aecf, const char *value,
                                 char *out, size_t out_size) {
    char probe[8192];
    if (!value || !out || out_size == 0) return -1;
    if (strstr(value, "://") || strncmp(value, "git@", 4) == 0) {
        return external_url_root(aecf, value, out, out_size);
    }
    snprintf(probe, sizeof(probe), "%s/Package.aecf", value);
    if (!file_is_readable(probe)) {
        fprintf(stderr,
                "[AECF] Error: external library root '%s' must contain Package.aecf\n",
                value);
        return -1;
    }
    snprintf(out, out_size, "%s", value);
    return 0;
}

static int resolve_external_import(const AecfConfig *aecf, const char *module,
                                   const char *target, char *out, size_t out_size) {
    char alias[256];
    char logical[512];
    char root[4096];
    char manifest[8192];
    const char *value = NULL;
    const char *sep;
    size_t alias_len;
    if (!aecf || !module || !target || !out || out_size == 0) return -1;
    sep = strchr(module, '\\');
    alias_len = sep ? (size_t)(sep - module) : strlen(module);
    if (alias_len == 0 || alias_len >= sizeof(alias)) return -1;
    memcpy(alias, module, alias_len);
    alias[alias_len] = '\0';
    if (aecf_find_external(aecf, alias, &value) != 0) return -1;
    if (external_package_root(aecf, value, root, sizeof(root)) != 0) return -1;
    if (module_logical_name(module, NULL, logical, sizeof(logical)) != 0) {
        fprintf(stderr, "invalid module name '%s' ('.' is forbidden; use the backslash separator)\n",
                module);
        return -1;
    }
    snprintf(manifest, sizeof(manifest), "%s/Package.aecf", root);
    if (manifest_module_lookup(manifest, target, logical, out, out_size) != 0) {
        fprintf(stderr,
                "[AECF] Error: package '%s' does not declare module '%s' in Package.aecf\n",
                alias, logical);
        return -1;
    }
    return 0;
}

static int resolve_import_path(const AecfConfig *aecf, const char *module,
                               const char *target, char *out, size_t out_size) {
    char lib_root[1024];
    char logical[512];
    char manifest[4096];
    if (!module || !out || out_size == 0) return -1;
    out[0] = '\0';
    if (module_prefix(module, "CORE\\")) {
        if (module_logical_name(module, "CORE\\", logical, sizeof(logical)) != 0) {
            fprintf(stderr, "Error: invalid CORE module '%s' (use CORE\\<name>)\n", module);
            return -1;
        }
        if (find_aelibrary_root(lib_root, sizeof(lib_root)) != 0) {
            fprintf(stderr,
                    "Error: `%s` requires the core library at <install-root>/Library. "
                    "Run setup.sh (macOS/Linux) or setup.bat (Windows).\n", module);
            return -1;
        }
        snprintf(manifest, sizeof(manifest), "%s/Library.aecf", lib_root);
        if (manifest_module_lookup(manifest, target, logical, out, out_size) != 0) {
            fprintf(stderr,
                    "Error: core module '%s' is not declared in Library.aecf [Module]. "
                    "Add it to the AELibrary manifest.\n", logical);
            return -1;
        }
        return 0;
    }
    if (resolve_external_import(aecf, module, target, out, out_size) == 0) {
        return 0;
    }
    fprintf(stderr,
            "Error: unresolved import '%s'. Source imports are `CORE\\<module>` or "
            "an [External] package alias declared in config.aecf.\n", module);
    return -1;
}


/* ------------------------------------------------------------------------- */
/* `use "name"` -> AECB library contract                                      */
/* ------------------------------------------------------------------------- */

static int host_library_registered(CodeGenerator *gen, const char *name) {
    size_t n = 0, i;
    const CodegenHostLibrary *libs = codegen_host_libraries(gen, &n);
    for (i = 0; i < n; i++) {
        if (libs[i].logical && strcasecmp(libs[i].logical, name) == 0) return 1;
    }
    return 0;
}

static int read_whole_file(const char *path, uint8_t **out, size_t *out_size) {
    FILE *f;
    long size;
    uint8_t *data;
    if (!path || !out || !out_size) return -1;
    *out = NULL;
    *out_size = 0;
    f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > (long)(64u * 1024u * 1024u)) { fclose(f); return -1; }
    data = (uint8_t *)malloc(size ? (size_t)size : 1);
    if (!data) { fclose(f); return -1; }
    if (size && fread(data, 1, (size_t)size, f) != (size_t)size) {
        free(data); fclose(f); return -1;
    }
    fclose(f);
    *out = data;
    *out_size = (size_t)size;
    return 0;
}

static int register_aecb_static(CodeGenerator *gen, const AecbDocument *doc,
                                const AecbLibrary *lib, const char *name,
                                char *err, size_t err_size) {
    uint8_t *blob = NULL;
    size_t blob_size = 0;
    AethelArtifactSymbols syms;
    size_t i;
    int registered = 0;
    if (read_whole_file(lib->path, &blob, &blob_size) != 0) {
        snprintf(err, err_size, "cannot read static artifact '%s'", lib->path);
        return -1;
    }
    if (artifact_collect_symbols(lib->path, 0, &syms, err, err_size) != 0) {
        free(blob);
        return -1;
    }
    if (codegen_register_host_library(gen, name, lib->path, 2, 0, NULL) != 0 ||
        codegen_register_static_blob(gen, name, blob, blob_size) != 0) {
        snprintf(err, err_size, "out of memory registering static library '%s'", name);
        artifact_symbols_free(&syms);
        free(blob);
        return -1;
    }
    free(blob);
    for (i = 0; i < aecb_export_count(doc); i++) {
        const AecbExport *ex = aecb_exports(doc) + i;
        uint64_t offset = ex->offset;
        const AethelArtifactSymbol *sym;
        if (strcasecmp(ex->library, name) != 0) continue;
        if (!ex->has_offset) {
            sym = artifact_find_symbol(&syms, ex->symbol ? ex->symbol : ex->name);
            if (!sym) {
                snprintf(err, err_size,
                         "static export '%s' (symbol '%s') was not found in '%s'",
                         ex->name, ex->symbol ? ex->symbol : "?", lib->path);
                artifact_symbols_free(&syms);
                return -1;
            }
            offset = sym->offset;
        }
        if (codegen_register_host_export(gen, name, ex->name,
                                         ex->symbol ? ex->symbol : ex->name,
                                         offset, 1) != 0) {
            snprintf(err, err_size, "out of memory registering static export '%s'", ex->name);
            artifact_symbols_free(&syms);
            return -1;
        }
        registered++;
    }
    if (registered == 0) {
        for (i = 0; i < syms.count; i++) {
            if (codegen_register_host_export(gen, name, syms.items[i].name,
                                             syms.items[i].name,
                                             syms.items[i].offset, 1) != 0) {
                snprintf(err, err_size, "out of memory registering static export '%s'",
                         syms.items[i].name);
                artifact_symbols_free(&syms);
                return -1;
            }
        }
    }
    artifact_symbols_free(&syms);
    return 0;
}

static int register_aecb_library(CodeGenerator *gen, const AecbDocument *doc,
                                 const char *name, char *err, size_t err_size) {
    const AecbLibrary *lib = aecb_find_library(doc, name);
    size_t i;
    if (!lib) {
        snprintf(err, err_size,
                 "the AECB declares no [Dylib/%s], [Dll/%s] or [Static/%s]",
                 name, name, name);
        return -1;
    }
    if (lib->kind == AECB_LIBRARY_STATIC) {
        return register_aecb_static(gen, doc, lib, name, err, err_size);
    }
    if (host_library_registered(gen, name)) return 0;
    if (codegen_register_host_library(gen, name, lib->path,
                                      lib->kind == AECB_LIBRARY_DYLIB ? 1 : 1,
                                      lib->kind == AECB_LIBRARY_DYLIB ? 1 : 2,
                                      lib->kind == AECB_LIBRARY_DLL ? lib->path : NULL) != 0) {
        snprintf(err, err_size, "out of memory registering library '%s'", name);
        return -1;
    }
    for (i = 0; i < aecb_export_count(doc); i++) {
        const AecbExport *ex = aecb_exports(doc) + i;
        if (strcasecmp(ex->library, name) != 0) continue;
        if (codegen_register_host_export(gen, name, ex->name,
                                         ex->symbol ? ex->symbol : ex->name,
                                         0, 0) != 0) {
            snprintf(err, err_size, "out of memory registering export '%s'", ex->name);
            return -1;
        }
    }
    /* Explicit [Export/...] always wins.  When a dynamic library is a local
     * file and has no explicit map, expose its real export table as a fallback
     * (names only; the call site still provides the binary symbol via @link). */
    {
        int explicit = 0;
        for (i = 0; i < aecb_export_count(doc); i++) {
            if (strcasecmp(aecb_exports(doc)[i].library, name) == 0) { explicit = 1; break; }
        }
        if (!explicit && file_is_readable(lib->path)) {
            AethelArtifactSymbols syms;
            if (artifact_collect_symbols(lib->path, 1, &syms, err, err_size) == 0) {
                for (i = 0; i < syms.count; i++) {
                    const char *visible = syms.items[i].name;
                    if (visible[0] == '_' && visible[1]) visible++;
                    codegen_register_host_export(gen, name, visible,
                                                 syms.items[i].name, 0, 0);
                }
                artifact_symbols_free(&syms);
            }
        }
    }
    return 0;
}

static int resolve_use_name(CompilerOptions *opts, CodeGenerator *gen,
                            const char *name, const char *from_file) {
    const char *aecb_path = NULL;
    AecbDocument *doc = NULL;
    char err[512];
    char path[4096];
    int rc = -1;

    if (host_library_registered(gen, name)) return 0;
    err[0] = '\0';
    if (opts->project_config &&
        aecf_find_aecb(opts->project_config, name, &aecb_path) == 0) {
        doc = aecb_parse_file(aecb_path, err, sizeof(err));
        if (!doc) {
            fprintf(stderr, "[USE] Error: cannot parse AECB '%s': %s\n", aecb_path, err);
            return -1;
        }
        if (register_aecb_library(gen, doc, name, err, sizeof(err)) != 0) {
            fprintf(stderr, "[USE] Error: %s\n", err);
            aecb_destroy(doc);
            return -1;
        }
        aecb_destroy(doc);
        if (opts->verbose) fprintf(stderr, "[USE] %s -> %s\n", name, aecb_path);
        return 0;
    }

    /* Legacy/direct path fallback.  The name must look like a path or carry a
     * known binary suffix; a bare unknown name is an error, never a guess. */
    if (strstr(name, "/") || strstr(name, "\\")) {
        char dirbuf[4096];
        snprintf(dirbuf, sizeof(dirbuf), "%s", from_file ? from_file : "");
        path_parent_inplace(dirbuf);
        if (name[0] == '/' || (isalpha((unsigned char)name[0]) && name[1] == ':')) {
            snprintf(path, sizeof(path), "%s", name);
        } else {
            snprintf(path, sizeof(path), "%s/%s", dirbuf[0] ? dirbuf : ".", name);
        }
    } else {
        char dirbuf[4096];
        snprintf(dirbuf, sizeof(dirbuf), "%s", from_file ? from_file : "");
        path_parent_inplace(dirbuf);
        if (name[0] == '/' || (isalpha((unsigned char)name[0]) && name[1] == ':')) {
            snprintf(path, sizeof(path), "%s", name);
        } else {
            snprintf(path, sizeof(path), "%s/%s", dirbuf[0] ? dirbuf : ".", name);
        }
    }
    {
        size_t n = strlen(path);
        int is_aecb = n >= 5 && strcasecmp(path + n - 5, ".aecb") == 0;
        int is_dylib = n >= 6 && strcasecmp(path + n - 6, ".dylib") == 0;
        int is_dll = n >= 4 && strcasecmp(path + n - 4, ".dll") == 0;
        if (is_aecb) {
            doc = aecb_parse_file(path, err, sizeof(err));
            if (!doc) {
                fprintf(stderr, "[USE] Error: cannot parse AECB '%s': %s\n", path, err);
                return -1;
            }
            if (aecb_library_count(doc) == 1) {
                const AecbLibrary *only = aecb_libraries(doc);
                if (register_aecb_library(gen, doc, only->name, err, sizeof(err)) != 0) {
                    fprintf(stderr, "[USE] Error: %s\n", err);
                    aecb_destroy(doc);
                    return -1;
                }
                rc = 0;
            } else if (aecb_find_library(doc, name) != NULL) {
                rc = register_aecb_library(gen, doc, name, err, sizeof(err));
            } else {
                fprintf(stderr,
                        "[USE] Error: '%s' declares %d libraries; select one by name via "
                        "config.aecf [AECB]\n", path, (int)aecb_library_count(doc));
            }
            aecb_destroy(doc);
            return rc;
        }
        if (is_dylib || is_dll) {
            const char *base = strrchr(path, '/');
            char logical[256];
            size_t ln;
            base = base ? base + 1 : path;
            ln = strlen(base);
            if (is_dylib && ln > 6) ln -= 6;
            else if (is_dll && ln > 4) ln -= 4;
            if (ln >= sizeof(logical)) ln = sizeof(logical) - 1;
            memcpy(logical, base, ln);
            logical[ln] = '\0';
            if (is_dll) {
                char dllname[256];
                snprintf(dllname, sizeof(dllname), "%s", base);
                if (codegen_register_host_library(gen, logical, path, 1, 2, dllname) != 0) return -1;
            } else {
                if (codegen_register_host_library(gen, logical, path, 1, 1, NULL) != 0) return -1;
            }
            if (opts->verbose) fprintf(stderr, "[USE] %s -> %s\n", logical, path);
            return 0;
        }
    }
    {
        size_t n = strlen(path);
        int looks_like_path = strstr(name, "/") != NULL || strstr(name, "\\") != NULL;
        int known_suffix = (n >= 4 && strcasecmp(path + n - 4, ".bin") == 0) ||
                           (n >= 2 && strcasecmp(path + n - 2, ".o") == 0) ||
                           (n >= 2 && strcasecmp(path + n - 2, ".a") == 0);
        if (!looks_like_path && !known_suffix) {
            fprintf(stderr,
                    "[USE] Error: unresolved use '%s'. Declare it in config.aecf [AECB] "
                    "or give a .bin/.o/.a/.dylib/.dll path.\n", name);
            return -1;
        }
    }
    /* Raw legacy artifact: only --aecb can place it, and the user is told to
     * migrate to an AECB [Static] contract. */
    if (opts->use_count < 64) {
        fprintf(stderr,
                "[USE] warning: '%s' is treated as a legacy raw artifact; declare it in "
                "config.aecf [AECB] as a [Static] library instead\n", name);
        opts->use_files[opts->use_count++] = strdup(path);
        return 0;
    }
    fprintf(stderr, "[USE] Error: too many use artifacts\n");
    return -1;
}

static int run_compiler(CompilerOptions *opts) {
    const char *effective_mode = opts->mode;
    const char *effective_target_mode = opts->target_mode;
    LetEmitOptions let_emit_opts;
    LetWeaveOptions let_weave_opts;
    // 编译模式：支持多个输入文件用于内核构建
    if (opts->input_count == 0) {
        fprintf(stderr, "Error: No input files specified.\n");
        return 1;
    }

    if (opts->debug) {
        printf("[DEBUG] Compiler Debug Mode Enabled\n");
        printf("[DEBUG] Input files: %d\n", opts->input_count);
        for (int i = 0; i < opts->input_count; i++) {
            printf("[DEBUG]   [%d] %s\n", i + 1, opts->input_files[i]);
        }
        printf("[DEBUG] Output file: %s\n", opts->output_file);
        printf("[DEBUG] Target mode: %s\n", opts->target_mode);
        printf("[DEBUG] Optimization level: O%d\n", opts->optimize_level);
        printf("[DEBUG] Debug flags enabled\n");
    }

    if (opts->verbose) {
        printf("[INFO] 编译中: %d 个文件 -> %s\n", opts->input_count, opts->output_file);
        printf("[INFO] 目标模式: %s\n", opts->target_mode);
        printf("[INFO] 优化级别: O%d\n", opts->optimize_level);
        if (opts->freestanding) printf("[INFO] 模式: 裸机 (无 libc)\n");
        if (opts->no_default_libs) printf("[INFO] 标志: 不使用默认库\n");
        if (opts->no_shared_libs) printf("[INFO] 标志: 不使用共享库\n");
        if (opts->bundle_dependencies) printf("[INFO] 标志: 打包依赖\n");
        if (opts->bundle_all_dependencies) printf("[INFO] 标志: 打包所有依赖\n");
        if (opts->app_package) printf("[INFO] 标志: 应用程序包 (IYA) 格式\n");
        printf("[INFO] 机器契约: isa=%s bits=%d\n", opts->isa, opts->machine_bits);
        if (opts->debug) printf("[INFO] 模式: 调试信息已启用\n");
    }
    
    /* 检测目标格式 */
    const char *output_file = opts->output_file;
    int target_format = FORMAT_AETB;  /* 默认 */
    const char *import_target = "Linux";
    AecbDocument *aecb_doc = NULL;
    AecbArtifact use_items[64];
    char use_names[64][128];
    uint8_t *use_data[64];
    size_t use_n = 0;
    memset(use_items, 0, sizeof(use_items));
    memset(use_names, 0, sizeof(use_names));
    memset(use_data, 0, sizeof(use_data));
    if (opts->aecb_file) {
        target_format = FORMAT_AECB;
    } else if (opts->emit_format) {
        if (strcmp(opts->emit_format, "aki") == 0) target_format = FORMAT_AKI;
        else if (strcmp(opts->emit_format, "let") == 0) target_format = FORMAT_LET;
        else if (strcmp(opts->emit_format, "srv") == 0) target_format = FORMAT_SRV;
        else if (strcmp(opts->emit_format, "hda") == 0) target_format = FORMAT_HDA;
        else if (strcmp(opts->emit_format, "efi") == 0 || strcmp(opts->emit_format, "uefi_app") == 0) target_format = FORMAT_EFI;
        else if (strcmp(opts->emit_format, "pe") == 0) target_format = FORMAT_PE;
        else if (strcmp(opts->emit_format, "exe") == 0) target_format = FORMAT_EXE;
        else if (strcmp(opts->emit_format, "bin") == 0) target_format = FORMAT_BIN;
        else if (strcmp(opts->emit_format, "rom") == 0) target_format = FORMAT_ROM;
        else if (strcmp(opts->emit_format, "macho") == 0) target_format = FORMAT_MACHO;
        else if (strcmp(opts->emit_format, "macos") == 0) target_format = FORMAT_MACOS;
        else if (strcmp(opts->emit_format, "im4p") == 0) target_format = FORMAT_IM4P;
        else if (strcmp(opts->emit_format, "wsys") == 0) target_format = FORMAT_WSYS;
        else if (strcmp(opts->emit_format, "aeb") == 0) target_format = FORMAT_AEB;
        else target_format = FORMAT_AETB;
    } else if (strstr(output_file, ".aeb") != NULL) {
        /* E-0.5 / D-45: standalone loadable AETB core.  Sniffed BEFORE `.aetb`
         * style fallbacks; the payload is byte-for-byte a `.aetb`. */
        target_format = FORMAT_AEB;
    } else if (strstr(output_file, ".aki") != NULL) {
        target_format = FORMAT_AKI;
    } else if (strstr(output_file, ".let") != NULL) {
        target_format = FORMAT_LET;
    } else if (strstr(output_file, ".srv") != NULL) {
        target_format = FORMAT_SRV;
    } else if (strstr(output_file, ".hda") != NULL) {
        target_format = FORMAT_HDA;
    } else if (strstr(output_file, ".EFI") != NULL || strstr(output_file, ".efi") != NULL) {
        target_format = FORMAT_EFI;
    } else if (strstr(output_file, ".exe") != NULL || strstr(output_file, ".EXE") != NULL) {
        target_format = FORMAT_EXE;
    } else if (strstr(output_file, ".bin") != NULL) {
        target_format = FORMAT_BIN;
    } else if (strstr(output_file, ".rom") != NULL) {
        target_format = FORMAT_ROM;
    } else if (strstr(output_file, ".macho") != NULL) {
        target_format = FORMAT_MACHO;
    } else if (strstr(output_file, ".macos") != NULL) {
        target_format = FORMAT_MACOS;
    } else if (strstr(output_file, ".im4p") != NULL) {
        target_format = FORMAT_IM4P;
    } else if (strstr(output_file, ".sys") != NULL || strstr(output_file, ".SYS") != NULL) {
        target_format = FORMAT_WSYS;
    }
    
    AetheliumAbiProfile abi_profile;
    int have_abi_profile = 0;
    memset(&abi_profile, 0, sizeof(abi_profile));
    if (target_format == FORMAT_AECB) {
        char aecb_err[512];
        char abi_path[1024];
        char lib_root[1024];
        char abi_rel[1024];
        const char *abi_name = NULL;
        char *abi_resolved = NULL;
        aecb_doc = aecb_parse_file(opts->aecb_file, aecb_err, sizeof(aecb_err));
        if (!aecb_doc) {
            fprintf(stderr, "Error: AECB parse failed: %s\n", aecb_err);
            return 1;
        }
        if (aecb_bits(aecb_doc) != 64) {
            fprintf(stderr, "Error: AECB: only 64-bit targets are supported currently\n");
            aecb_destroy(aecb_doc);
            return 1;
        }
        opts->isa = (char *)aecb_isa(aecb_doc);
        opts->machine_bits = aecb_bits(aecb_doc);
        if (strcmp(opts->isa, "arm64") == 0 || strcmp(opts->isa, "aarch64") == 0) {
            opts->isa = "aarch64";
        } else if (strcmp(opts->isa, "x86_64") != 0 && strcmp(opts->isa, "x86") != 0) {
            fprintf(stderr, "Error: AECB: unsupported ISA '%s'\n", aecb_isa(aecb_doc));
            aecb_destroy(aecb_doc);
            return 1;
        }
        if (aecb_abi_path(aecb_doc) && aecb_abi_path(aecb_doc)[0]) {
            abi_resolved = strdup(aecb_abi_path(aecb_doc));
            if (!abi_resolved) {
                fprintf(stderr, "Error: AECB: cannot resolve [ABI] path\n");
                aecb_destroy(aecb_doc);
                return 1;
            }
            if (aethel_abi_profile_load(abi_resolved, &abi_profile,
                                        aecb_err, sizeof(aecb_err)) != 0) {
                fprintf(stderr, "Error: AECB ABI profile: %s\n", aecb_err);
                free(abi_resolved); aecb_destroy(aecb_doc);
                return 1;
            }
            free(abi_resolved);
            have_abi_profile = 1;
        } else {
            const char *target = (aecb_runtime(aecb_doc) &&
                                  strcmp(aecb_runtime(aecb_doc), "darwin") == 0)
                                     ? "Darwin" : "Linux";
            abi_name = (strcmp(target, "Darwin") == 0)
                           ? "darwin-arm64.aecb" : "linux-arm64.aecb";
            if (find_aelibrary_root(lib_root, sizeof(lib_root)) != 0 ||
                library_manifest_lookup(lib_root, target, "ABI",
                                        abi_rel, sizeof(abi_rel)) != 0) {
                fprintf(stderr, "Error: core library is not installed: expected "
                                "<install-root>/Library/Library.aecf. "
                                "Run ./setup.sh (macOS/Linux) or setup.bat (Windows).\n");
                aecb_destroy(aecb_doc);
                return 1;
            }
            snprintf(abi_path, sizeof(abi_path), "%s/%s", lib_root, abi_rel);
            if (aethel_abi_profile_load(abi_path, &abi_profile,
                                        aecb_err, sizeof(aecb_err)) != 0) {
                fprintf(stderr, "Error: AECB ABI profile: %s\n", aecb_err);
                aecb_destroy(aecb_doc);
                return 1;
            }
            have_abi_profile = 1;
        }

        if (opts->verbose) {
            printf("[INFO] AECB: %s (%s), ISA=%s, ABI=%s\n",
                   aecb_doc ? aecb_name(aecb_doc) : "?", opts->aecb_file,
                   opts->isa, abi_profile.name);
        }
    } else if (target_format == FORMAT_MACOS) {
        char abi_path[1024];
        char abi_err[512];
        if (opts->isa_explicit && strcmp(opts->isa, "aarch64") != 0) {
            fprintf(stderr, "Error: --format macos currently supports aarch64 only "
                            "(requested isa=%s)\n", opts->isa ? opts->isa : "?");
            return 1;
        }
        if (opts->machine_bits != 64) {
            fprintf(stderr, "Error: --format macos requires --machine-bits 64\n");
            return 1;
        }
        /* The macOS native emitter consumes the [ABI] profile for every host
         * service (write/exit/entry).  The layout stays native; the ABI is data. */
        opts->isa = "aarch64";
        opts->machine_bits = 64;
        {
            char lib_root[1024];
            char abi_rel[1024];
            if (find_aelibrary_root(lib_root, sizeof(lib_root)) != 0 ||
                library_manifest_lookup(lib_root, "Darwin", "ABI",
                                        abi_rel, sizeof(abi_rel)) != 0) {
                fprintf(stderr, "Error: core library is not installed: expected "
                                "<install-root>/Library/Library.aecf. "
                                "Run ./setup.sh (macOS/Linux) or setup.bat (Windows).\n");
                return 1;
            }
            snprintf(abi_path, sizeof(abi_path), "%s/%s", lib_root, abi_rel);
        }
        if (aethel_abi_profile_load(abi_path, &abi_profile, abi_err, sizeof(abi_err)) != 0) {
            fprintf(stderr, "Error: invalid ABI profile: %s\n", abi_err);
            return 1;
        }
        have_abi_profile = 1;
        if (opts->verbose) {
            printf("[INFO] ABI profile: %s (%s)\n", abi_profile.name, abi_path);
        }
        /* Prepend the Darwin runtime module so its Runtime/... wrappers are
         * visible to the user unit.  It contains only extern declarations and
         * constants; unused wrappers are removed by DCE. */
        {
            char runtime_path[1024];
            char lib_root[1024];
            char runtime_rel[1024];
            if (find_aelibrary_root(lib_root, sizeof(lib_root)) != 0 ||
                library_manifest_lookup(lib_root, "Darwin", "Runtime",
                                        runtime_rel, sizeof(runtime_rel)) != 0) {
                fprintf(stderr, "Error: core library runtime is missing from "
                                "<install-root>/Library. Re-run setup.\n");
                return 1;
            }
            snprintf(runtime_path, sizeof(runtime_path), "%s/%s", lib_root, runtime_rel);
            if (access(runtime_path, R_OK) == 0) {
                int already = 0;
                for (int ri = 0; ri < opts->input_count; ri++) {
                    const char *base = strrchr(opts->input_files[ri], '/');
                    base = base ? base + 1 : opts->input_files[ri];
                    if (strcmp(base, "darwin.ae") == 0) { already = 1; break; }
                }
                if (!already && opts->input_count > 0) {
                    if (opts->input_count < MAX_INPUT_FILES) {
                        for (int ri = opts->input_count; ri > 0; ri--) {
                            opts->input_files[ri] = opts->input_files[ri - 1];
                        }
                        opts->input_files[0] = strdup(runtime_path);
                        opts->input_count++;
                        if (opts->verbose) {
                            printf("[INFO] Darwin runtime prelude: %s\n", runtime_path);
                        }
                    }
                }
            } else if (opts->verbose) {
                printf("[INFO] Darwin runtime module not found; user externs are required\n");
            }
        }
    }
    if (opts->verbose) {
        const char *fmt_name = "AETB";
        switch (target_format) {
            case FORMAT_LET: fmt_name = "LET"; break;
            case FORMAT_AKI: fmt_name = "AKI"; break;
            case FORMAT_SRV: fmt_name = "SRV"; break;
            case FORMAT_HDA: fmt_name = "HDA"; break;
            case FORMAT_EFI: fmt_name = "PE32+ EFI (Embedded AETB)"; break;
            case FORMAT_PE: fmt_name = "PE32+ (Industrial Grade UEFI)"; break;
            case FORMAT_EXE: fmt_name = "EXE+ (Windows Console Executable)"; break;
            case FORMAT_BIN: fmt_name = "BIN"; break;
            case FORMAT_ROM: fmt_name = "ROM (Flash Image)"; break;
            case FORMAT_MACHO: fmt_name = "Mach-O (Bare-metal Apple Silicon)"; break;
            case FORMAT_MACOS: fmt_name = "Mach-O (macOS arm64 dynamic executable)"; break;
            case FORMAT_AECB: fmt_name = "AECB (generic blueprint)"; break;
            case FORMAT_IM4P: fmt_name = "IM4P (Image4 Payload for iBoot)"; break;
            case FORMAT_WSYS: fmt_name = "WSYS (Windows Kernel Driver)"; break;
            case FORMAT_AEB: fmt_name = "AEB (standalone loadable AETB core; D-45)"; break;
        }
        printf("[INFO] 目标格式: %s\n", fmt_name);
    }

    /* The manifest target spelling used by Library.aecf / Package.aecf. */
    import_target = manifest_target_name(target_format, aecb_doc);

    if ((target_format == FORMAT_EFI ||
         target_format == FORMAT_PE ||
         target_format == FORMAT_EXE ||
         target_format == FORMAT_WSYS ||
         target_format == FORMAT_AKI ||
         target_format == FORMAT_HDA ||
         target_format == FORMAT_SRV ||
         target_format == FORMAT_BIN ||
         target_format == FORMAT_ROM ||
         target_format == FORMAT_MACHO ||
         target_format == FORMAT_MACOS ||
         target_format == FORMAT_AECB ||
         target_format == FORMAT_IM4P) &&
        strcmp(opts->mode, "architect") != 0) {
        effective_mode = "architect";
        if (opts->verbose) {
            printf("[INFO] 系统二进制目标自动切换语义模式: sandbox -> architect\n");
        }
    }
    if ((target_format == FORMAT_EFI ||
         target_format == FORMAT_PE ||
         target_format == FORMAT_WSYS ||
         target_format == FORMAT_AKI ||
         target_format == FORMAT_HDA ||
         target_format == FORMAT_SRV ||
         target_format == FORMAT_BIN ||
         target_format == FORMAT_ROM ||
         target_format == FORMAT_MACHO ||
         target_format == FORMAT_IM4P) &&
        strcmp(opts->target_mode, "kernel") != 0) {
        effective_target_mode = "kernel";
        if (opts->verbose) {
            printf("[INFO] 系统二进制目标自动切换 target: application -> kernel\n");
        }
    }

    if (target_format == FORMAT_BIN && opts->input_count == 1) {
        int asm_direct = compile_inline_asm_to_bin(opts->input_files[0],
                                                   output_file,
                                                   opts->machine_bits,
                                                   opts->verbose);
        if (asm_direct == 1) {
            if (opts->verbose) {
                printf("✓ 编译成功\n");
                printf("  输出: %s\n", opts->output_file);
            }
            return 0;
        }
        if (asm_direct < 0) {
            fprintf(stderr, "Error: direct asm->bin pipeline failed for '%s'\n", opts->input_files[0]);
            return 1;
        }
    }

    memset(&let_emit_opts, 0, sizeof(let_emit_opts));
    let_emit_opts.target_isa = map_isa_to_contract(opts->isa, opts->machine_bits);
    let_emit_opts.machine_bits = (uint16_t)opts->machine_bits;
    let_emit_opts.endianness = LET_ENDIAN_LITTLE;
    let_emit_opts.abi_kind = opts->freestanding ? LET_ABI_FREESTANDING : LET_ABI_SYSV;
    let_emit_opts.code_model = LET_CODE_MODEL_FLAT;
    let_emit_opts.reloc_width = default_reloc_width_for_bits(opts->machine_bits);
    let_emit_opts.entry_encoding = LET_ENTRY_ENCODING_OFFSET;
    let_emit_opts.bin_flags = LET_BIN_FLAG_EXPORTABLE | LET_BIN_FLAG_RELOC_COMPLETE_REQUIRED;
    if (opts->bin_flat) {
        let_emit_opts.bin_flags |= LET_BIN_FLAG_FLAT_DEFAULT;
    }
    let_emit_opts.reloc_encoding_version = 1u;
    let_emit_opts.instruction_profile = 1u;
    let_emit_opts.syscall_profile = opts->freestanding ? 1u : 2u;
    let_emit_opts.sandbox_patch_required = (strcmp(effective_mode, "architect") == 0) ? 0u : 1u;

    /* LET weaving path: .let -> AKI/HDA/SRV/AETB via assembly weaver */
    memset(&let_weave_opts, 0, sizeof(let_weave_opts));
    let_weave_opts.bin_flat = opts->bin_flat;
    let_weave_opts.bin_with_map = opts->bin_with_map;
    let_weave_opts.has_bin_entry_offset = opts->has_bin_entry_offset;
    let_weave_opts.bin_entry_offset = (unsigned long long)opts->bin_entry_offset;
    let_weave_opts.rom_size_bytes = (unsigned long long)opts->rom_size_bytes;
    let_weave_opts.rom_fill_byte = opts->rom_fill_byte;

    if (opts->input_count == 1 &&
        strstr(opts->input_files[0], ".let") != NULL &&
        target_format != FORMAT_LET &&
        target_format != FORMAT_EFI) {
        int weave_target = 0;
        switch (target_format) {
            case FORMAT_AKI: weave_target = LET_WEAVE_TARGET_AKI; break;
            case FORMAT_SRV: weave_target = LET_WEAVE_TARGET_SRV; break;
            case FORMAT_HDA: weave_target = LET_WEAVE_TARGET_HDA; break;
            case FORMAT_AETB: weave_target = LET_WEAVE_TARGET_AETB; break;
            case FORMAT_BIN: weave_target = LET_WEAVE_TARGET_BIN; break;
            case FORMAT_ROM: weave_target = LET_WEAVE_TARGET_ROM; break;
            default: weave_target = 0; break;
        }
        if (weave_target == 0) {
            fprintf(stderr, "Error: Unsupported weave target for LET input\n");
            return 1;
        }
        if (opts->verbose) {
            printf("[INFO] LET weaving: %s -> %s\n", opts->input_files[0], opts->output_file);
        }
        if (let_weave_to_target(opts->input_files[0], opts->output_file, weave_target, opts->verbose, &let_weave_opts) != 0) {
            fprintf(stderr, "Error: LET weaving failed\n");
            return 1;
        }
        if (opts->verbose) {
            printf("✓ 编译成功\n");
            printf("  输出: %s\n", opts->output_file);
        }
        return 0;
    }
    
    /* 创建临时内存文件用于生成代码 */
    FILE *temp_output = tmpfile();
    if (!temp_output) {
        fprintf(stderr, "Error: Failed to create temporary file\n");
        return 1;
    }
    
    CodeGenerator *gen = codegen_create(temp_output);
    if (!gen) {
        fprintf(stderr, "Error: Failed to create code generator\n");
        fclose(temp_output);
        return 1;
    }
    
    /* 设置编译目标格式（用于print()机器码生成）*/
    if (have_abi_profile) {
        codegen_set_abi_profile(gen, &abi_profile);
    }
    gen->target_format = target_format;
    gen->use_uefi = (target_format == FORMAT_EFI || target_format == FORMAT_PE);
    gen->use_syscall = (target_format == FORMAT_AETB || target_format == FORMAT_AEB ||
                        target_format == FORMAT_AKI || 
                        target_format == FORMAT_SRV || target_format == FORMAT_HDA ||
                        target_format == FORMAT_ROM);
    if (target_format == FORMAT_MACOS || target_format == FORMAT_AECB) {
        gen->use_syscall = 0;
        gen->use_uefi = 0;
    }
    if (opts->entry_point && opts->entry_point[0] != '\0' && strcmp(opts->entry_point, "main") != 0) {
        gen->entry_point_name = opts->entry_point;
    }

    if (codegen_set_target(gen, opts->isa, opts->machine_bits) != 0) {
        fprintf(stderr, "Error: unsupported Stage1 target combination: isa=%s bits=%d\n", opts->isa, opts->machine_bits);
        codegen_destroy(gen);
        fclose(temp_output);
        return 1;
    }
    
    ASTNode *merged_ast = NULL;
    SemanticResult semantic_agg;
    int frontend_failed = 0;
    semantic_result_init(&semantic_agg);

    /* ============================================================================
     * E-0.3 -- implicit ABI prelude.
     *
     * `core/abi/AethelABI.ae` (generated from eightcc/eightcc.tsv +
     * eightcc/icc_status.tsv) is the ONE definition point of the ICC status words,
     * the 200 EightCC immediates, the slice-control-word bits, the ICC slot shape
     * and the Sys/Info / Sys/MemT receive layouts.  It is embedded in the compiler
     * binary (`g_abi_prelude_source`) and parsed as the first input of every
     * compilation, so the names are automatically visible to any `.ae` -- with no
     * import, no copy/paste, and no way for the copies to drift apart.
     *
     * Its declarations are marked `is_abi_prelude` so they register as compile-time
     * constants without consuming ConstantTruth storage; see the emission loop in
     * aec_codegen.c.  The reserved-name guard in semantic_checker.c refuses a user
     * redeclaration of any ABI name, so a hand-copied constant is a compile error
     * rather than a silent second definition.
     * ============================================================================ */
    if (!opts->no_abi_prelude) {
        int explicit_prelude = 0;
        for (int k = 0; k < opts->input_count; k++) {
            const char *p = opts->input_files[k];
            const char *base = p ? strrchr(p, '/') : NULL;
            base = base ? base + 1 : p;
            if (base && strcmp(base, "AethelABI.ae") == 0) {
                explicit_prelude = 1;   /* user already names the prelude: no double parse */
                break;
            }
        }
        if (!explicit_prelude) {
            Lexer *pl_lexer = lexer_create(g_abi_prelude_source);
            Token *pl_tokens = lexer_tokenize(pl_lexer);
            const char *pl_lex_err = lexer_get_error(pl_lexer);
            Parser *pl_parser = parser_create(pl_tokens, opts->debug);
            ASTNode *pl_ast = parser_parse_program(pl_parser);
            const char *pl_parse_err = parser_get_error(pl_parser);
            if ((pl_lex_err && pl_lex_err[0] != '\0') ||
                (pl_parse_err && pl_parse_err[0] != '\0') ||
                parser_get_error_count(pl_parser) > 0 || parser_is_panic(pl_parser) ||
                !pl_ast) {
                fprintf(stderr,
                        "[FATAL] ABI prelude failed to parse (this is a compiler build defect, "
                        "not a source error): lexer='%s' parser='%s'\n",
                        (pl_lex_err && pl_lex_err[0]) ? pl_lex_err : "-",
                        (pl_parse_err && pl_parse_err[0]) ? pl_parse_err : "-");
                parser_destroy(pl_parser);
                lexer_destroy(pl_lexer);
                codegen_destroy(gen);
                fclose(temp_output);
                return 1;
            }
            for (int d = 0; d < pl_ast->data.program.decl_count; d++) {
                ASTNode *decl = pl_ast->data.program.declarations[d];
                if (decl && decl->type == AST_VAR_DECL) {
                    decl->data.var_decl.is_abi_prelude = 1;
                }
            }
            merged_ast = pl_ast;
            parser_destroy(pl_parser);
            lexer_destroy(pl_lexer);
            if (opts->verbose) {
                printf("[INFO] ABI prelude 已隐式链接: core/abi/AethelABI.ae (%d declarations)\n",
                       pl_ast->data.program.decl_count);
            }
        }
    }
    
    /* 处理所有输入文件（含递归导入解析） */
    for (int file_idx = 0; file_idx < opts->input_count; file_idx++) {
        if (opts->verbose) {
            printf("[INFO] Processing file %d/%d: %s\n", file_idx + 1, opts->input_count, opts->input_files[file_idx]);
        }
        
        /* 新增：验证禁止 C 导出（仅内核模式） */
        if (validate_no_foreign_c(opts->input_files[file_idx], effective_target_mode) != 0) {
            codegen_destroy(gen);
            return 1;
        }
        
        char *source = read_file(opts->input_files[file_idx]);
        if (!source) {
            codegen_destroy(gen);
            return 1;
        }

        if (target_format == FORMAT_ROM) {
            char **rom_asm_lines = NULL;
            size_t rom_asm_count = 0;
            if (extract_asm_strings_from_source(source, &rom_asm_lines, &rom_asm_count) != 0) {
                free(source);
                codegen_destroy(gen);
                return 1;
            }
            if (rom_asm_count > 0) {
                fprintf(stderr, "Error: ROM build forbids asm blocks; use hardware/primal layer instead (%s)\n",
                        opts->input_files[file_idx]);
                free_asm_lines(rom_asm_lines, rom_asm_count);
                free(source);
                codegen_destroy(gen);
                return 1;
            }
            free_asm_lines(rom_asm_lines, rom_asm_count);
        }
        
        /* [任务实现-03] 预处理阶段：检查禁忌头文件 */
        if (preprocessor_scan_for_forbidden_includes(source) > 0) {
            fprintf(stderr, "编译已被罢工，退出码: %d\n", COMPILER_STRIKE_CODE);
            free(source);
            codegen_destroy(gen);
            return COMPILER_STRIKE_CODE;
        }
        
        // 1. 词法分析
        Lexer *lexer = lexer_create(source);
        Token *tokens = lexer_tokenize(lexer);
        const char *lex_err = lexer_get_error(lexer);
        if (lex_err && lex_err[0] != '\0') {
            fprintf(stderr, "[FATAL] Lexer error in file '%s': %s\n",
                    opts->input_files[file_idx], lex_err);
            frontend_failed = 1;
        }
        
        // 2. 语法分析
        Parser *parser = parser_create(tokens, opts->debug);

        ASTNode *file_ast = parser_parse_program(parser);

        const char *parse_err = parser_get_error(parser);
        int parse_err_count = parser_get_error_count(parser);
        int parse_panic = parser_is_panic(parser);
        if ((parse_err && parse_err[0] != '\0') || parse_err_count > 0 || parse_panic) {
            fprintf(stderr,
                    "[FATAL] Parser failed in file '%s' (errors=%d, panic=%d): %s\n",
                    opts->input_files[file_idx],
                    parse_err_count,
                    parse_panic,
                    (parse_err && parse_err[0] != '\0') ? parse_err : "(no parser message)");
            frontend_failed = 1;
        }

        if (!frontend_failed && file_ast) {
            char sem_error[512] = {0};
            SemanticResult file_sem;
            int sem_ret;
            sem_ret = semantic_analyze_program(file_ast,
                                               opts->input_files[file_idx],
                                               effective_mode,
                                               &file_sem,
                                               sem_error,
                                               sizeof(sem_error));
            if (sem_ret != 0) {
                fprintf(stderr,
                        "[FATAL] Semantic check failed in '%s': %s\n",
                        opts->input_files[file_idx],
                        sem_error[0] ? sem_error : "semantic violation");
                frontend_failed = 1;
            } else if (merge_semantic_result(&semantic_agg, &file_sem) != 0) {
                fprintf(stderr,
                        "[FATAL] Failed to merge semantic result for '%s'\n",
                        opts->input_files[file_idx]);
                frontend_failed = 1;
            }
        }
        
        /* 合并AST：将文件的声明添加到合并AST中 */
        if (file_ast) {
            if (merged_ast == NULL) {
                merged_ast = file_ast;
            } else if (merge_program_ast(merged_ast, file_ast) != 0) {
                fprintf(stderr,
                        "[FATAL] Failed to merge AST for '%s'\n",
                        opts->input_files[file_idx]);
                frontend_failed = 1;
            }
        }
        
        parser_destroy(parser);
        lexer_destroy(lexer);
        free(source);

        /* Recursive imports are part of the compilation unit.  The worklist is
         * `opts->input_files` itself: a resolved module is appended once, so a
         * cycle is simply an already-listed file (no hang, no duplicate AST). */
        ImportList imports = {0};
        import_list_collect(file_ast, opts->input_files[file_idx], &imports);
        for (size_t ii = 0; ii < imports.count; ii++) {
            char resolved[4096];
            char canonical[4096];
            int already_listed = 0;

            if (imports.items[ii].is_use) {
                if (resolve_use_name(opts, gen, imports.items[ii].module,
                                     imports.items[ii].from_file) != 0) {
                    fprintf(stderr, "[FATAL] use failed in '%s': %s\n",
                            imports.items[ii].from_file, imports.items[ii].module);
                    frontend_failed = 1;
                    break;
                }
                continue;
            }
            if (resolve_import_path(opts->project_config, imports.items[ii].module,
                                    import_target, resolved, sizeof(resolved)) != 0) {
                fprintf(stderr, "[FATAL] import failed in '%s': %s\n",
                        imports.items[ii].from_file, imports.items[ii].module);
                frontend_failed = 1;
                break;
            }
            canonical_file_path(resolved, canonical, sizeof(canonical));
            for (int k = 0; k < opts->input_count; k++) {
                char other[4096];
                canonical_file_path(opts->input_files[k], other, sizeof(other));
                if (strcmp(other, canonical) == 0) {
                    already_listed = 1;
                    break;
                }
            }
            if (!already_listed) {
                if (opts->input_count >= MAX_INPUT_FILES) {
                    fprintf(stderr, "Error: Too many input files after imports (max %d)\n",
                            MAX_INPUT_FILES);
                    frontend_failed = 1;
                    break;
                }
                opts->input_files[opts->input_count++] = strdup(resolved);
                if (opts->verbose) {
                    fprintf(stderr, "[IMPORT] %s -> %s\n",
                            imports.items[ii].module, resolved);
                }
            }
        }

        if (frontend_failed) {
            break;
        }
    }

    if (codegen_has_static_libraries(gen) &&
        target_format != FORMAT_MACOS && target_format != FORMAT_EXE &&
        target_format != FORMAT_WSYS && target_format != FORMAT_AECB) {
        fprintf(stderr,
                "Error: static library contracts require --format macos, exe, sys "
                "or --aecb (this target has no ActFlow blob anchor).\n");
        codegen_destroy(gen);
        fclose(temp_output);
        return 1;
    }

    if (opts->use_count > 0 && target_format != FORMAT_AECB) {
        fprintf(stderr,
                "Error: legacy raw `use \"artifact\"` requires --aecb; declare the "
                "library in config.aecf [AECB] for --format macos / --format exe.\n");
        codegen_destroy(gen);
        fclose(temp_output);
        return 1;
    }

    if (frontend_failed) {
        fprintf(stderr, "[FATAL] Frontend compilation failed. Output file '%s' will NOT be generated.\n",
                output_file);
        codegen_destroy(gen);
        fclose(temp_output);
        return 1;
    }
    
    /* 使用合并的AST进行代码生成 */
    int result = 0;
    if (!merged_ast) {
        fprintf(stderr, "[FATAL] No valid AST generated from input sources. Aborting.\n");
        codegen_destroy(gen);
        fclose(temp_output);
        return 1;
    }
    result = codegen_generate(gen, merged_ast);
    
    if (result != 0) {
        const char *cg_error = codegen_get_error(gen);
        if (cg_error && cg_error[0] != '\0') {
            fprintf(stderr, "[FATAL] Code generation failed: %s\n", cg_error);
        } else {
            fprintf(stderr, "[FATAL] Code generation failed with error code %d\n", result);
        }
        codegen_destroy(gen);
        fclose(temp_output);
        return result;
    }

    /* 提取 BSS PulseMemory 大小，防止后续 gen 销毁后丢失 */
    uint64_t pulse_mem_sz = gen->pulse_memory_size;
    /* E-0.4: capture the entry fact before the generator is destroyed. */
    int codegen_has_entry = gen->has_explicit_entry;

    /* Hosted weavers (macOS now, aecb later) still need the codegen record
     * (external calls + zone fixups) after ActFlow is extracted.  Keep the
     * generator alive until the format emitter has run. */
    if (target_format != FORMAT_MACOS && target_format != FORMAT_AECB &&
        target_format != FORMAT_EXE && target_format != FORMAT_WSYS) {
        codegen_destroy(gen);
        gen = NULL;
    }
    
    /* 从临时文件读取编译的二进制数据 */
    fseek(temp_output, 0, SEEK_END);
    size_t binary_size = ftell(temp_output);
    fseek(temp_output, 0, SEEK_SET);
    
    uint8_t *binary_data = malloc(binary_size);
    if (!binary_data) {
        fprintf(stderr, "Error: Out of memory\n");
        fclose(temp_output);
        return 1;
    }
    
    if (fread(binary_data, 1, binary_size, temp_output) != binary_size) {
        fprintf(stderr, "Error: Failed to read compiled binary\n");
        free(binary_data);
        fclose(temp_output);
        return 1;
    }
    
    fclose(temp_output);
    
    /* 根据目标格式直接生成最终文件 */
    int format_result = 0;
    
    /* 从完整二进制数据中提取三个Zone */
    const uint8_t *code = NULL, *mirror_data = NULL, *constant_data = NULL;
    size_t code_size = 0, mirror_size = 0, constant_size = 0;
    uint32_t entry_offset = 0;  /* PE格式所需的EFI入口点偏移 */
    uint64_t rom_entry_offset = 0;
    
    if (extract_zones_from_binary(binary_data, binary_size,
                                 &code, &code_size,
                                 &mirror_data, &mirror_size,
                                 &constant_data, &constant_size) != 0) {
        fprintf(stderr, "Error: Failed to extract zones from binary data\n");
        free(binary_data);
        return 1;
    }

    /* Static-library contracts append their blobs to ActFlow and patch the
     * recorded static calls before any container sees the code. */
    uint8_t *blended_code = NULL;
    size_t blended_code_size = 0;
    if (gen) {
        char blend_err[512];
        if (codegen_blend_static_blobs(gen, code, code_size,
                                       &blended_code, &blended_code_size,
                                       blend_err, sizeof(blend_err)) != 0) {
            fprintf(stderr, "Error: static library link failed: %s\n",
                    blend_err[0] ? blend_err : "<unknown>");
            free(binary_data);
            return 1;
        }
        if (blended_code) {
            code = blended_code;
            code_size = blended_code_size;
        }
    }
    
    /* 对于PE格式，计算entry_point_offset */
    if (target_format == FORMAT_PE || target_format == FORMAT_EXE || target_format == FORMAT_WSYS) {
        if (binary_size >= sizeof(AethelBinaryHeader)) {
            const AethelBinaryHeader *hdr = (const AethelBinaryHeader *)binary_data;
            if (opts->has_bin_entry_offset) {
                entry_offset = (uint32_t)opts->bin_entry_offset;
            } else {
                entry_offset = (uint32_t)hdr->genesis_point;
            }
        }
    }

    if (target_format == FORMAT_ROM) {
        rom_entry_offset = 0;
        if (binary_size >= sizeof(AethelBinaryHeader)) {
            const AethelBinaryHeader *hdr = (const AethelBinaryHeader *)binary_data;
            rom_entry_offset = hdr->genesis_point;
        }
    }

    /* The "genesis" of a container is the offset of its real entry point inside
     * ActFlow.  It is computed ONCE here, from the code generator's
     * `genesis_point`, and handed to every container format that publishes an
     * entry offset:
     *     .srv -> srv/genesis (design 0x30)
     *     .hda -> contract/pt (design 0x30)  <- same chain, no second mechanism
     * A format that needs it and cannot get it fails the build; it never writes 0
     * as a placeholder (E-0.4 for `.srv`, and the `.hda` contract/pt defect). */
    uint64_t emit_genesis = 0;
    int emit_has_genesis = 0;
    {
        if (binary_size >= sizeof(AethelBinaryHeader)) {
            const AethelBinaryHeader *hdr = (const AethelBinaryHeader *)binary_data;
            emit_genesis = hdr->genesis_point;
            /* "有入口"是一个事实（@entry/--entry 存在），不是"偏移非 0"：
             * 入口函数就是行为流第一段时偏移合法地为 0。 */
            emit_has_genesis = codegen_has_entry;
        }
    }
    /* E-0.4: `.srv` 的 srv/genesis（设计偏移 0x30）必须来自真实的 @entry 偏移；
     * 取不到就由 srv_generate_image_ex() 显式报错，绝不写 0 占位。 */
    uint64_t srv_genesis = emit_genesis;
    int srv_has_genesis = emit_has_genesis;
    
    if (target_format == FORMAT_AKI) {
        if (opts->verbose) {
            printf("[INFO] 使用模块化后端生成 AKI 内核镜像: %s\n", output_file);
        }
        format_result = aki_generate_image(output_file, code, code_size,
                                          mirror_data, mirror_size,
                                          constant_data, constant_size, 0xFFFFF1B779CD1910ULL,
                                          pulse_mem_sz);
    }
    else if (target_format == FORMAT_LET) {
        if (opts->verbose) {
            printf("[INFO] 生成 LET 逻辑胚胎: %s\n", output_file);
        }
        format_result = let_generate_image(output_file,
                                          code, code_size,
                                          mirror_data, mirror_size,
                                          constant_data, constant_size,
                                          &semantic_agg,
                                          &let_emit_opts);
    }
    else if (target_format == FORMAT_BIN) {
        char let_tmp[512];
        int let_fd;
        if (opts->verbose) {
            printf("[INFO] 生成 BIN: AE -> LET -> BIN\n");
        }
        let_fd = create_temp_file_path(let_tmp, sizeof(let_tmp), "alet");
        if (let_fd < 0) {
            fprintf(stderr, "Error: failed to create temporary LET file\n");
            free(binary_data);
            return 1;
        }
        close(let_fd);

        format_result = let_generate_image(let_tmp,
                                          code, code_size,
                                          mirror_data, mirror_size,
                                          constant_data, constant_size,
                                          &semantic_agg,
                                          &let_emit_opts);
        if (format_result == 0) {
            format_result = let_weave_to_target(let_tmp,
                                                output_file,
                                                LET_WEAVE_TARGET_BIN,
                                                opts->verbose,
                                                &let_weave_opts);
        }
        unlink(let_tmp);
    }
    else if (target_format == FORMAT_ROM) {
        if (opts->verbose) {
            printf("[INFO] 生成 ROM 固件镜像: %s (size=%llu bytes)\n",
                   output_file,
                   (unsigned long long)opts->rom_size_bytes);
        }
        format_result = rom_generate_image(output_file,
                                           code, code_size,
                                           mirror_data, mirror_size,
                                           constant_data, constant_size,
                                           rom_entry_offset,
                                           (uint16_t)opts->machine_bits,
                                           (uint16_t)map_isa_to_contract(opts->isa, opts->machine_bits),
                                           NULL,
                                           opts->rom_size_bytes,
                                           opts->rom_fill_byte);
    }
    else if (target_format == FORMAT_SRV) {
        SrvEmitOptions srv_opts;
        if (opts->verbose) {
            printf("[INFO] 使用模块化后端生成 SRV 系统服务: %s\n", output_file);
        }
        /* E-0.4：每一个字段都从真实输入取值；取不到的字段由生成器显式报错。
         *  - sphere/id   <- --srv-domain / --srv-function（必填）
         *  - sip/policy  <- --srv-sip-policy（缺省 0 = fail-closed）
         *  - privilege   <- --srv-privilege（缺省 0）
         *  - mode        <- --srv-mode（缺省 2 = 共有）
         *  - genesis     <- @entry 偏移（无 @entry 即报错）
         *  - act/mirror/schema 三段的偏移/大小 <- 实际写入布局
         */
        srv_opts.domain = opts->srv_domain;
        srv_opts.function = opts->srv_function;
        srv_opts.sip_policy = opts->srv_sip_policy;
        srv_opts.privilege_level = (uint32_t)opts->srv_privilege_level;
        srv_opts.mode_behavior = (uint8_t)opts->srv_mode_behavior;
        srv_opts.pulse_memory_size = pulse_mem_sz;  /* D-79：零尾段（BSS）字节数 */
        srv_opts.genesis = srv_genesis;
        srv_opts.has_genesis = srv_has_genesis;
        srv_opts.machine_type = (opts->isa && strcmp(opts->isa, "aarch64") == 0)
                                ? (uint32_t)SRV_MACHINE_TYPE_ARM64
                                : (uint32_t)SRV_MACHINE_TYPE_X86_64;
        format_result = srv_generate_image_ex(output_file, code, code_size,
                                             mirror_data, mirror_size,
                                             constant_data, constant_size,
                                             &srv_opts);
    }
    else if (target_format == FORMAT_HDA) {
        HdaEmitOptions hda_opts;
        if (opts->verbose) {
            printf("[INFO] 使用模块化后端生成 HDA 硬件驱动: %s\n", output_file);
        }
        /* 与 `.srv` 同一个 genesis：`contract/pt`(0x30) = 真实 @entry 偏移。
         * 取不到 → hda_generate_image_ex() 显式报错，不写 0 占位。
         * 其余字段本轮没有 CLI 输入，由调用方**显式**给出冻结值（不是"没人写"）。 */
        memset(&hda_opts, 0, sizeof(hda_opts));
        hda_opts.contract_entry = emit_genesis;
        hda_opts.has_contract_entry = emit_has_genesis;
        hda_opts.device_type_id = 0;    /* hw/blueprint[0]：无输入（EMIT-PLACEHOLDERS 登记） */
        hda_opts.hw_fingerprint = 0;    /* hw/blueprint[1]：无输入（同上） */
        hda_opts.sip_requirement = 0;   /* sip/requirement：0 = 最低要求，显式 */
        hda_opts.mode_support = 0x03;   /* mode/support：沙盒 + 架构师（设计允许的最大集合） */
        hda_opts.pulse_memory_size = pulse_mem_sz;  /* D-79：零尾段（BSS）字节数 */
        format_result = hda_generate_image_ex(output_file, code, code_size,
                                             mirror_data, mirror_size,
                                             constant_data, constant_size,
                                             &hda_opts);
    }
    else if (target_format == FORMAT_EFI) {
        if (opts->verbose) {
            printf("[INFO] 使用模块化后端生成 PE32+ EFI UEFI 加载器: %s\n", output_file);
        }
        
        /* PE32+ 必须包含完整的AETB逻辑结构，就像AKI一样 
           传入binary_data（完整AETB）而不是单个zone */
        format_result = pe32plus_generate_efi(output_file, binary_data, binary_size);
    }
    else if (target_format == FORMAT_PE) {
        if (opts->verbose) {
            printf("[INFO] 使用工业级后端生成 PE32+ UEFI 应用: %s\n", output_file);
        }
        
        /* 工业级PE生成器从三个独立的Zone生成标准UEFI应用
         * 不包含AETB结构，而是使用标准的.text/.data/.rodata sections
         */
        
        PE_Industrial_Input pe_input = {
            .output_filename = output_file,
            .code_section = code,
            .code_size = code_size,
            .data_section = mirror_data,
            .data_size = mirror_size,
            .rodata_section = constant_data,
            .rodata_size = constant_size,
            .entry_point_offset = entry_offset,
            .image_base = PE_IND_IMAGE_BASE,
            .stack_reserve = 0x10000,
            .stack_commit = 0x1000,
            .heap_reserve = 0x100000,
            .heap_commit = 0x1000
        };
        
        if (opts->verbose) {
            printf("[INFO] Entry point offset: 0x%x (code size: 0x%zx)\n", entry_offset, code_size);
        }
        
        format_result = pe_industrial_generate_efi(&pe_input);
    }
    else if (target_format == FORMAT_EXE) {
        uint8_t *probe_image = NULL;
        uint32_t probe_image_size = 0U;
        EXE_Section_Data *text_section;
        uint16_t exe_subsystem;
        size_t import_index;
        if (opts->verbose) {
            printf("[INFO] 使用 EXE Binary Weaver 生成 Windows 控制台应用: %s\n", output_file);
        }
        
        /* Windows PE32+ Console Executable (独立完整实现)
         * 从三个独立的Zone生成标准Windows EXE格式
         */
        
        EXE_Binary_Weaver_Context weaver_ctx;
        exe_subsystem = (opts->force_gui ||
                         exe_code_uses_gui_imports(code, code_size) ||
                         exe_imports_use_gui(gen)) ?
                        EXE_WIN64_SUBSYSTEM_WINDOWS_GUI :
                        EXE_WIN64_SUBSYSTEM_WINDOWS_CUI;
        if (EXE_Weaver_Initialize(&weaver_ctx, 
                                 EXE_WIN64_IMAGE_BASE_DEFAULT,
                                 exe_subsystem) != 0) {
            fprintf(stderr, "Error: Failed to initialize EXE weaver context\n");
            free(binary_data);
            return 1;
        }

        {
            size_t pin = 0;
            const CodegenPeImportCall *pe_calls = codegen_pe_import_calls(gen, &pin);
            for (size_t pi = 0; pi < pin; pi++) {
                char dll[256];
                exe_import_dll_name(pe_calls[pi].dll, dll, sizeof(dll));
                if (EXE_Weaver_AddImport(&weaver_ctx, dll,
                                         pe_calls[pi].symbol, NULL) != 0) {
                    fprintf(stderr, "Error: Failed to register PE import '%s!%s'\n",
                            dll, pe_calls[pi].symbol);
                    EXE_Weaver_Cleanup(&weaver_ctx);
                    free(binary_data);
                    return 1;
                }
            }
        }
        for (import_index = 0;
             import_index < sizeof(g_exe_import_patch_specs) / sizeof(g_exe_import_patch_specs[0]);
             ++import_index) {
            if (!exe_code_contains_marker(code, code_size, g_exe_import_patch_specs[import_index].marker)) {
                continue;
            }
            if (EXE_Weaver_AddImport(&weaver_ctx,
                                     g_exe_import_patch_specs[import_index].dll_name,
                                     g_exe_import_patch_specs[import_index].function_name,
                                     NULL) != 0) {
                fprintf(stderr, "Error: Failed to register required import '%s!%s' for EXE image\n",
                        g_exe_import_patch_specs[import_index].dll_name,
                        g_exe_import_patch_specs[import_index].function_name);
                EXE_Weaver_Cleanup(&weaver_ctx);
                free(binary_data);
                return 1;
            }
        }
        
        /* Add code section (.text|actflow) */
        if (EXE_Weaver_AddSection(&weaver_ctx,
                                 ".text",
                                 code,
                                 code_size,
                                 EXE_WIN64_SECT_TEXT,
                                 EXE_WIN64_SECTION_ALIGNMENT) != 0) {
            fprintf(stderr, "Error: Failed to add .text section\n");
            free(binary_data);
            return 1;
        }
        
        /* Add data section (.data|state) */
        if (mirror_data && mirror_size > 0) {
            if (EXE_Weaver_AddSection(&weaver_ctx,
                                     ".data",
                                     mirror_data,
                                     mirror_size,
                                     EXE_WIN64_SECT_DATA,
                                     EXE_WIN64_SECTION_ALIGNMENT) != 0) {
                fprintf(stderr, "Error: Failed to add .data section\n");
                free(binary_data);
                return 1;
            }
        }
        
        /* ConstantTruth + the zero tail (PulseMemory).
         *
         * Uninitialised mutable globals live in the zero tail, whose base the
         * code generator computes as the 4KB-aligned end of ConstantTruth plus
         * a 4KB-aligned ConstantTruth section start.  The section used to be
         * emitted at exactly constant_size, so that region was outside every
         * mapped section: `var X: UInt64` read whatever the loader left there
         * (garbage) and writes could fault.  Emit ConstantTruth padded to the
         * 4KB boundary followed by the zero tail, so every zero-tail address
         * is inside .rdata, file-backed with zeros, and writable (DATA|READ). */
        {
            uint64_t truth_area = ((uint64_t)constant_size + 0xFFFULL) & ~0xFFFULL;
            uint64_t rdata_ext = truth_area + (uint64_t)pulse_mem_sz;
            if (rdata_ext > 0) {
                uint8_t *rdata = (uint8_t *)calloc(1, (size_t)rdata_ext);
                if (!rdata) {
                    fprintf(stderr, "Error: out of memory building .rdata\n");
                    free(binary_data);
                    return 1;
                }
                if (constant_data && constant_size > 0) {
                    memcpy(rdata, constant_data, constant_size);
                }
                if (EXE_Weaver_AddSection(&weaver_ctx,
                                         ".rdata",
                                         rdata,
                                         (uint32_t)rdata_ext,
                                         EXE_WIN64_SECT_DATA, /* DATA权限，允许全局变量读写 */
                                         EXE_WIN64_SECTION_ALIGNMENT) != 0) {
                    fprintf(stderr, "Error: Failed to add .rdata section\n");
                    free(rdata);
                    free(binary_data);
                    return 1;
                }
                free(rdata);
            }
        }
        
        /* Set entry point (from genesis_point in binary header) */
        EXE_Weaver_SetEntryPoint(&weaver_ctx, entry_offset);
        
        /* Set DLL characteristics */
        EXE_Weaver_SetDllCharacteristics(&weaver_ctx,
                                        EXE_WIN64_DLLCHAR_AETHELIUM_DEFAULT);

        if (EXE_Weaver_Finalize(&weaver_ctx, &probe_image, &probe_image_size) != 0) {
            fprintf(stderr, "Error: Failed to finalize EXE layout for portal bootstrap patching\n");
            EXE_Weaver_Cleanup(&weaver_ctx);
            free(binary_data);
            return 1;
        }
        free(probe_image);

        text_section = find_exe_section(&weaver_ctx, ".text");
        if (!text_section ||
           patch_exe_portal_iat_displacements(text_section->raw_data,
                                              text_section->raw_size,
                                              text_section->virtual_address,
                                              &weaver_ctx) != 0) {
            fprintf(stderr, "Error: Failed to patch EXE portal bootstrap imports into .text\n");
            EXE_Weaver_Cleanup(&weaver_ctx);
            free(binary_data);
            return 1;
        }
        {
            size_t pin = 0;
            const CodegenPeImportCall *pe_calls = codegen_pe_import_calls(gen, &pin);
            for (size_t pi = 0; pi < pin; pi++) {
                char dll[256];
                uint32_t iat = 0;
                size_t call_off = pe_calls[pi].code_offset;
                int32_t disp;
                exe_import_dll_name(pe_calls[pi].dll, dll, sizeof(dll));
                if (EXE_Weaver_GetImportIatRva(&weaver_ctx, dll,
                                               pe_calls[pi].symbol, &iat) != 0) {
                    fprintf(stderr, "Error: PE import '%s!%s' has no IAT slot\n",
                            dll, pe_calls[pi].symbol);
                    EXE_Weaver_Cleanup(&weaver_ctx);
                    free(binary_data);
                    return 1;
                }
                if (call_off + 6 > text_section->raw_size) {
                    fprintf(stderr, "Error: PE import call site is outside .text\n");
                    EXE_Weaver_Cleanup(&weaver_ctx);
                    free(binary_data);
                    return 1;
                }
                disp = (int32_t)(iat - (text_section->virtual_address + (uint32_t)call_off + 6u));
                write_u32le_at(text_section->raw_data, text_section->raw_size,
                               call_off + 2, (uint32_t)disp);
            }
        }

        /* Write to file */
        if (EXE_Weaver_WriteToFile(&weaver_ctx, output_file) != 0) {
            fprintf(stderr,
                    "Error: cannot write EXE file '%s'. The file may be running "
                    "or read-only; close the program and retry, or choose a "
                    "different /o: path.\n",
                    output_file ? output_file : "(null)");
            EXE_Weaver_Cleanup(&weaver_ctx);
            free(binary_data);
            return 1;
        }
        
        EXE_Weaver_Cleanup(&weaver_ctx);
        format_result = 0;
        
        if (opts->verbose) {
            printf("[INFO] EXE 二进制文件生成成功\n");
        }
    }
    else if (target_format == FORMAT_WSYS) {
        if (opts->verbose) {
            printf("[INFO] 使用工业级后端生成 Windows 内核驱动: %s\n", output_file);
        }
        WSYS_Input wsys_input = {
            .output_filename = output_file,
            .code_section = code,
            .code_size = code_size,
            .data_section = mirror_data,
            .data_size = mirror_size,
            .rodata_section = constant_data,
            .rodata_size = constant_size,
            .entry_point_offset = entry_offset,
            .machine_type = (opts->machine_bits == 64 && strcmp(opts->isa, "aarch64") == 0) ? WSYS_MACHINE_ARM64 : WSYS_MACHINE_AMD64
        };
        format_result = wsys_generate_image(&wsys_input);
    }
    else if (target_format == FORMAT_MACHO) {
        if (opts->verbose) {
            printf("[INFO] 生成裸机 Mach-O 固件镜像（Apple Silicon）: %s\n", output_file);
            printf("[INFO] Physical load address: 0x%llx\n", (unsigned long long)opts->macho_phys_base);
        }
        
        /* 完整性检查：ActFlow 必须存在 */
        if (!code || code_size == 0) {
            fprintf(stderr, "Error: ActFlow (code) zone is required for Mach-O generation\n");
            free(binary_data);
            return 1;
        }
        
        format_result = macho_generate_image(output_file,
                                            code, code_size,
                                            mirror_data, mirror_size,
                                            constant_data, constant_size,
                                            opts->macho_phys_base);
        
        if (format_result == 0 && opts->verbose) {
            printf("[INFO] Mach-O firmware image generated successfully\n");
        }
    }
    else if (target_format == FORMAT_MACOS) {
        char macho_err[512];
        if (opts->verbose) {
            printf("[INFO] 生成 macOS arm64 动态可执行文件: %s\n", output_file);
        }
        if (!have_abi_profile) {
            fprintf(stderr, "Error: macOS target requires an [ABI] profile\n");
            free(binary_data);
            return 1;
        }
        macho_err[0] = '\0';
        format_result = macho_exec_emit(gen,
                                        code, code_size,
                                        mirror_data, mirror_size,
                                        constant_data, constant_size,
                                        pulse_mem_sz,
                                        output_file,
                                        opts->verbose,
                                        macho_err, sizeof(macho_err));
        codegen_destroy(gen);
        gen = NULL;
        if (format_result != 0) {
            fprintf(stderr, "Error: macOS Mach-O emission failed: %s\n",
                    macho_err[0] ? macho_err : "<unknown>");
        }
    }
    else if (target_format == FORMAT_AECB) {
        char aecb_err[512];
        const char *out = NULL;
        if (opts->verbose) {
            printf("[INFO] AECB weave: %s\n", opts->aecb_file);
        }
        aecb_err[0] = '\0';
        out = (opts->output_file && strcmp(opts->output_file, "a.out") != 0)
                  ? opts->output_file : NULL;
        for (size_t ui = 0; ui < (size_t)opts->use_count && use_n < 64; ui++) {
            FILE *uf = fopen(opts->use_files[ui], "rb");
            long usz;
            const char *base;
            char stem[128];
            size_t sn = 0, k;
            if (!uf) {
                fprintf(stderr, "Error: use artifact '%s' cannot be opened\n", opts->use_files[ui]);
                aecb_destroy(aecb_doc);
                return 1;
            }
            fseek(uf, 0, SEEK_END);
            usz = ftell(uf);
            fseek(uf, 0, SEEK_SET);
            if (usz < 0 || usz > (long)(64u * 1024u * 1024u)) {
                fprintf(stderr, "Error: use artifact '%s' is too large\n", opts->use_files[ui]);
                fclose(uf);
                aecb_destroy(aecb_doc);
                return 1;
            }
            use_data[use_n] = (uint8_t *)malloc(usz ? (size_t)usz : 1);
            if (!use_data[use_n] || (usz && fread(use_data[use_n], 1, (size_t)usz, uf) != (size_t)usz)) {
                fprintf(stderr, "Error: use artifact '%s' read failed\n", opts->use_files[ui]);
                fclose(uf);
                aecb_destroy(aecb_doc);
                return 1;
            }
            fclose(uf);
            base = strrchr(opts->use_files[ui], '/');
            base = base ? base + 1 : opts->use_files[ui];
            for (k = 0; base[k] && base[k] != '.' && sn + 1 < sizeof(stem); k++) {
                unsigned char c = (unsigned char)base[k];
                stem[sn++] = (char)((c == '-' || c == '_' || isalnum(c)) ? c : '_');
            }
            stem[sn] = '\0';
            if (sn == 0) snprintf(stem, sizeof(stem), "artifact%d", (int)use_n);
            snprintf(use_names[use_n], sizeof(use_names[use_n]), "%s", stem);
            use_items[use_n].name = use_names[use_n];
            use_items[use_n].data = use_data[use_n];
            use_items[use_n].size = (size_t)usz;
            use_n++;
        }
        aecb_set_artifacts(aecb_doc, use_items, use_n);

        format_result = aecb_emit(aecb_doc, gen,
                                  code, code_size,
                                  mirror_data, mirror_size,
                                  constant_data, constant_size,
                                  pulse_mem_sz,
                                  out, opts->verbose,
                                  aecb_err, sizeof(aecb_err));
        {
            static char aecb_out[1024];
            const char *actual = out ? out : aecb_output(aecb_doc);
            if (actual) {
                snprintf(aecb_out, sizeof(aecb_out), "%s", actual);
                opts->output_file = aecb_out;
            }
        }
        codegen_destroy(gen);
        gen = NULL;
        aecb_destroy(aecb_doc);
        aecb_doc = NULL;
        for (size_t ui = 0; ui < use_n; ui++) free(use_data[ui]);
        if (format_result != 0) {
            fprintf(stderr, "Error: AECB weave failed: %s\n",
                    aecb_err[0] ? aecb_err : "<unknown>");
        }
    }
    else if (target_format == FORMAT_IM4P) {
        if (opts->verbose) {
            printf("[INFO] 生成 IM4P Image4 容器（iBoot）: %s\n", output_file);
            printf("[INFO] Payload identifier: '%s'\n", opts->im4p_identifier);
        }
        
        /* IM4P 工作流：
         * 1. 从三个区块生成 Mach-O
         * 2. 将 Mach-O 包装在 ASN.1 DER IM4P 容器中
         */
        
        /* 完整性检查 */
        if (!code || code_size == 0) {
            fprintf(stderr, "Error: ActFlow (code) zone is required for IM4P generation\n");
            free(binary_data);
            return 1;
        }
        
        if (!opts->im4p_identifier || opts->im4p_identifier[0] == '\0') {
            fprintf(stderr, "Error: IM4P identifier not set (use --is im4p <name>)\n");
            free(binary_data);
            return 1;
        }
        
        /* 第 1 步：生成临时 Mach-O */
        char temp_macho[512];
        int temp_fd = create_temp_file_path(temp_macho, sizeof(temp_macho), "amacho");
        if (temp_fd < 0) {
            fprintf(stderr, "Error: Failed to create temporary Mach-O file\n");
            free(binary_data);
            return 1;
        }
        close(temp_fd);
        
        format_result = macho_generate_image(temp_macho,
                                            code, code_size,
                                            mirror_data, mirror_size,
                                            constant_data, constant_size,
                                            opts->macho_phys_base);
        
        if (format_result != 0) {
            fprintf(stderr, "Error: Mach-O generation failed during IM4P workflow\n");
            unlink(temp_macho);
            free(binary_data);
            return 1;
        }
        
        /* 第 2 步：读取临时 Mach-O 文件 */
        FILE *temp_macho_file = fopen(temp_macho, "rb");
        if (!temp_macho_file) {
            fprintf(stderr, "Error: Failed to read temporary Mach-O file\n");
            unlink(temp_macho);
            free(binary_data);
            return 1;
        }
        
        fseek(temp_macho_file, 0, SEEK_END);
        size_t macho_file_size = ftell(temp_macho_file);
        fseek(temp_macho_file, 0, SEEK_SET);
        
        uint8_t *macho_buffer = (uint8_t*)malloc(macho_file_size);
        if (!macho_buffer) {
            fprintf(stderr, "Error: Out of memory reading Mach-O\n");
            fclose(temp_macho_file);
            unlink(temp_macho);
            free(binary_data);
            return 1;
        }
        
        size_t macho_read = fread(macho_buffer, 1, macho_file_size, temp_macho_file);
        fclose(temp_macho_file);
        
        if (macho_read != macho_file_size) {
            fprintf(stderr, "Error: Partial read of Mach-O file (%zu / %zu bytes)\n",
                    macho_read, macho_file_size);
            free(macho_buffer);
            unlink(temp_macho);
            free(binary_data);
            return 1;
        }
        
        /* 第 3 步：生成 IM4P 容器 */
        format_result = im4p_generate(output_file,
                                     macho_buffer, macho_file_size,
                                     opts->im4p_identifier);
        
        free(macho_buffer);
        unlink(temp_macho);
        
        if (format_result == 0 && opts->verbose) {
            printf("[INFO] IM4P container generated successfully\n");
        }
    }
    else {
        /* AETB（`.iya` 内的运行对象）与 AEB（E-0.5/D-45：独立可装载的 AETB 核心）
         * 走同一条发射路径：直接写出代码生成器产出的 256 字节头 + 各 Zone。
         * 两种容器**逐字节同构**，只有扩展名不同 —— 这正是 D-45 的裁定。 */
        if (opts->verbose) {
            printf("[INFO] 直接生成 %s 格式: %s\n",
                   (target_format == FORMAT_AEB) ? "AEB" : "AETB", output_file);
        }
        
        FILE *out = fopen(output_file, "wb");
        if (!out) {
            fprintf(stderr, "Error: Cannot create output file '%s'\n", output_file);
            free(binary_data);
            return 1;
        }
        
        if (fwrite(binary_data, 1, binary_size, out) != binary_size) {
            fprintf(stderr, "Error: Failed to write output file\n");
            fclose(out);
            free(binary_data);
            return 1;
        }
        
        fclose(out);
        format_result = 0;
    }
    
    if (gen) {
        codegen_destroy(gen);
        gen = NULL;
    }
    free(blended_code);
    free(binary_data);
    
    if (format_result != 0) {
        unlink(output_file);
        fprintf(stderr, "Error: Failed to generate output format\n");
        return 1;
    }
    
    if (opts->verbose) {
        printf("✓ 编译成功\n");
        printf("  输出: %s\n", opts->output_file);
    }
    
    return 0;
}


/* Project manifest discovery.  The name is exactly `config.aecf`; it is looked
 * up next to the first input source and then in the cwd.  No implicit `aecf`
 * extension-less file is invented. */

static char *discover_project_config(const CompilerOptions *opts) {
    char base[4096];
    char candidate[8192];
    if (!opts) return NULL;
    if (opts->config_file && opts->config_file[0]) return NULL;
    if (opts->input_count > 0 && opts->input_files[0] && opts->input_files[0][0]) {
        snprintf(base, sizeof(base), "%s", opts->input_files[0]);
        path_parent_inplace(base);
        if (!base[0]) snprintf(base, sizeof(base), ".");
        snprintf(candidate, sizeof(candidate), "%s/config.aecf", base);
        if (file_is_readable(candidate)) return strdup(candidate);
    }
    if (getcwd(base, sizeof(base))) {
        snprintf(candidate, sizeof(candidate), "%s/config.aecf", base);
        if (file_is_readable(candidate)) return strdup(candidate);
    }
    return NULL;
}


/* ------------------------------------------------------------------------- */
/* `aethelc build`: config.aecf drives every input, output and target.        */
/* ------------------------------------------------------------------------- */

static void print_build_usage(const char *prog) {
    fprintf(stderr,
            "Aethelium project build\n"
            "Usage: %s build [--config <config.aecf>] [-v]\n"
            "\n"
            "Reads > [Build/<name>] profiles from config.aecf (the current\n"
            "directory by default) and executes each one.  Inputs, outputs and\n"
            "formats come from the manifest; no source/output arguments are used.\n",
            prog);
}

static int build_copy_profile_inputs(CompilerOptions *opts, AecfBuildProfile *b) {
    int i;
    if (!opts || !b) return -1;
    if (b->input_count > MAX_INPUT_FILES) {
        fprintf(stderr, "Error: build profile '%s' has too many inputs (max %d)\n",
                b->name, MAX_INPUT_FILES);
        return -1;
    }
    opts->input_count = 0;
    for (i = 0; i < b->input_count; i++) {
        opts->input_files[opts->input_count++] = b->inputs[i];
    }
    return 0;
}

static int build_prepare_output(const char *output) {
    char dir[4096];
    if (!output || !output[0]) return -1;
    snprintf(dir, sizeof(dir), "%s", output);
    path_parent_inplace(dir);
    if (!dir[0] || strcmp(dir, ".") == 0) return 0;
    return ensure_directory(dir);
}

static int run_one_build(AecfConfig *cfg, const char *config_path,
                         AecfBuildProfile *b, int verbose) {
    CompilerOptions opts;
    int rc;
    const char *output = b ? b->output : cfg->output_file;
    const char *format = b ? b->format : cfg->target_format;

    if (!output || !output[0]) {
        fprintf(stderr, "Error: build profile '%s' has no [Output]\n",
                b ? b->name : "default");
        return 1;
    }
    compiler_options_init(&opts);
    opts.project_config = cfg;
    opts.config_file = config_path;
    opts.verbose = verbose;
    opts.debug = verbose;
    if (b) {
        if (build_copy_profile_inputs(&opts, b) != 0) return 1;
        if (b->format) opts.emit_format = b->format;
        if (b->isa) {
            opts.isa = b->isa;
            opts.isa_explicit = 1;
        }
        if (b->machine_bits > 0) opts.machine_bits = b->machine_bits;
        if (b->mode) opts.mode = b->mode;
        if (b->opt_level >= 0) opts.optimize_level = b->opt_level;
        if (b->blueprint) opts.aecb_file = b->blueprint;
    } else {
        int i;
        if (cfg->input_count > MAX_INPUT_FILES) {
            fprintf(stderr, "Error: project has too many inputs (max %d)\n", MAX_INPUT_FILES);
            return 1;
        }
        for (i = 0; i < cfg->input_count; i++) {
            opts.input_files[opts.input_count++] = cfg->input_files[i];
        }
    }
    if (!format && cfg->target_format) format = cfg->target_format;
    if (format) {
        opts.emit_format = format;
        opts.output_format = format;
    }
    if (!opts.aecb_file && cfg->weave_blueprint) opts.aecb_file = cfg->weave_blueprint;
    if (cfg->isa && !opts.isa_explicit) opts.isa = cfg->isa;
    if (cfg->machine_bits > 0) opts.machine_bits = cfg->machine_bits;
    if (cfg->mode && (!b || !b->mode)) opts.mode = cfg->mode;
    if (cfg->opt_level >= 0 && (!b || b->opt_level < 0)) opts.optimize_level = cfg->opt_level;
    if (cfg->freestanding) opts.freestanding = 1;
    if (cfg->rom_mode) opts.rom_mode = 1;
    opts.output_file = output;
    if (!opts.isa) opts.isa = "x86";
    if (opts.machine_bits == 0) opts.machine_bits = 64;
    if (!opts.mode) opts.mode = "sandbox";
    if (opts.optimize_level < 0) opts.optimize_level = 2;

    if (opts.input_count == 0) {
        fprintf(stderr, "Error: build profile '%s' has no [File] inputs\n",
                b ? b->name : "default");
        return 1;
    }
    if (build_prepare_output(output) != 0) {
        fprintf(stderr, "Error: cannot create output directory for '%s'\n", output);
        return 1;
    }
    fprintf(stderr, "[BUILD] %s: %d input(s) -> %s%s%s%s\n",
            b ? b->name : "default", opts.input_count, output,
            format ? " (" : "", format ? format : "", format ? ")" : "");
    rc = run_compiler(&opts);
    if (rc != 0) {
        fprintf(stderr, "Error: build profile '%s' failed\n", b ? b->name : "default");
        return 1;
    }
    return 0;
}

static int run_build_command(int argc, char **argv) {
    const char *config_path = "config.aecf";
    int verbose = 0;
    int i;
    AecfConfig cfg;
    int rc = 0;

    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 || strcmp(argv[i], "-c") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --config needs a path\n");
                return 1;
            }
            config_path = argv[++i];
        } else if (strncmp(argv[i], "/config:", 8) == 0) {
            config_path = argv[i] + 8;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0 ||
                   strcmp(argv[i], "/v") == 0) {
            verbose = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0 ||
                   strcmp(argv[i], "/?") == 0 || strcmp(argv[i], "/help") == 0) {
            print_build_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Error: unknown build option '%s'\n", argv[i]);
            print_build_usage(argv[0]);
            return 1;
        }
    }
    if (access(config_path, R_OK) != 0) {
        fprintf(stderr,
                "Error: cannot read project manifest '%s'. Run `aethelc build` from the "
                "project root or pass --config.\n", config_path);
        return 1;
    }
    aecf_config_init(&cfg);
    if (aecf_parse_file(config_path, &cfg) != 0) {
        aecf_config_destroy(&cfg);
        return 1;
    }
    if (cfg.build_count == 0) {
        fprintf(stderr,
                "[BUILD] no > [Build/<name>] profiles in %s; using the top-level "
                "[Basic]/[Project] configuration\n", config_path);
        rc = run_one_build(&cfg, config_path, NULL, verbose);
    } else {
        for (i = 0; i < cfg.build_count; i++) {
            if (run_one_build(&cfg, config_path, cfg.builds[i], verbose) != 0) {
                rc = 1;
                break;
            }
        }
    }
    aecf_config_destroy(&cfg);
    return rc;
}

int main(int argc, char **argv) {
    if (argc > 0 && argv[0]) g_argv0 = argv[0];
    CompilerOptions opts = {0}; // [修改后] 安全地初始化全部字段为0或NULL

    if (argc >= 2 && strcmp(argv[1], "build") == 0) {
        return run_build_command(argc, argv);
    }

    if (parse_args(argc, argv, &opts) != 0) {
        return 1;
    }

    AecfConfig aecf;
    int aecf_loaded = 0;
    char *auto_config = discover_project_config(&opts);
    if (auto_config) {
        opts.config_file = auto_config;
        if (opts.verbose) {
            fprintf(stderr, "[AECF] discovered project manifest: %s\n", auto_config);
        }
    }
    
    if (opts.config_file) {
        aecf_config_init(&aecf);
        if (aecf_parse_file(opts.config_file, &aecf) == 0) {
            aecf_loaded = 1;
            opts.project_config = &aecf;
            /* 智能覆盖层：将 AECF 配置熔接至 CompilerOptions */
            if (aecf.target_format && !opts.emit_format) {
                opts.output_format = aecf.target_format;
                opts.emit_format = aecf.target_format;
            }
            if (aecf.output_file && strcmp(opts.output_file, "a.out") == 0) {
                opts.output_file = aecf.output_file;
            }
            if (aecf.isa && strcmp(opts.isa, "x86") == 0) {
                opts.isa = aecf.isa;
                opts.isa_explicit = 1;
            }
            if (aecf.machine_bits > 0) {
                opts.machine_bits = aecf.machine_bits;
            }
            if (aecf.mode && strcmp(opts.mode, "sandbox") == 0) {
                opts.mode = aecf.mode;
            }
            if (aecf.opt_level >= 0) {
                opts.optimize_level = aecf.opt_level;
            }
            if (aecf.bin_flat) opts.bin_flat = aecf.bin_flat;
            if (aecf.freestanding) opts.freestanding = aecf.freestanding;
            if (aecf.rom_mode) {
                opts.rom_mode = 1;
                opts.output_format = "rom";
                opts.emit_format = "rom";
            }
            
            for (int i = 0; i < aecf.input_count; i++) {
                if (opts.input_count < MAX_INPUT_FILES) {
                    opts.input_files[opts.input_count++] = aecf.input_files[i];
                }
            }

            /* E-0.4: .srv 输入来自 AECF（命令行 --srv-* 已给出的优先，不被清单覆盖） */
            if (aecf.srv_domain && !opts.srv_domain) opts.srv_domain = aecf.srv_domain;
            if (aecf.srv_function && !opts.srv_function) opts.srv_function = aecf.srv_function;
            if (aecf.has_srv_sip_policy && !opts.srv_has_sip_policy) {
                opts.srv_sip_policy = aecf.srv_sip_policy;
                opts.srv_has_sip_policy = 1;
            }
            if (aecf.srv_privilege_level >= 0 && opts.srv_privilege_level == 0) {
                opts.srv_privilege_level = aecf.srv_privilege_level;
            }
            if (aecf.srv_mode_behavior >= 0 && opts.srv_mode_behavior == 2) {
                opts.srv_mode_behavior = aecf.srv_mode_behavior;
            }
            /* [Weave]/[Blueprint]: the project manifest selects the generic
             * aecb blueprint; an explicit --aecb on the command line wins. */
            if (aecf.weave_blueprint && !opts.aecb_file) {
                opts.aecb_file = aecf.weave_blueprint;
            }
            if (opts.verbose && opts.aecb_file) {
                printf("[INFO] AECF weave blueprint: %s\n", opts.aecb_file);
            }
            
            /* [Library] lib:yes selects the installed core library.  It never
             * clones, never reads AELibraryPATH and never writes environment
             * variables: <install-root>/Library is the one contract. */
            if (aecf.use_lib) {
                char install_root[1024];
                if (find_aelibrary_root(install_root, sizeof(install_root)) != 0) {
                    fprintf(stderr, "[AECF] [Library] lib:yes requires the core library at "
                                    "<install-root>/Library. Run setup.sh/setup.bat.\n");
                    aecf_config_destroy(&aecf);
                    return 1;
                }
                if (aecf.lib_model && opts.include_lib_count < 32) {
                    if (append_library_path_under(&opts, install_root, aecf.lib_model) != 0) {
                        aecf_config_destroy(&aecf);
                        return 1;
                    }
                }
            }
            
            if (opts.verbose) {
                fprintf(stderr, "[AECF] Master Configuration Matrix applied successfully from %s\n", opts.config_file);
            }
        } else {
            fprintf(stderr, "[FATAL] Failure parsing Configuration Manifest: %s\n", opts.config_file);
            aecf_config_destroy(&aecf);
            return 1;
        }
    }

    if (opts.dump_abi_prelude) {
        /* E-0.3: export the embedded ABI prelude verbatim.  `tests/e0_assert.py`
         * uses this to prove that the text compiled into the binary is identical to
         * the committed `core/abi/AethelABI.ae` (one definition, two views). */
        if (strcmp(opts.dump_abi_prelude, "-") == 0) {
            fputs(g_abi_prelude_source, stdout);
        } else {
            FILE *pf = fopen(opts.dump_abi_prelude, "wb");
            if (!pf) {
                fprintf(stderr, "Error: cannot write ABI prelude to '%s'\n", opts.dump_abi_prelude);
                if (aecf_loaded) aecf_config_destroy(&aecf);
                return 1;
            }
            fputs(g_abi_prelude_source, pf);
            fclose(pf);
        }
        if (aecf_loaded) aecf_config_destroy(&aecf);
        return 0;
    }

    if (opts.verify_let_mode) {
        int ret = let_verify_contract(opts.verify_let_file, opts.verbose) == 0 ? 0 : 1;
        if (aecf_loaded) aecf_config_destroy(&aecf);
        return ret;
    }

    if (opts.dump_reloc_mode) {
        int ret = let_dump_reloc_dna(opts.dump_reloc_file, opts.dump_reloc_output) == 0 ? 0 : 1;
        if (aecf_loaded) aecf_config_destroy(&aecf);
        return ret;
    }
    
    if (opts.is_iso_mode) {
        if (opts.verbose) {
            printf("[INFO] ISO 生成模式\n");
            printf("[INFO] 内核: %s\n", opts.kernel_file);
            printf("[INFO] EFI 引导: %s\n", opts.efi_boot_file);
            printf("[INFO] 输出: %s\n", opts.output_file);
            printf("[INFO] 大小: %llu MB\n", opts.iso_size_mb);
        }
        
        return aefs_generate_iso_image(opts.kernel_file, opts.efi_boot_file,
                                      opts.output_file, opts.iso_size_mb);
    }
    
    int rc = run_compiler(&opts);
    if (aecf_loaded) {
        aecf_config_destroy(&aecf);
    }
    return rc;
}
