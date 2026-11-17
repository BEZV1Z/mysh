#ifndef MYSH_BUILTIN_H
#define MYSH_BUILTIN_H

typedef int (*BuiltinFunc)(char **words); // указатель на функцию, которая принимает char **words и возвращает int
BuiltinFunc builtin_lookup(const char *name);// получит имя команды, вернет либо указатель на нужную функцию, либо NULL если это не builtin

#endif 