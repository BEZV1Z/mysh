#ifndef MYSH_BUILTIN_H
#define MYSH_BUILTIN_H

typedef int (*BuiltinFunc)(
    char **words,
    int last_status); // указатель на функцию. принимает char **words и код возврата прошлой команды. возвращает int
BuiltinFunc builtin_lookup(
    const char *name); // получит имя команды, вернет либо указатель на нужную функцию, либо NULL если это не builtin

// общая логика для exit и для Ctrl-D: если есть остановленные задания и еще не предупреждали - предупреждает и
// возвращает 1. иначе шлет sighup (sigcont остановленным) всем заданиям и завершает процесс. не возвращается
int mysh_exit_or_warn(int code);

#endif