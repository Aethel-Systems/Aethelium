/* cli.h -- 命令行分发与各命令实现 */

#ifndef AEFSTOOL_CLI_H
#define AEFSTOOL_CLI_H

#include "common/util.h"

typedef struct {
    const char *name;
    const char *usage;      /* 单行用法 */
    const char *summary;    /* 简短说明 */
    int (*run)(int argc, char **argv);
} AefCommand;

extern const AefCommand AEF_COMMANDS[];
extern const int AEF_COMMAND_COUNT;

/* 供 main 使用 */
int aef_cli_main(int argc, char **argv);

#endif /* AEFSTOOL_CLI_H */
