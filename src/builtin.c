#include "builtin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int builtin_cd(char **words) // cd команда
{
    const char *target = words[1]; // второе слово команды это куда переходим. например "cd /tmp" это "/tmp"

    if (target == NULL) { // а если написали просто cd без аргумента
        target = getenv("HOME"); // тогда идём домой. берём путь из переменной окружения HOME
        if (target == NULL) {
            fprintf(stderr, "mysh: cd: переменная HOME не задана\n");
            return 1;
        }
    }

    if (chdir(target) != 0) { // пытаемся реально перейти. chdir меняет директорию ЭТОГО процесса
        fprintf(stderr, "mysh: cd: не удалось перейти в %s\n", target);
        return 1;
    }

    return 0; 
}

static int builtin_exit(char **words){ // exit команда
    (void)words;
    exit(0);
}

typedef struct { // завел таблицу имя-команда
    const char *name; //имя команды как его пишет пользователь
    BuiltinFunc fn; //функция, которая её выполнит
} BuiltinEntry;

static const BuiltinEntry builtins[] = {{"cd",builtin_cd}, {"exit",builtin_exit},};

BuiltinFunc builtin_lookup(const char *name){
    size_t count = sizeof(builtins) / sizeof(builtins[0]); // сколько элементов в массиве builtins

    for (size_t i = 0; i < count; i++) {
        if (strcmp(name, builtins[i].name) == 0) { // сравниваем две строки. совпали целиком
            return builtins[i].fn;
        }
    }
    return NULL; // прошли весь массив, совпадения не нашли — это не builtin
}
