# Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <https://www.gnu.org/licenses/>.
# ============================================================================
# regtool -- 宿主侧 `.reg` 文本 <-> `regf` 二进制 Hive 工具（C11，除 libc 外无依赖）
#
# 与兄弟工具 aefstool 的集成方式（D-72 协作隔离）：
#   * 本目录**自带** Makefile，可独立构建：`make -C core/toolsC/regtool`
#   * AethelOS 仓的 Makefile 另有 `regtool` / `regtool-test` 直通目标，
#     以便一条命令拿到产物；
#   * 本工具**不改** aefstool 的任何文件，也不与它共写产物目录：
#     产物落 `build/output/regtool`，中间物落 `build/regtool/`。
#
# 位级权威：include/regf_layout.h（= docs/AEFS-LAYOUT.md §4.3 + D-66/D-67）
# ============================================================================

ROOT      := $(CURDIR)
BG        := $(ROOT)/build
OUT       := $(BG)/output
OBJ       := $(BG)/regtool
EXE       := regtool
BIN       := $(OUT)/$(EXE)

CC        ?= cc
CFLAGS    ?= -std=c11 -Wall -Wextra -O2 -g
CPPFLAGS  += -I$(ROOT)/include -I$(ROOT)/src

SRCS := src/cli/main.c \
        src/reg/regmodel.c \
        src/reg/regtext.c \
        src/reg/regf.c \
        src/common/xxh3.c \
        src/common/rgutil.c
OBJS := $(patsubst src/%.c,$(OBJ)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

.PHONY: all regtool test clean help

all: regtool

regtool: $(BIN)
	@echo "✓ regtool built: $(BIN)"

$(BIN): $(OBJS)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

$(OBJ)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

-include $(DEPS)

# 自证 + 往返 + 变异（见 tests/run_tests.sh）
test: $(BIN)
	@REGFTOOL="$(BIN)" bash $(ROOT)/tests/run_tests.sh

clean:
	rm -rf $(BG)
	@echo "✓ regtool build artifacts cleaned"

help:
	@echo "Targets:"
	@echo "  all / regtool - build build/output/regtool"
	@echo "  test          - run tests/run_tests.sh (round-trip + mutation + XXH3 vectors)"
	@echo "  clean         - remove build/"
