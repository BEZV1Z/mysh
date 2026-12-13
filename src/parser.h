// парсер: строит дерево команд (AST) из токенов лексера, методом рекурсивного спуска
#ifndef MYSH_PARSER_H
#define MYSH_PARSER_H

#include "lexer.h"
#include <stddef.h>

typedef enum { // виды узлов
    NODE_LIST,
    NODE_AND_OR,
    NODE_PIPELINE,
    NODE_SIMPLE,
    NODE_SUBSHELL
} NodeType;

typedef struct { // в файл или из файла
    TokenType op; // какой именно оператор (<>)
    char *file; // имя файла
} Perenapravlenie;

typedef struct Node Node; // дальше будет структура node

typedef struct {
    Node **items; // массив указателей на дочерние узлы
    char *razdelit; // массив разделителей (символов) между элементами
    size_t count; // количество элементов в списке
} ListData;

typedef struct { // and_or = pipeline , { ("&&"|"||") , pipeline }
    Node **items;
    TokenType *oper; // массив операторов. разделители тут токены, а не символы
    size_t count;
} AndOrData;

typedef struct { // pipeline = command , { ("|"|"|&") , command }
    Node **items;
    TokenType *oper; // массив операторов между командами: | или |&
    size_t count;
} PipelineData;

typedef struct {
    char **words; // массив строк-команд
    Perenapravlenie *peren; // массив перенаправлений
    size_t count; // количество перенаправлений
} SimpleData;

typedef struct {
    Node *body; // вложенный список. Указатель на целое поддерево
    Perenapravlenie *peren;
    size_t count; // количество перенаправлений
} SubshellData;

struct Node { // сам узел дерева
    NodeType type;
    union {
        ListData list;
        AndOrData and_or;
        PipelineData pipeline;
        SimpleData simple;
        SubshellData subshell;
    } soderzhimoe;
};

typedef struct { // типа рабочий стол парсера
    Lexer lx; // держим внутри себя потому что нам надо постоянно указывать на текущий токен
    Token current; // токен под прицелом
    int error; // 0 пока все хорошо, 1 если по дороге встретилась синтаксическая ошибка (ТЗ требует код возврата 2)
    int incomplete; // 1 если команда просто не дописана (висящий оператор, незакрытая скобка/кавычка). не ошибка, нужна
                    // еще строка
} Parser;

void parser_init(Parser *p, const char *line); // готовит парсер к разбору строки
Node *parser_parse(Parser *p); // разбирает строку целиком, возвращает корень дерева
void node_free(Node *node); // освобождает дерево целиком, рекурсивно
void node_print(const Node *node, int depth); // печатает дерево с отступами (для дампа)

#endif // MYSH_PARSER_H