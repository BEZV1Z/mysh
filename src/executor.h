#ifndef MYSH_EXECUTOR_H
#define MYSH_EXECUTOR_H

#include "parser.h"

int execute(Node *node, int last_status); // выполняет узел дерева, возвращает код возврата. last_status код команды,
                                          // что выполнилась прямо перед этим узлом

#endif