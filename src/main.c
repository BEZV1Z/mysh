// главный цикл шелла: режимы запуска (интерактивный, -c, чтение из файла), --dump-tokens/--dump-ast
#include "lexer.h"
#include "parser.h"
#include "executor.h"
#include "builtin.h"
#include "jobs.h"
#include "signals.h"
#include "lineedit.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *read_line(FILE *stream) // читает строку любой длины, сама повторяет при EINTR
{
    char *buf = NULL;
    size_t cap = 0;

    for (;;) {
        errno = 0;
        if (getline(&buf, &cap, stream) == -1) {
            if (errno == EINTR) {
                clearerr(stream);
                continue;
            } // прервано сигналом - это не eof, читаем заново
            free(buf);
            return NULL;
        }
        break;
    }

    buf[strcspn(buf, "\n")] = '\0'; // срезаем перевод строки
    return buf;
}

// минимальный prompt по тз: абсолютный путь текущего каталога + "$ "
static char *build_prompt(void) {
    size_t cap = 256;
    char *cwd = malloc(cap);
    while (getcwd(cwd, cap) == NULL) {
        if (errno != ERANGE) {
            free(cwd);
            return strdup("$ ");
        }
        cap *= 2;
        cwd = realloc(cwd, cap);
    }
    size_t len = strlen(cwd);
    cwd = realloc(cwd, len + 3);
    cwd[len] = '$';
    cwd[len + 1] = ' ';
    cwd[len + 2] = '\0';
    return cwd;
}

static const char *type_name(TokenType t) // имя типа токена для --dump-tokens
{
    switch (t) {
        case TOKEN_WORD:
            return "WORD";
        case TOKEN_PIPE:
            return "PIPE";
        case TOKEN_PIPE_AND:
            return "PIPE_AND";
        case TOKEN_AND:
            return "AND";
        case TOKEN_SEMI:
            return "SEMI";
        case TOKEN_AND_AND:
            return "AND_AND";
        case TOKEN_OR_OR:
            return "OR_OR";
        case TOKEN_LPAREN:
            return "LPAREN";
        case TOKEN_RPAREN:
            return "RPAREN";
        case TOKEN_LESS:
            return "LESS";
        case TOKEN_RDWR:
            return "RDWR";
        case TOKEN_GREAT:
            return "GREAT";
        case TOKEN_DGREAT:
            return "DGREAT";
        case TOKEN_AND_GREAT:
            return "AND_GREAT";
        case TOKEN_AND_DGREAT:
            return "AND_DGREAT";
        case TOKEN_NEWLINE:
            return "NEWLINE";
        case TOKEN_EOF:
            return "EOF";
        case TOKEN_ERROR:
            return "ERROR";
    }
    return "?";
}

static void dump_tokens_line(const char *line) // печатает все лексемы одной строки
{
    Lexer lx;
    lexer_init(&lx, line);
    for (;;) {
        Token t = lexer_next(&lx);
        if (t.type == TOKEN_WORD)
            printf("WORD(%s)\n", t.text);
        else
            printf("%s\n", type_name(t.type));
        int done = (t.type == TOKEN_EOF || t.type == TOKEN_ERROR);
        lexer_free_token(&t);
        if (done) break;
    }
}

static int run_dump_tokens(void) // --dump-tokens: читает stdin построчно, печатает лексемы, выходит
{
    char *line;
    while ((line = read_line(stdin)) != NULL) {
        dump_tokens_line(line);
        free(line);
    }
    return 0;
}

static int run_dump_ast(void) // --dump-ast: читает stdin построчно, печатает дерево, выходит
{
    char *line;
    int last_status = 0;
    while ((line = read_line(stdin)) != NULL) {
        Parser p;
        parser_init(&p, line);
        Node *tree = parser_parse(&p);
        if (tree == NULL) {
            last_status = 2; // синтаксическая ошибка - сообщение уже напечатал парсер
        } else {
            node_print(tree, 0);
            node_free(tree);
        }
        free(line);
    }
    return last_status;
}

// разбирает и исполняет одну строку. last_status нужен команде exit без аргумента
static int run_line(const char *line, int last_status) {
    jobs_update(); // отрапортовать про фоновые задания, которые завершились пока читали ввод

    Parser p;
    parser_init(&p, line);
    Node *tree = parser_parse(&p);
    if (tree == NULL) { // синтаксическая ошибка, диагностику уже напечатал парсер
        if (!mysh_interactive) exit(2); // тз: неинтерактивный режим при синтаксической ошибке завершается с кодом 2
        return 2; // интерактивный получает код 2 и продолжает читать дальше
    }

    int status = execute(tree, last_status);
    node_free(tree);
    return status;
}

// читает еще одну строку для продолжения незаконченной команды.
// в интерактивном режиме - вторичное приглашение "> ", в неинтерактивном - без приглашения
static char *read_continuation_line(void) {
    if (mysh_interactive) return line_edit_read("> ");
    return read_line(stdin);
}

// разбирает и исполняет команду, при необходимости дочитывая еще строки (переносы, кавычки, скобки).
// first_line - в нашем владении, функция сама его освобождает
static int run_command(char *first_line, int last_status) {
    jobs_update();

    char *text = first_line;

    for (;;) {
        Parser p;
        parser_init(&p, text);
        Node *tree = parser_parse(&p);

        if (tree != NULL) {
            int status = execute(tree, last_status);
            node_free(tree);
            free(text);
            return status;
        }

        if (p.incomplete) { // команда еще не дописана - читаем продолжение
            char *more = read_continuation_line();
            if (more == NULL) { // ввод кончился, а команда так и не закрылась - это уже настоящая ошибка
                fprintf(stderr, "mysh: синтаксическая ошибка: неожиданный конец ввода\n");
                free(text);
                if (!mysh_interactive) exit(2);
                return 2;
            }
            size_t len1 = strlen(text), len2 = strlen(more);
            char *joined = malloc(len1 + 1 + len2 + 1);
            memcpy(joined, text, len1);
            joined[len1] = '\n';
            memcpy(joined + len1 + 1, more, len2);
            joined[len1 + 1 + len2] = '\0';
            free(text);
            free(more);
            text = joined;
            continue;
        }

        // настоящая синтаксическая ошибка, диагностику уже напечатал парсер
        free(text);
        if (!mysh_interactive) exit(2);
        return 2;
    }
}

static int run_interactive(void) {
    shell_init_signals();
    int last_status = 0;

    for (;;) {
        char *prompt = build_prompt();
        char *line = line_edit_read(prompt);
        free(prompt);

        if (line == NULL) { // Ctrl-D
            if (mysh_exit_or_warn(last_status) == 1) continue; // только предупредили, не вышли - читаем дальше
            break; // сюда не дойдем - в этой ветке mysh_exit_or_warn сам вызывает exit()
        }

        last_status = run_command(line, last_status);
    }
    return last_status;
}

static int run_noninteractive(void) // ввод из файла или канала (mysh < файл)
{
    int last_status = 0;
    char *line;
    while ((line = read_line(stdin)) != NULL) {
        last_status = run_command(line, last_status);
    }
    return last_status;
}

int main(int argc, char **argv) {
    jobs_init();
    mysh_interactive = isatty(STDIN_FILENO);

    if (argc >= 2 && strcmp(argv[1], "--dump-tokens") == 0) return run_dump_tokens();
    if (argc >= 2 && strcmp(argv[1], "--dump-ast") == 0) return run_dump_ast();

    if (argc >= 3 && strcmp(argv[1], "-c") == 0) { // mysh -c 'команда'
        mysh_interactive = 0; // -c всегда неинтерактивный режим, даже если stdin - терминал
        mysh_shell_pid = getpid();
        int status = run_line(argv[2], 0);
        jobs_shutdown();
        return status;
    }

    mysh_shell_pid = getpid();
    int status = mysh_interactive ? run_interactive() : run_noninteractive();
    jobs_shutdown();
    return status;
}