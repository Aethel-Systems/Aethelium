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
 * AethelOS Aethelium Compiler - Lexer Implementation
 * 修复版：支持位移操作符 << 和 >>
 * 范式清洗版：集成 Unix 特征罢工检测
 */

#include "aec_lexer.h"
#include "unix_strike.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

static char current_char(Lexer *lexer) {
    if (lexer->pos >= lexer->length) return '\0';
    return lexer->input[lexer->pos];
}

static char peek_char(Lexer *lexer, int offset) {
    size_t pos = lexer->pos + offset;
    if (pos >= lexer->length) return '\0';
    return lexer->input[pos];
}

static void advance(Lexer *lexer) {
    if (lexer->pos < lexer->length) {
        if (lexer->input[lexer->pos] == '\n') {
            lexer->line++;
            lexer->column = 0;
        } else {
            lexer->column++;
        }
        lexer->pos++;
    }
}

static void skip_whitespace(Lexer *lexer) {
    while (current_char(lexer) && isspace(current_char(lexer)) &&
           current_char(lexer) != '\n') {
        advance(lexer);
    }
}

static void skip_comment(Lexer *lexer) {
    if (current_char(lexer) == '#') {
        while (current_char(lexer) && current_char(lexer) != '\n') {
            advance(lexer);
        }
    }
    else if (current_char(lexer) == '/' && peek_char(lexer, 1) == '/') {
        while (current_char(lexer) && current_char(lexer) != '\n') {
            advance(lexer);
        }
    }
    else if (current_char(lexer) == '/' && peek_char(lexer, 1) == '*') {
        advance(lexer); advance(lexer);
        while (current_char(lexer)) {
            if (current_char(lexer) == '*' && peek_char(lexer, 1) == '/') {
                advance(lexer); advance(lexer);
                break;
            }
            advance(lexer);
        }
    }
}

typedef struct {
    const char *word;
    TokenType type;
} Keyword;

static const Keyword keywords[] = {
    { "import", TK_IMPORT },
    { "rimport", TK_RIMPORT },
    { "use", TK_USE },      /* 新增 */
    { "let", TK_LET },
    { "var", TK_VAR },
    { "const", TK_CONST },  /* 新增 */
    { "pbit", TK_PBIT },    /* 新增 */
    { "func", TK_FUNC },
    { "fn", TK_FUNC },     /* 新增：支持 fn 关键字 */
    { "extern", TK_EXTERN }, /* 新增：支持 extern 关键字 */
    { "async", TK_ASYNC },
    { "await", TK_AWAIT },
    { "return", TK_RETURN },
    { "if", TK_IF },
    { "else", TK_ELSE },
    { "guard", TK_GUARD },
    { "while", TK_WHILE },
    { "for", TK_FOR },
    { "in", TK_IN },
    { "match", TK_MATCH },
    { "struct", TK_STRUCT },
    { "enum", TK_ENUM },
    { "protocol", TK_PROTOCOL },
    { "class", TK_CLASS },
    { "extension", TK_EXTENSION },
    { "switch", TK_SWITCH },
    { "case", TK_CASE },
    { "default", TK_DEFAULT },
    { "defer", TK_DEFER },
    { "as", TK_AS },
    { "break", TK_BREAK },
    { "continue", TK_CONTINUE },
    { "true", TK_TRUE },
    { "false", TK_FALSE },
    { "nil", TK_NIL },
    { "null", TK_NIL },
    { "self", TK_SELF },
    /* 系统层关键字 */
    { "metal", TK_METAL },
    { "ptr", TK_PTR },
    { "view", TK_VIEW },
    { "reg", TK_REG },
    { "unmanaged", TK_UNMANAGED },
    { "asm", TK_ASM },
    { "bytes", TK_BYTES },
    { "syntax", TK_SYNTAX },
    { "using", TK_USING },
    { "map", TK_MAP },
    { "pattern", TK_PATTERN },
    /* 原初层地址类型 - 仅在 Rimport 后可用（但在词法级别全部允许） */
    { "PhysAddr", TK_PHYSADDR },
    { "VirtAddr", TK_VIRTADDR },
    /* 硅基语义关键字 (Silicon Semantics) */
    { "silicon", TK_SILICON },
    { "pipeline", TK_PIPELINE },
    { "phys", TK_PHYS },
    { "extern", TK_EXTERN }, /* 新增：支持 extern 关键字 */
    { "sys", TK_SYS },       /* 新增：Windows 宿主内核原语块 */
    { NULL, 0 }
};

static TokenType check_keyword(const char *text) {
    for (int i = 0; keywords[i].word != NULL; i++) {
        if (strcmp(keywords[i].word, text) == 0) {
            return keywords[i].type;
        }
    }
    return TK_IDENT;
}

/* 工业级别的错误处理函数 */
static void lexer_error(Lexer *lexer, const char *fmt, ...) {
    if (!lexer) return;
    
    va_list args;
    va_list args_history;
    va_list args_last;
    va_start(args, fmt);
    va_copy(args_history, args);
    va_copy(args_last, args);
    
    /* 立即输出到 stderr */
    fprintf(stderr, "[FATAL LEXER] Line %d, Col %d: ", lexer->line, lexer->column);
    vfprintf(stderr, fmt, args);
    fprintf(stderr, "\n");
    
    /* 存储错误信息 */
    if (lexer->error_count < 32) {
        vsnprintf(lexer->errors[lexer->error_count], 256, fmt, args_history);
    }
    vsnprintf(lexer->error, sizeof(lexer->error), fmt, args_last);
    
    va_end(args_last);
    va_end(args_history);
    va_end(args);
    
    lexer->error_count++;
}

static void add_token(Lexer *lexer, TokenType type, const char *lexeme) {
    if (lexer->token_count >= lexer->token_capacity) {
        lexer->token_capacity *= 2;
        lexer->tokens = realloc(lexer->tokens,
                                lexer->token_capacity * sizeof(Token));
    }
    
    Token *tok = &lexer->tokens[lexer->token_count++];
    tok->type = type;
    tok->lexeme = malloc(strlen(lexeme) + 1);
    strcpy(tok->lexeme, lexeme);
    tok->line = lexer->line;
    tok->column = lexer->column;
    tok->value.int_value = 0;
}

static Token* lexer_scan_tokens(Lexer *lexer) {
    while (current_char(lexer) != '\0') {
        skip_whitespace(lexer);
        
        if (current_char(lexer) == '#' ||
            (current_char(lexer) == '/' &&
            (peek_char(lexer, 1) == '/' || peek_char(lexer, 1) == '*'))) {
            skip_comment(lexer);
            continue;
        }
        
        if (current_char(lexer) == '\0') break;
        
        char c = current_char(lexer);
        char next = peek_char(lexer, 1);
        
        /* 数字 (支持十进制、浮点、十六进制) */
        if (isdigit(c)) {
            int start = lexer->pos;
            int is_float = 0;
            
            // 检查十六进制 0x 前缀
            if (c == '0' && (peek_char(lexer, 1) == 'x' || peek_char(lexer, 1) == 'X')) {
                advance(lexer); // 消耗 '0'
                advance(lexer); // 消耗 'x'
                // 消耗后续的十六进制数字
                while (isxdigit(current_char(lexer))) {
                    advance(lexer);
                }
            } else {
                // 标准十进制/浮点处理
                while (isdigit(current_char(lexer))) {
                    advance(lexer);
                }
                
                if (current_char(lexer) == '.' && isdigit(peek_char(lexer, 1))) {
                    is_float = 1;
                    advance(lexer);
                    while (isdigit(current_char(lexer))) {
                        advance(lexer);
                    }
                }
            }
            
            int len = lexer->pos - start;
            char *num_str = malloc(len + 1);
            strncpy(num_str, &lexer->input[start], len);
            num_str[len] = '\0';
            
            // 只有浮点数标记为 FLOAT，整数(包括Hex)都标记为 INT
            add_token(lexer, is_float ? TK_FLOAT : TK_INT, num_str);
            free(num_str);
        }
        
        else if (c == '"') {
            /* Look ahead to see if it's a closed string or standalone quote */
            int is_standalone = 1;
            size_t look_pos = lexer->pos + 1;
            while (look_pos < lexer->length && lexer->input[look_pos] != '\n') {
                if (lexer->input[look_pos] == '"') {
                    is_standalone = 0;
                    break;
                }
                look_pos++;
            }
            
            if (is_standalone) {
                advance(lexer);
                add_token(lexer, TK_QUOTE, "\"");
                continue;
            }
            
            advance(lexer);
            size_t start = lexer->pos;
            
            while (current_char(lexer) && current_char(lexer) != '"') {
                if (current_char(lexer) == '&' && peek_char(lexer, 1) == '^') {
                    advance(lexer);
                    advance(lexer);
                }
                advance(lexer);
            }
            
            size_t len = lexer->pos - start;
            
            /* [新增] 在字符串中检测 C 风格反斜杠转义序列和 ' / ' 模式 */
            {
                char *raw_check = malloc(len + 1);
                strncpy(raw_check, &lexer->input[start], len);
                raw_check[len] = '\0';
                if (strike_detect_c_escape(raw_check, lexer->line, lexer->column)) {
                    free(raw_check);
                    exit(COMPILER_STRIKE_CODE);
                }
                if (strike_detect_slash_separator(raw_check, lexer->line, lexer->column)) {
                    free(raw_check);
                    exit(COMPILER_STRIKE_CODE);
                }
                free(raw_check);
            }
            
            char *str = malloc(len + 1);
            
            /* 在内存拷贝时执行物理反转义 (Unescaping) */
            size_t src_idx = start;
            size_t dest_idx = 0;
            while (src_idx < lexer->pos) {
                if (lexer->input[src_idx] == '&' && src_idx + 1 < lexer->pos && lexer->input[src_idx + 1] == '^') {
                    if (src_idx + 2 < lexer->pos) {
                        char esc = lexer->input[src_idx + 2];
                        if (esc == 'n') {
                            str[dest_idx++] = '\n';
                        } else if (esc == 'r') {
                            str[dest_idx++] = '\r';
                        } else if (esc == 't') {
                            str[dest_idx++] = '\t';
                        } else if (esc == 's') {
                            str[dest_idx++] = ' ';
                        } else {
                            str[dest_idx++] = esc;  /* 例如：&^" 转换为物理 0x22 (双引号) */
                        }
                        src_idx += 3;
                    } else {
                        str[dest_idx++] = '&';
                        str[dest_idx++] = '^';
                        src_idx += 2;
                    }
                } else {
                    str[dest_idx++] = lexer->input[src_idx++];
                }
            }
            str[dest_idx] = '\0';
            
            add_token(lexer, TK_STRING, str);
            free(str);
            
            if (current_char(lexer) == '"') advance(lexer);
        }
        else if (c == '\'') {
            if (next == '\'') {
                /* 双单引号原始字符串: ''abc''
                   内部所有字符（包括双引号、反斜杠等）全部作为字面量直接输出，无需任何转义 */
                advance(lexer); // 消耗第一个 '
                advance(lexer); // 消耗第二个 '
                size_t start = lexer->pos;
                
                while (current_char(lexer)) {
                    if (current_char(lexer) == '\'' && peek_char(lexer, 1) == '\'') {
                        break;
                    }
                    advance(lexer);
                }
                
                size_t len = lexer->pos - start;
                
                /* [新增] 在原始字符串中检测 C 风格反斜杠转义序列和 ' / ' 模式 */
                {
                    char *raw_check = malloc(len + 1);
                    strncpy(raw_check, &lexer->input[start], len);
                    raw_check[len] = '\0';
                    if (strike_detect_c_escape(raw_check, lexer->line, lexer->column)) {
                        free(raw_check);
                        exit(COMPILER_STRIKE_CODE);
                    }
                    if (strike_detect_slash_separator(raw_check, lexer->line, lexer->column)) {
                        free(raw_check);
                        exit(COMPILER_STRIKE_CODE);
                    }
                    free(raw_check);
                }
                
                char *str = malloc(len + 1);
                strncpy(str, &lexer->input[start], len);
                str[len] = '\0';
                
                add_token(lexer, TK_STRING, str);
                free(str);
                
                if (current_char(lexer) == '\'') advance(lexer);
                if (current_char(lexer) == '\'') advance(lexer);
                continue;
            }

            /* 降级回落：正常的单字符字面量或 Tick 逻辑 */
            int is_char = 0;
            if (lexer->pos + 2 < lexer->length && lexer->input[lexer->pos + 2] == '\'') {
                is_char = 1;
            } else if (lexer->pos + 4 < lexer->length &&
                       lexer->input[lexer->pos + 1] == '&' &&
                       lexer->input[lexer->pos + 2] == '^' &&
                       lexer->input[lexer->pos + 4] == '\'') {
                is_char = 1;
            }
            
            if (is_char) {
                /* 单引号字符串 'char' */
                advance(lexer);
                size_t start = lexer->pos;
                
                while (current_char(lexer) && current_char(lexer) != '\'') {
                    if (current_char(lexer) == '&' && peek_char(lexer, 1) == '^') {
                        advance(lexer);
                        advance(lexer);
                    }
                    advance(lexer);
                }
                
                size_t len = lexer->pos - start;
                
                /* [新增] 在单引号字符串中检测 C 风格反斜杠转义序列和 ' / ' 模式 */
                {
                    char *raw_check = malloc(len + 1);
                    strncpy(raw_check, &lexer->input[start], len);
                    raw_check[len] = '\0';
                    if (strike_detect_c_escape(raw_check, lexer->line, lexer->column)) {
                        free(raw_check);
                        exit(COMPILER_STRIKE_CODE);
                    }
                    if (strike_detect_slash_separator(raw_check, lexer->line, lexer->column)) {
                        free(raw_check);
                        exit(COMPILER_STRIKE_CODE);
                    }
                    free(raw_check);
                }
                
                char *str = malloc(len + 1);
                
                /* 反转义 */
                size_t src_idx = start;
                size_t dest_idx = 0;
                while (src_idx < lexer->pos) {
                    if (lexer->input[src_idx] == '&' && src_idx + 1 < lexer->pos && lexer->input[src_idx + 1] == '^') {
                        if (src_idx + 2 < lexer->pos) {
                            char esc = lexer->input[src_idx + 2];
                            if (esc == 'n') {
                                str[dest_idx++] = '\n';
                            } else if (esc == 'r') {
                                str[dest_idx++] = '\r';
                            } else if (esc == 't') {
                                str[dest_idx++] = '\t';
                            } else if (esc == 's') {
                                str[dest_idx++] = ' ';
                            } else {
                                str[dest_idx++] = esc;
                            }
                            src_idx += 3;
                        } else {
                            str[dest_idx++] = '&';
                            str[dest_idx++] = '^';
                            src_idx += 2;
                        }
                    } else {
                        str[dest_idx++] = lexer->input[src_idx++];
                    }
                }
                str[dest_idx] = '\0';
                
                add_token(lexer, TK_STRING, str);
                free(str);
                
                if (current_char(lexer) == '\'') advance(lexer);
            } else {
                advance(lexer);
                add_token(lexer, TK_TICK, "'");
            }
        }
        else if (isalpha(c) || c == '_') {
            int start = lexer->pos;
            
            while (isalnum(current_char(lexer)) || current_char(lexer) == '_' ||
                   current_char(lexer) == '/' || current_char(lexer) == '-') {
                advance(lexer);
            }
            
            int len = lexer->pos - start;
            char *ident = malloc(len + 1);
            strncpy(ident, &lexer->input[start], len);
            ident[len] = '\0';
            
            /* [任务实现-04] 检测标识符中的下划线罢工 */
            if (strike_detect_underscore_identifier(ident, lexer->line,
                                                     lexer->column)) {
                free(ident);
                exit(COMPILER_STRIKE_CODE);
            }

            if (strike_detect_asm_keyword(ident, lexer->line, lexer->column)) {
                lexer_error(lexer, "Inline asm is forbidden; use the hardware layer instead");
                free(ident);
                exit(COMPILER_STRIKE_CODE);
            }
            
            TokenType type = check_keyword(ident);
            add_token(lexer, type, ident);
            free(ident);
        }
        else if (c == '<') {
            if (next == '<') {  /* Left Shift / <<= */
                advance(lexer); advance(lexer);
                if (current_char(lexer) == '=') {
                    advance(lexer);
                    add_token(lexer, TK_LSHIFT_ASSIGN, "<<=");
                } else {
                    add_token(lexer, TK_LSHIFT, "<<");
                }
            } else if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_LE, "<=");
            } else {
                advance(lexer);
                add_token(lexer, TK_LT, "<");
            }
        }
        else if (c == '>') {
            if (next == '>') {  /* Right Shift / >>= */
                advance(lexer); advance(lexer);
                if (current_char(lexer) == '=') {
                    advance(lexer);
                    add_token(lexer, TK_RSHIFT_ASSIGN, ">>=");
                } else {
                    add_token(lexer, TK_RSHIFT, ">>");
                }
            } else if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_GE, ">=");
            } else {
                advance(lexer);
                add_token(lexer, TK_GT, ">");
            }
        }
        else if (c == '+') {
            if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_PLUS_ASSIGN, "+=");
            } else {
                advance(lexer);
                add_token(lexer, TK_PLUS, "+");
            }
        }
        else if (c == '-') {
            if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_MINUS_ASSIGN, "-=");
            } else if (next == '>') {
                /* [任务实现-02] 检测箭头操作符罢工 */
                strike_detect_arrow("->", lexer->line, lexer->column);
                advance(lexer); advance(lexer);
                add_token(lexer, TK_ARROW, "->");
            } else {
                advance(lexer);
                add_token(lexer, TK_MINUS, "-");
            }
        }
        else if (c == '*') {
            if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_STAR_ASSIGN, "*=");
            } else {
                advance(lexer);
                add_token(lexer, TK_STAR, "*");
            }
        }
        else if (c == '/') {
            if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_SLASH_ASSIGN, "/=");
            } else {
                advance(lexer);
                add_token(lexer, TK_SLASH, "/");
            }
        }
        else if (((unsigned char)c) == 0xC3 && ((unsigned char)next) == 0xB7) {
            /* UTF-8 '÷' (U+00F7), required arithmetic division operator.
             * '÷=' is the compound assignment form; `÷/` and `÷` remain distinct. */
            advance(lexer);
            advance(lexer);
            if (current_char(lexer) == '=') {
                advance(lexer);
                add_token(lexer, TK_DIVIDE_ASSIGN, "÷=");
            } else {
                add_token(lexer, TK_DIVIDE, "÷");
            }
        }
        else if (c == '\\') {
            /* 反斜杠用于成员访问和枚举情况 */
            advance(lexer);
            add_token(lexer, TK_BACKSLASH, "\\");
        }
        else if (c == '%') {
            if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_PERCENT_ASSIGN, "%=");
            } else {
                advance(lexer);
                add_token(lexer, TK_PERCENT, "%");
            }
        }
        else if (c == '=') {
            if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_EQ, "==");
            } else if (next == '>') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_FAT_ARROW, "=>");
            } else {
                advance(lexer);
                add_token(lexer, TK_ASSIGN, "=");
            }
        }
        else if (c == '!') {
            if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_NE, "!=");
            } else {
                advance(lexer);
                add_token(lexer, TK_EXCLAIM, "!");  // 修改为 TK_EXCLAIM 用于强制解包操作
            }
        }
        else if (c == '&') {
            if (next == '&') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_AND, "&&");
            } else if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_AMPERSAND_ASSIGN, "&=");
            } else {
                advance(lexer);
                add_token(lexer, TK_AMPERSAND, "&");
            }
        }
        else if (c == '|') {
            if (next == '|') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_OR, "||");
            } else if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_PIPE_ASSIGN, "|=");
            } else {
                advance(lexer);
                add_token(lexer, TK_PIPE, "|");
            }
        }
        else if (c == '^') {
            if (next == '=') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_CARET_ASSIGN, "^=");
            } else {
                advance(lexer);
                add_token(lexer, TK_CARET, "^");
            }
        }
        else if (c == '~') {
            advance(lexer);
            add_token(lexer, TK_TILDE, "~");
        }
        else if (c == '.') {
            if (next == '.' && peek_char(lexer, 2) == '.') {
                advance(lexer); advance(lexer); advance(lexer);
                add_token(lexer, TK_RANGE3, "...");
            } else if (next == '.' && peek_char(lexer, 2) == '<') {
                // ..< exclusive range
                advance(lexer); advance(lexer); advance(lexer);
                add_token(lexer, TK_RANGE_EXCLUSIVE, "..<");
            } else if (next == '.') {
                advance(lexer); advance(lexer);
                add_token(lexer, TK_RANGE, "..");
            } else {
                /* [任务实现-01] 检测单独点号罢工 - 点号用于访问成员 */
                strike_detect_dot_access(".", lexer->line, lexer->column, 0);
                advance(lexer);
                add_token(lexer, TK_DOT, ".");
            }
        }
        else if (c == '(') {
            advance(lexer);
            add_token(lexer, TK_LPAREN, "(");
        }
        else if (c == ')') {
            advance(lexer);
            add_token(lexer, TK_RPAREN, ")");
        }
        else if (c == '{') {
            advance(lexer);
            add_token(lexer, TK_LBRACE, "{");
        }
        else if (c == '}') {
            advance(lexer);
            add_token(lexer, TK_RBRACE, "}");
        }
        else if (c == '[') {
            advance(lexer);
            add_token(lexer, TK_LBRACKET, "[");
        }
        else if (c == ']') {
            advance(lexer);
            add_token(lexer, TK_RBRACKET, "]");
        }
        else if (c == ',') {
            advance(lexer);
            add_token(lexer, TK_COMMA, ",");
        }
        else if (c == ':') {
            advance(lexer);
            // 检查 :: 操作符
            if (peek_char(lexer, 0) == ':') {
                advance(lexer);
                add_token(lexer, TK_SCOPE_RESOLUTION, "::");
            } else {
                add_token(lexer, TK_COLON, ":");
            }
        }
        else if (c == ';') {
            advance(lexer);
            add_token(lexer, TK_SEMICOLON, ";");
        }
        else if (c == '?') {
            advance(lexer);
            // 检查 ?? 操作符
            if (peek_char(lexer, 0) == '?') {
                advance(lexer);
                add_token(lexer, TK_NULL_COALESCE, "??");
            } else {
                add_token(lexer, TK_QUESTION, "?");
            }
        }
        else if (c == '@') {
            advance(lexer);
            add_token(lexer, TK_AT, "@");
        }
        else if (c == '$') {
            advance(lexer);
            add_token(lexer, TK_DOLLAR, "$");
        }
        else if (c == '!') {
            advance(lexer);
            add_token(lexer, TK_EXCLAIM, "!");
        }
        else if (c == '\n') {
            advance(lexer);
            add_token(lexer, TK_NEWLINE, "&^n");
        }
        else {
            advance(lexer);
        }
    }
    
    add_token(lexer, TK_EOF, "");
    return lexer->tokens;
}

Lexer* lexer_create(const char *input) {
    Lexer *lexer = malloc(sizeof(Lexer));
    lexer->input = input;
    lexer->length = strlen(input);
    lexer->pos = 0;
    lexer->line = 1;
    lexer->column = 0;
    lexer->token_capacity = 256;
    lexer->tokens = malloc(lexer->token_capacity * sizeof(Token));
    lexer->token_count = 0;
    strcpy(lexer->error, "");        /* 初始化错误缓冲区 */
    lexer->error_count = 0;          /* 初始化错误计数 */
    memset(lexer->errors, 0, sizeof(lexer->errors));  /* 初始化错误历史 */
    return lexer;
}

void lexer_destroy(Lexer *lexer) {
    for (size_t i = 0; i < lexer->token_count; i++) {
        free(lexer->tokens[i].lexeme);
    }
    free(lexer->tokens);
    free(lexer);
}

Token* lexer_tokenize(Lexer *lexer) {
    return lexer_scan_tokens(lexer);
}

const char* lexer_get_error(Lexer *lexer) {
    if (!lexer) return "";
    return lexer->error;  /* 返回最后的错误信息 */
}

void lexer_print_tokens(Token *tokens) {
    for (int i = 0; tokens[i].type != TK_EOF; i++) {
        printf("[%d:%d] Type=%d Lexeme='%s'\n",
               tokens[i].line, tokens[i].column,
               tokens[i].type, tokens[i].lexeme);
    }
    printf("[EOF]\n");
}
