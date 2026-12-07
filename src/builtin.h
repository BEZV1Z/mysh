#ifndef MYSH_BUILTIN_H
#define MYSH_BUILTIN_H

typedef int (*BuiltinFunc)(char **words, int last_status); // указатель на функцию. принимает char **words и код возврата прошлой команды. возвращает int
BuiltinFunc builtin_lookup(const char *name);// получит имя команды, вернет либо указатель на нужную функцию, либо NULL если это не builtin

#endif