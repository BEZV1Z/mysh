#include "lexer.h"
#include "parser.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *type_name(TokenType t) // имя типа токена для вывода
{
    switch (t) {
    case TOKEN_WORD: return "WORD";
    case TOKEN_PIPE: return "PIPE";
    case TOKEN_AND: return "AND";
    case TOKEN_SEMI: return "SEMI";
    case TOKEN_AND_AND: return "AND_AND";
    case TOKEN_OR_OR: return "OR_OR";
    case TOKEN_LPAREN: return "LPAREN";
    case TOKEN_RPAREN: return "RPAREN";
    case TOKEN_LESS: return "LESS";
    case TOKEN_GREAT: return "GREAT";
    case TOKEN_DGREAT: return "DGREAT";
    case TOKEN_EOF: return "EOF";
    case TOKEN_ERROR: return "ERROR";
    }
    return "?";
}

static void dump(const char *line) // прогоняет одну строку через лексер и печатает все её токены
{
    printf("== %s ==\n", line);
    Lexer lx;
    lexer_init(&lx, line);
    for (;;) {
        Token t = lexer_next(&lx);
        if (t.type == TOKEN_WORD) {
            printf("  WORD(%s)\n", t.text);
        } else {
            printf("  %s\n", type_name(t.type));
        }
        int done = (t.type == TOKEN_EOF || t.type == TOKEN_ERROR);
        lexer_free_token(&t);
        if (done) break;
    }
}

static void dump_tree(const char *line) // прогоняет строку через парсер и печатает дерево
{
    printf("-- дерево --\n");
    Parser p;
    parser_init(&p, line);
    Node *tree = parser_parse(&p);
    node_print(tree, 0);
    node_free(tree);
}

static char *read_line(FILE *stream) // читает строку любой длины через getline
{
    char *buf = NULL;
    size_t cap = 0;

    if (getline(&buf, &cap, stream) == -1) {
        free(buf);
        return NULL; // конец ввода
    }

    buf[strcspn(buf, "\n")] = '\0'; // срезаем перевод строки
    return buf;
}

static void run_interactively(void) // читает строки любой длины с stdin, дампит токены и дерево каждой
{
    printf("vvedi stroku:\n");

    char *line;
    while ((line = read_line(stdin)) != NULL) {
        dump(line);
        dump_tree(line);
        free(line);
    }
}

int main(void)
{
    run_interactively();
    return 0;
}