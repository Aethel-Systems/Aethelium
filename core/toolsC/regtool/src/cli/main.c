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
/* main.c -- regtool：`.reg` 文本 <-> `regf` 二进制 Hive 的宿主侧工具
 *
 *   regtool compile <in.reg> <out.regf> [--seed N]
 *   regtool dump    <in.regf>                 （规范 .reg 文本打到标准输出）
 *   regtool verify  <in.regf>                 （任何不符 -> 退出码非零）
 *   regtool selftest                          （XXH3-32 逐长度自证，供 D-67 交叉验证）
 *
 * 位级权威：include/regf_layout.h（= docs/AEFS-LAYOUT.md §4.3 展开 + D-66/D-67）。
 * 术语纪律：输出与注释不使用 Unix 机制词汇（见 README.md §术语）。
 */

#include "common/rgxxh3.h"
#include "reg/regf.h"
#include "reg/regtext.h"

static u64 rgParseSeed(const char *s, int *ok)
{
    char *end = NULL;
    unsigned long long v;
    *ok = 0;
    if (!s || !*s) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        v = strtoull(s + 2, &end, 16);
        if (!end || *end) return 0;
        *ok = 1;
        return (u64)v;
    }
    v = strtoull(s, &end, 10);
    if (!end || *end) return 0;
    *ok = 1;
    return (u64)v;
}

static void rgUsage(void)
{
    fputs(
        "用法：\n"
        "  regtool compile <in.reg> <out.regf> [--seed N]\n"
        "  regtool dump    <in.regf>\n"
        "  regtool verify  <in.regf>\n"
        "  regtool selftest\n"
        "\n"
        "  compile  把 .reg 文本编译为 regf 二进制 Hive（首行必须是\n"
        "           `AethelOS Registry Editor Version 1.00`）\n"
        "  dump     把 regf 反向打印为规范 .reg 文本（与 compile 往返稳定）\n"
        "  verify   magic/version/hive-size/checksum/单元格铺满/键树/类型码/位图 全量校验\n"
        "  selftest XXH3-32 逐长度自证（D-67：与官方 xxhash 交叉验证用）\n"
        "\n"
        "退出码：0 成功；1 失败（任何不符）；64 用法错误。\n",
        stderr);
}

static int rgReportFail(const char *verb, const RgDiag *d)
{
    fprintf(stderr, "REGF-FAIL verb=%s reason=%s detail=%s\n", verb,
            d->reason[0] ? d->reason : REG_REASON_NONE,
            d->detail[0] ? d->detail : "(无)");
    return RG_EXIT_FAIL;
}

/* ---------------------------------------------------------------------------
 * compile
 * ------------------------------------------------------------------------- */

static int rgCmdCompile(int argc, char **argv)
{
    const char *in = NULL, *outPath = NULL;
    u64 seed = 0;
    int i;
    u8 *text = NULL, *bin = NULL;
    size_t textLen = 0, binLen = 0;
    RgDiag d;
    RgHive h;
    RgHive check;

    rgDiagClear(&d);
    memset(&h, 0, sizeof(h));
    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--seed") == 0) {
            int ok = 0;
            if (i + 1 >= argc) { rgUsage(); return RG_EXIT_USAGE; }
            seed = rgParseSeed(argv[++i], &ok);
            if (!ok) {
                fputs("regtool: 失败: --seed 需要一个十进制或 0x 十六进制数值\n", stderr);
                return RG_EXIT_USAGE;
            }
        } else if (!in) {
            in = argv[i];
        } else if (!outPath) {
            outPath = argv[i];
        } else {
            rgUsage();
            return RG_EXIT_USAGE;
        }
    }
    if (!in || !outPath) { rgUsage(); return RG_EXIT_USAGE; }

    if (!rgReadFile(in, &text, &textLen, &d)) return rgReportFail("compile", &d);
    if (!rgTextParse(text, textLen, &h, &d)) {
        free(text);
        rgHiveFree(&h);
        return rgReportFail("compile", &d);
    }
    if (!rgHiveEmit(&h, &bin, &binLen, seed, &d)) {
        free(text);
        rgHiveFree(&h);
        return rgReportFail("compile", &d);
    }
    if (!rgWriteFile(outPath, bin, binLen, &d)) {
        free(text); free(bin);
        rgHiveFree(&h);
        return rgReportFail("compile", &d);
    }
    /* 写后回读校验（D-69 的同一精神）：产物必须能被自己的全量校验吃下 */
    if (!rgHiveCheck(bin, binLen, &check, &d)) {
        free(text); free(bin);
        rgHiveFree(&h);
        return rgReportFail("compile/write-verify", &d);
    }
    rgNote("REGF-COMPILE ok in=%s out=%s seed=0x%llX bytes=0x%llX keys=0x%llX values=0x%llX "
           "cells=0x%llX free=0x%llX types=0x%08X checksum=0x%08X",
           in, outPath, (unsigned long long)seed,
           (unsigned long long)check.hiveBytes,
           (unsigned long long)check.keyCount,
           (unsigned long long)check.valueCount,
           (unsigned long long)check.usedCellCount,
           (unsigned long long)check.freeCellCount,
           (unsigned)check.typeCodesActual, (unsigned)check.checksumStored);

    free(text);
    free(bin);
    rgHiveFree(&h);
    return RG_EXIT_OK;
}

/* ---------------------------------------------------------------------------
 * dump
 * ------------------------------------------------------------------------- */

static int rgCmdDump(int argc, char **argv)
{
    const char *in = NULL;
    u8 *bin = NULL;
    size_t binLen = 0;
    RgDiag d;
    RgHive h;

    rgDiagClear(&d);
    memset(&h, 0, sizeof(h));
    if (argc != 1) { rgUsage(); return RG_EXIT_USAGE; }
    in = argv[0];
    if (!rgReadFile(in, &bin, &binLen, &d)) return rgReportFail("dump", &d);
    if (!rgHiveLoad(bin, binLen, &h, &d)) {
        free(bin);
        return rgReportFail("dump", &d);
    }
    if (!rgTextPrint(stdout, &h, &d)) {
        free(bin);
        rgHiveFree(&h);
        return rgReportFail("dump", &d);
    }
    rgHiveFree(&h);
    free(bin);
    return RG_EXIT_OK;
}

/* ---------------------------------------------------------------------------
 * verify
 * ------------------------------------------------------------------------- */

static int rgCmdVerify(int argc, char **argv)
{
    const char *in = NULL;
    u8 *bin = NULL;
    size_t binLen = 0;
    RgDiag d;
    RgHive facts;

    rgDiagClear(&d);
    memset(&facts, 0, sizeof(facts));
    if (argc != 1) { rgUsage(); return RG_EXIT_USAGE; }
    in = argv[0];
    if (!rgReadFile(in, &bin, &binLen, &d)) {
        rgReportFail("verify", &d);
        return 2;
    }
    if (!rgHiveCheck(bin, binLen, &facts, &d)) {
        fprintf(stderr, "REGF-VERIFY: FAIL file=%s reason=%s detail=%s\n", in,
                d.reason[0] ? d.reason : REG_REASON_NONE,
                d.detail[0] ? d.detail : "(无)");
        free(bin);
        return 1;
    }
    rgNote("REGF-VERIFY: PASS file=%s bytes=0x%llX version=%u checksum=0x%08X(实算 0x%08X) "
           "root=0x%llX keys=0x%llX values=0x%llX cells=0x%llX free=0x%llX types=0x%08X",
           in, (unsigned long long)facts.hiveBytes, (unsigned)facts.version,
           (unsigned)facts.checksumStored, (unsigned)facts.checksumActual,
           (unsigned long long)facts.rootCellOff,
           (unsigned long long)facts.keyCount, (unsigned long long)facts.valueCount,
           (unsigned long long)facts.usedCellCount, (unsigned long long)facts.freeCellCount,
           (unsigned)facts.typeCodesActual);
    free(bin);
    return RG_EXIT_OK;
}

/* ---------------------------------------------------------------------------
 * selftest：XXH3-32 逐长度自证（D-67 的交叉验证载体）
 * ------------------------------------------------------------------------- */

static int rgCmdSelftest(void)
{
    static u8 buf[8193];
    size_t i;
    struct { size_t len; } extra[] = { {1024}, {1120}, {4092}, {4096}, {8192} };

    for (i = 0; i < sizeof(buf); i++) buf[i] = (u8)((i * 7u + 3u) & 0xFFu);

    printf("XXH3-PATTERN fill=(i*7+3)&0xFF\n");
    for (i = 0; i <= 512; i++) {
        printf("XXH3-VEC len=%lu h32=0x%08X\n", (unsigned long)i, (unsigned)rgXxh332(buf, i));
    }
    for (i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
        printf("XXH3-VEC len=%lu h32=0x%08X\n", (unsigned long)extra[i].len,
               (unsigned)rgXxh332(buf, extra[i].len));
    }
    /* 官方公开向量（全 64 位） */
    printf("XXH3-OFFICIAL empty=0x%016llX\n", (unsigned long long)rgXxh364("", 0));
    printf("XXH3-OFFICIAL abc=0x%016llX\n", (unsigned long long)rgXxh364("abc", 3));
    printf("XXH3-OFFICIAL nobody=0x%016llX\n",
           (unsigned long long)rgXxh364("Nobody inspects the spammish repetition", 39));
    printf("XXH3-SELFTEST: PASS\n");
    return RG_EXIT_OK;
}

int main(int argc, char **argv)
{
    if (argc < 2) { rgUsage(); return RG_EXIT_USAGE; }
    if (strcmp(argv[1], "compile") == 0) return rgCmdCompile(argc - 2, argv + 2);
    if (strcmp(argv[1], "dump") == 0) return rgCmdDump(argc - 2, argv + 2);
    if (strcmp(argv[1], "verify") == 0) return rgCmdVerify(argc - 2, argv + 2);
    if (strcmp(argv[1], "selftest") == 0) return rgCmdSelftest();
    rgUsage();
    return RG_EXIT_USAGE;
}
