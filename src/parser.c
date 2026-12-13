#include "parser.h"
#include <stdio.h>
#include <stdlib.h>

void parser_init(Parser *p, const char *line) // готовит парсер к разбору строки
{
    lexer_init(&p->lx, line);
    p->current = lexer_next(&p->lx); // сразу читаем первый токен
    p->error = 0; // ошибок пока не было
    p->incomplete = 0;
}

static void skip_linebreak(Parser *p) { // linebreak = NEWLINE* - проглатываем все переводы строк подряд
    while (p->current.type == TOKEN_NEWLINE) {
        p->current = lexer_next(&p->lx);
    }
}

static void
syntax_error(Parser *p,
             const char *msg) // сообщает о синтаксической ошибке (печатаем только первую, чтобы не заспамить)
{
    if (!p->error) {
        fprintf(stderr, "mysh: синтаксическая ошибка: %s\n", msg);
    }
    p->error = 1;
}

static char *empty_word(
    void) // заглушка вместо NULL, когда ожидаемого слова не нашлось. чтобы дальше по коду никто не разыменовал NULL
{
    char *s = malloc(1);
    s[0] = '\0';
    return s;
}

void node_free(Node *node) // освобождает дерево целиком (рекурсивно)
{
    if (node == NULL) {
        return;
    }

    switch (node->type) {
        case NODE_LIST:
            for (size_t i = 0; i < node->soderzhimoe.list.count; i++) {
                node_free(node->soderzhimoe.list.items[i]);
            }
            free(node->soderzhimoe.list.items);
            free(node->soderzhimoe.list.razdelit);
            break;
        case NODE_AND_OR:
            for (size_t i = 0; i < node->soderzhimoe.and_or.count; i++) {
                node_free(node->soderzhimoe.and_or.items[i]);
            }
            free(node->soderzhimoe.and_or.items);
            free(node->soderzhimoe.and_or.oper);
            break;
        case NODE_PIPELINE:
            for (size_t i = 0; i < node->soderzhimoe.pipeline.count; i++) {
                node_free(node->soderzhimoe.pipeline.items[i]);
            }
            free(node->soderzhimoe.pipeline.items);
            free(node->soderzhimoe.pipeline.oper);
            break;
        case NODE_SIMPLE:
            for (size_t i = 0; node->soderzhimoe.simple.words[i] != NULL; i++) {
                free(node->soderzhimoe.simple.words[i]);
            }
            free(node->soderzhimoe.simple.words);
            for (size_t i = 0; i < node->soderzhimoe.simple.count; i++) {
                free(node->soderzhimoe.simple.peren[i].file);
            }
            free(node->soderzhimoe.simple.peren);
            break;
        case NODE_SUBSHELL:
            node_free(node->soderzhimoe.subshell.body);
            for (size_t i = 0; i < node->soderzhimoe.subshell.count; i++) {
                free(node->soderzhimoe.subshell.peren[i].file);
            }
            free(node->soderzhimoe.subshell.peren);
            break;
    }

    free(node);
}
// ТЕСТ ПАРСЕРА

static const char *redir_op_str(TokenType op) // строковое представление оператора перенаправления
{
    switch (op) {
        case TOKEN_LESS:
            return "<";
        case TOKEN_GREAT:
            return ">";
        case TOKEN_DGREAT:
            return ">>";
        case TOKEN_RDWR:
            return "<>";
        case TOKEN_AND_GREAT:
            return "&>";
        case TOKEN_AND_DGREAT:
            return "&>>";
        default:
            return "?";
    }
}

static int is_redirect_op(TokenType t) // любой из шести операторов перенаправления
{
    return t == TOKEN_LESS || t == TOKEN_GREAT || t == TOKEN_DGREAT || t == TOKEN_RDWR || t == TOKEN_AND_GREAT ||
           t == TOKEN_AND_DGREAT;
}

static void print_indent(int depth) // печатает отступ по глубине вложенности
{
    for (int i = 0; i < depth; i++) {
        printf("  ");
    }
}

static void print_peren(const Perenapravlenie *peren, size_t count, int depth) // печатает перенаправления узла
{
    for (size_t i = 0; i < count; i++) {
        print_indent(depth);
        printf("redir %s %s\n", redir_op_str(peren[i].op), peren[i].file);
    }
}

void node_print(const Node *node, int depth) // печатает дерево с отступами (для дампа)
{
    if (node == NULL) {
        return;
    }

    print_indent(depth);

    switch (node->type) {
        case NODE_LIST:
            printf("LIST\n");
            for (size_t i = 0; i < node->soderzhimoe.list.count; i++) {
                node_print(node->soderzhimoe.list.items[i], depth + 1);
                if (node->soderzhimoe.list.razdelit[i] != '\0') {
                    print_indent(depth + 1);
                    printf("sep '%c'\n", node->soderzhimoe.list.razdelit[i]);
                }
            }
            break;
        case NODE_AND_OR:
            printf("AND_OR\n");
            for (size_t i = 0; i < node->soderzhimoe.and_or.count; i++) {
                node_print(node->soderzhimoe.and_or.items[i], depth + 1);
                if (i + 1 < node->soderzhimoe.and_or.count) {
                    print_indent(depth + 1);
                    printf("op %s\n", node->soderzhimoe.and_or.oper[i] == TOKEN_AND_AND ? "&&" : "||");
                }
            }
            break;
        case NODE_PIPELINE:
            printf("PIPELINE\n");
            for (size_t i = 0; i < node->soderzhimoe.pipeline.count; i++) {
                node_print(node->soderzhimoe.pipeline.items[i], depth + 1);
                if (i + 1 < node->soderzhimoe.pipeline.count) {
                    print_indent(depth + 1);
                    printf("op %s\n", node->soderzhimoe.pipeline.oper[i] == TOKEN_PIPE_AND ? "|&" : "|");
                }
            }
            break;
        case NODE_SIMPLE:
            printf("SIMPLE:");
            for (size_t i = 0; node->soderzhimoe.simple.words[i] != NULL; i++) {
                printf(" %s", node->soderzhimoe.simple.words[i]);
            }
            printf("\n");
            print_peren(node->soderzhimoe.simple.peren, node->soderzhimoe.simple.count, depth + 1);
            break;
        case NODE_SUBSHELL:
            printf("SUBSHELL\n");
            node_print(node->soderzhimoe.subshell.body, depth + 1);
            print_peren(node->soderzhimoe.subshell.peren, node->soderzhimoe.subshell.count, depth + 1);
            break;
    }
}

// РАБОТА ПАРСЕРА

static Perenapravlenie parse_redirection(Parser *p) { // разбор одного редиректа и имя файла
    TokenType op = p->current.type; // забрали редирект
    p->current = lexer_next(&p->lx); // на следующий

    char *file;
    if (p->current.type == TOKEN_WORD) { // как и должно быть. дальше идет имя файла
        file = p->current.text; // забрали имя файла
        p->current = lexer_next(&p->lx);
    } else if (p->current.type == TOKEN_EOF &&
               !p->error) { // строка кончилась сразу после редиректа - может допишут дальше
        p->incomplete = 1;
        file = empty_word();
    } else { // а тут что-то не то, вместо имени файла другой оператор или конец строки
        syntax_error(p, "после '<', '>' или '>>' ожидалось имя файла");
        file = empty_word(); // заглушка вместо NULL, текущий токен не трогаем. пусть с ним разбирается кто вызвал
                             // parse_redirection
    }

    return (Perenapravlenie){.op = op, .file = file}; // компактно записал запись
}

// растим массив вдвое, когда он заполнен. принимает указатель по значению, возвращает новый
static void *ensure_capacity(void *buf, size_t *cap, size_t count, size_t elem_size) {
    if (count == *cap) {
        *cap *= 2;
        buf = realloc(buf, *cap * elem_size);
    }
    return buf;
}

static Node *parse_simple(Parser *p) { // разбирает одну команду. слова и редиректы в любом порядке
    size_t words_cap = 4, words_count = 0; // взял с запасом капасити
    char **words = malloc(words_cap * sizeof(char *));

    size_t peren_cap = 4, peren_count = 0;
    Perenapravlenie *peren = malloc(peren_cap * sizeof(Perenapravlenie));

    // сначала смотрим если начинается с редиректа
    while (is_redirect_op(p->current.type)) {
        peren = ensure_capacity(peren, &peren_cap, peren_count, sizeof(Perenapravlenie));
        peren[peren_count++] = parse_redirection(p);
    }
    words = ensure_capacity(words, &words_cap, words_count,
                            sizeof(char *)); // теперь имя команды. слово по грамматике обязательно
    if (p->current.type == TOKEN_WORD) {
        words[words_count++] = p->current.text;
        p->current = lexer_next(&p->lx);
    } else if (p->current.type == TOKEN_EOF &&
               !p->error) { // строка кончилась, а имени команды еще не было - например висящий '|' в конце строки
        p->incomplete = 1;
        words[words_count++] = empty_word();
    } else { // команда начинается не со слова (например '| echo hi' или '> file').текущий токен не трогаем, пусть
             // разберется вызывающий (parse_pipeline и тд)
        syntax_error(p, "ожидалось имя команды");
        words[words_count++] = empty_word();
    }

    // дальше в любом порядке
    while (p->current.type == TOKEN_WORD || is_redirect_op(p->current.type)) {
        if (p->current.type == TOKEN_WORD) {
            words = ensure_capacity(words, &words_cap, words_count, sizeof(char *));
            words[words_count++] = p->current.text;
            p->current = lexer_next(&p->lx);
        } else {
            peren = ensure_capacity(peren, &peren_cap, peren_count, sizeof(Perenapravlenie));
            peren[peren_count++] = parse_redirection(p);
        }
    }
    words = ensure_capacity(words, &words_cap, words_count, sizeof(char *));
    words[words_count] = NULL; // для определения конца массива указателей

    Node *node = malloc(sizeof(Node)); // записали в simple и вернули
    node->type = NODE_SIMPLE;
    node->soderzhimoe.simple.words = words;
    node->soderzhimoe.simple.peren = peren;
    node->soderzhimoe.simple.count = peren_count;
    return node;
}

static Node *parse_list(Parser *p); // предварительное объявление

static Node *parse_subshell(Parser *p) // разбираем subshell: "(" , list , ")" , { redirection }
{
    p->current = lexer_next(&p->lx); // съели открывающую скобку
    skip_linebreak(p); // переводы строк сразу после "(" ничего не значат
    Node *body = parse_list(p); // внутри скобок целый list РЕКУРСИЯ

    if (p->current.type == TOKEN_RPAREN) {
        p->current = lexer_next(&p->lx); // съели закрывающую скобку
    } else if (p->current.type == TOKEN_EOF && !p->error) { // скобка пока не закрыта, но строка еще может продолжиться
        p->incomplete = 1;
    } else { // скобку не нашли, значит она не закрыта. текущий токен не трогаем
        syntax_error(p, "ожидалась ')' для закрытия скобки подоболочки");
    }

    size_t peren_cap = 4, peren_count = 0;
    Perenapravlenie *peren = malloc(peren_cap * sizeof(Perenapravlenie));

    while (is_redirect_op(p->current.type)) {
        peren = ensure_capacity(peren, &peren_cap, peren_count, sizeof(Perenapravlenie));
        peren[peren_count++] = parse_redirection(p);
    }

    Node *node = malloc(sizeof(Node));
    node->type = NODE_SUBSHELL;
    node->soderzhimoe.subshell.body = body;
    node->soderzhimoe.subshell.peren = peren;
    node->soderzhimoe.subshell.count = peren_count;
    return node;
}

static Node *parse_command(Parser *p) // command = simple | subshell
{
    if (p->current.type == TOKEN_LPAREN) {
        return parse_subshell(p);
    }
    return parse_simple(p);
}

static Node *
parse_pipeline(Parser *p) { // разбор пайплайна. pipe-op бывает "|" и "|&" (|& ещё заворачивает stderr в трубу)
    size_t items_cap = 4, items_count = 0;
    Node **items = malloc(items_cap * sizeof(Node *));

    size_t oper_cap = 4, oper_count = 0;
    TokenType *oper = malloc(oper_cap * sizeof(TokenType));

    items[items_count++] = parse_command(p); // емкость не проверяем то что сразу
    while (p->current.type == TOKEN_PIPE || p->current.type == TOKEN_PIPE_AND) {
        oper = ensure_capacity(oper, &oper_cap, oper_count, sizeof(TokenType));
        oper[oper_count++] = p->current.type; // запомнили какой именно пайп тут стоял
        p->current = lexer_next(&p->lx); // съели пайпу
        skip_linebreak(p); // перевод строки сразу после "|"/"|&" ничего не значит

        items = ensure_capacity(items, &items_cap, items_count, sizeof(Node *));
        items[items_count++] = parse_command(p); // шаг вперёд
    }

    Node *node = malloc(sizeof(Node));
    node->type = NODE_PIPELINE;
    node->soderzhimoe.pipeline.items = items;
    node->soderzhimoe.pipeline.oper = oper;
    node->soderzhimoe.pipeline.count = items_count;
    return node;
}

static Node *parse_and_or(Parser *p) // разбирает and_or. пайплайн (доп) два пайпа или амперсанта и снова пайп
{
    size_t items_cap = 4, items_count = 0;
    Node **items = malloc(items_cap * sizeof(Node *));

    size_t oper_cap = 4, oper_count = 0; // операторы
    TokenType *oper = malloc(oper_cap * sizeof(TokenType));

    items[items_count++] = parse_pipeline(p); // первый пайплайн

    while (p->current.type == TOKEN_AND_AND || p->current.type == TOKEN_OR_OR) {
        oper = ensure_capacity(oper, &oper_cap, oper_count, sizeof(TokenType));
        oper[oper_count++] = p->current.type; // запомнили какой это оператор
        p->current = lexer_next(&p->lx); // съели
        skip_linebreak(p); // перевод строки сразу после "&&"/"||" ничего не значит

        items = ensure_capacity(items, &items_cap, items_count, sizeof(Node *));
        items[items_count++] = parse_pipeline(p);
    }

    Node *node = malloc(sizeof(Node));
    node->type = NODE_AND_OR;
    node->soderzhimoe.and_or.items = items;
    node->soderzhimoe.and_or.oper = oper;
    node->soderzhimoe.and_or.count = items_count;
    return node;
}

static int starts_and_or(TokenType t) // может ли с этого токена начаться and_or (слово, редирект или скобка)
{
    return t == TOKEN_WORD || is_redirect_op(t) || t == TOKEN_LPAREN;
}

static Node *parse_list(Parser *p) { // разбираем list: and_or , { (";"|"&") , [and_or] }
    size_t items_cap = 4, items_count = 0;
    Node **items = malloc(items_cap * sizeof(Node *));

    size_t razdelit_cap = 4, razdelit_count = 0;
    char *razdelit = malloc(razdelit_cap * sizeof(char));

    items[items_count++] = parse_and_or(p); // первый and_or

    while (p->current.type == TOKEN_SEMI || p->current.type == TOKEN_AND || p->current.type == TOKEN_NEWLINE) {
        char sep = (p->current.type == TOKEN_AND)
                       ? '&'
                       : ';'; // амперсант - фон, semi и перевод строки - просто последовательно
        p->current = lexer_next(&p->lx); // съели разделитель

        razdelit = ensure_capacity(razdelit, &razdelit_cap, razdelit_count, sizeof(char));
        razdelit[razdelit_count++] = sep; // записали разделитель

        if (!starts_and_or(p->current.type)) {
            break; // разделитель был последним
        }

        items = ensure_capacity(items, &items_cap, items_count, sizeof(Node *));
        items[items_count++] = parse_and_or(p); // записали если непоследний
    }

    if (razdelit_count < items_count) { // последний элемент кончился без разделителя после себя
        razdelit = ensure_capacity(razdelit, &razdelit_cap, razdelit_count, sizeof(char));
        razdelit[razdelit_count] = '\0';
    }

    Node *node = malloc(sizeof(Node));
    node->type = NODE_LIST;
    node->soderzhimoe.list.items = items;
    node->soderzhimoe.list.razdelit = razdelit;
    node->soderzhimoe.list.count = items_count;
    return node;
}

Node *parser_parse(Parser *p) { // разбирает строку целиком, возвращает корень дерева
    skip_linebreak(p); // input = linebreak list? - ведущие пустые строки ни на что не влияют
    if (p->current.type ==
        TOKEN_EOF) { // пустая строка, пробелы или один комментарий - это не ошибка, а просто ничего не делать
        Node *empty = malloc(sizeof(Node));
        empty->type = NODE_LIST;
        empty->soderzhimoe.list.items = NULL;
        empty->soderzhimoe.list.razdelit = NULL;
        empty->soderzhimoe.list.count = 0;
        return empty;
    }
    Node *root = parse_list(p);

    if (!p->error &&
        p->lx.incomplete) { // где-то внутри лексер уперся в конец буфера (кавычка/экранирование). нужна еще строка
        p->incomplete = 1;
    }
    // parse_list мог закончиться раньше конца строки (например "echo hi)" - лишняя ')' просто
    // осталась бы текущим токеном и молча игнорировалась). ошибок не было, но мы не на EOF -
    // значит, в конце остался мусор, которого не ждали
    if (!p->error && !p->incomplete && p->current.type != TOKEN_EOF) {
        syntax_error(p, "лишние символы в конце команды");
    }
    if (p->error || p->incomplete) { // при ошибке или незаконченной команде отдаём NULL, а не частично собранное дерево
                                     // с заглушками
        node_free(root);
        lexer_free_token(&p->current); // непотребленный токен тоже может держать память (если это WORD)
        return NULL;
    }
    return root;
}