#include "builtin.h"
#include "jobs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int builtin_cd(char **words, int last_status) // cd команда
{
    (void)last_status; // код возврата cd не зависит от прошлой команды

    const char *target = words[1]; // второе слово команды это куда переходим. например "cd /tmp" это "/tmp"

    if (target == NULL) { // а если написали просто cd без аргумента
        target = getenv("HOME"); // тогда идем домой. берём путь из переменной окружения HOME
        if (target == NULL) {
            fprintf(stderr, "mysh: cd: переменная HOME не задана\n");
            return 1;
        }
    }

    if (chdir(target) != 0) { // пытаемся реально перейти. chdir меняет директорию ЭТОГО процесса
        fprintf(stderr, "mysh: cd: %s: %s\n", target, strerror(errno)); // формат по тз: сообщение системного вызова через strerror
        return 1;
    }

    return 0;
}

static int builtin_pwd(char **words, int last_status) // pwd команда. печатает текущую директорию
{
    (void)words; // опций у pwd по тз нет, лишние слова просто не смотрим
    (void)last_status;

    size_t cap = 256;
    char *buf = malloc(cap);

    while (getcwd(buf, cap) == NULL) { // если буфер мал, getcwd вернет NULL и errno == ERANGE
        if (errno != ERANGE) { // ошибка не в размере буфера, растить дальше смысла нет
            perror("mysh: pwd");
            free(buf);
            return 1;
        }
        cap *= 2; // не хватило места. растим буфер вдвое и пробуем снова
        buf = realloc(buf, cap);
    }

    printf("%s\n", buf);
    free(buf);
    return 0;
}

static int builtin_echo(char **words, int last_status) // echo команда
{
    (void)last_status;

    size_t i = 1; // words[0] это само слово echo, аргументы начинаются с 1
    int newline = 1; // печатать перевод строки в конце или нет ПО ТЗ

    if (words[i] != NULL && strcmp(words[i], "-n") == 0) { // единственная опция по тз
        newline = 0;
        i++;
    }

    int first = 1; // нужен чтобы перед самым первым аргументом не печатать лишний пробел
    for (; words[i] != NULL; i++) {
        if (!first) printf(" ");
        printf("%s", words[i]); // печатаем слово как есть, escape-последовательности не разбираем
        first = 0;
    }

    if (newline) printf("\n");
    return 0;
}

static int builtin_umask(char **words, int last_status) // umask команда, выставляет или печатает маску прав по умолчанию
{
    (void)last_status;

    if (words[1] == NULL) { // без аргумента - просто показать текущую маску
        mode_t old = umask(0);// umask меняет маску и возвращает старую - другого способа её узнать нет
        umask(old);// поэтому сразу возвращаем её назад, как будто и не трогали
        printf("%04o\n", old);//печатаем в привычном восьмеричном виде, например 0022
        return 0;
    }

    char *end;
    long val = strtol(words[1], &end, 8); // маска всегда восьмеричная 
    if (*end != '\0' || val < 0 || val > 0777) { // после числа должен быть конец строки, иначе это не чистое восьмеричное число
        fprintf(stderr, "mysh: umask: %s: некорректная маска\n", words[1]);
        return 1;
    }

    umask((mode_t)val);
    return 0;
}

static int builtin_jobs(char **words, int last_status) // jobs команда, печатает все фоновые задания
{
    (void)words; // аргументов по тз не принимает
    (void)last_status;

    jobs_update(); // обновляем статусы перед печатью, чтобы не показать уже умершее задание
    size_t count;
    Job *list = jobs_list(&count);

    for (size_t i = 0; i < count; i++) {
        const char *state = (list[i].state == JOB_STOPPED) ? "Stopped" : "Running"; // Done сюда не долетает. jobs_update сам убирает завершенные
        printf("[%d]+ %s\t%s\n", list[i].id, state, list[i].cmdline);
    }
    return 0;
}

static int builtin_help(char **words, int last_status) // help команда, список встроенных команд
{
    (void)words;
    (void)last_status;

    printf("встроенные команды:\n");
    printf("  cd [каталог]      - сменить текущую директорию\n");
    printf("  pwd               - показать текущую директорию\n");
    printf("  echo [-n] ...     - напечатать аргументы\n");
    printf("  exec [команда ...]- заменить процесс шелла командой (без аргументов - применить редиректы навсегда)\n");
    printf("  umask [маска]     - показать или выставить маску прав по умолчанию\n");
    printf("  jobs              - показать список фоновых заданий\n");
    printf("  help              - показать этот список\n");
    printf("  exit [код]        - выйти из интерпретатора\n");
    return 0;
}

static int builtin_exit(char **words, int last_status) // exit команда
{
    int code;
    if (words[1] != NULL) { // код передали явно, например "exit 5"
        code = atoi(words[1]); // конвертация слов в инт
    } else {
        code = last_status; // код не передали. берем код той команды, что выполнилась перед exit
    }

    if (code < 0) code = 0; // тз требует обрезать код в границы 0-255
    if (code > 255) code = 255;

    exit(code);
}

typedef struct { // завел таблицу имя-команда
    const char *name; //имя команды как его пишет пользователь
    BuiltinFunc fn; //функция, которая её выполнит
} BuiltinEntry;

static const BuiltinEntry builtins[] = {
    {"cd",    builtin_cd},
    {"pwd",   builtin_pwd},
    {"echo",  builtin_echo},
    {"umask", builtin_umask},
    {"jobs",  builtin_jobs},
    {"help",  builtin_help},
    {"exit",  builtin_exit},
};

BuiltinFunc builtin_lookup(const char *name){
    size_t count = sizeof(builtins) / sizeof(builtins[0]); // сколько элементов в массиве builtins

    for (size_t i = 0; i < count; i++) {
        if (strcmp(name, builtins[i].name) == 0) { // сравниваем две строки. совпали целиком
            return builtins[i].fn;
        }
    }
    return NULL; // прошли весь массив, совпадения не нашли. это не builtin
}