#ifndef MYSH_LEXER_H
#define MYSH_LEXER_H
#include <stddef.h>

typedef enum {
    TOKEN_WORD,       // слово: имя команды, аргумент, имя файла
    TOKEN_PIPE,       // |
    TOKEN_PIPE_AND,   // |&
    TOKEN_AND,        // &
    TOKEN_SEMI,       // ;
    TOKEN_AND_AND,    // &&
    TOKEN_OR_OR,      // ||
    TOKEN_LPAREN,     // (
    TOKEN_RPAREN,     // )
    TOKEN_LESS,       // <
    TOKEN_RDWR,       // <>
    TOKEN_GREAT,      // >
    TOKEN_DGREAT,     // >>
    TOKEN_AND_GREAT,  // &>
    TOKEN_AND_DGREAT, // &>>
    TOKEN_NEWLINE,    // перевод строки вне кавычек. разделитель списка как ';'
    TOKEN_EOF,        // конец строки достигнут корректно
    TOKEN_ERROR       // ошибка лексера (например, незакрытая кавычка)
} TokenType;

typedef struct { // то что лескер вернет наружу
    TokenType type;
    char *text;
} Token;

typedef struct { // где мы щас находимся в строке
    const char *line; // указатель на саму строку которую разбираем целиком
    size_t pos; // на каком символе щас
    int incomplete; // уперлись в конец буфера внутри кавычки или экранирования - не хватает еще одной строки
} Lexer;

void lexer_init(Lexer *lx, const char *line);
Token lexer_next(Lexer *lx);
void lexer_free_token(Token *tok);

#endif