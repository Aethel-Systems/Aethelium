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
