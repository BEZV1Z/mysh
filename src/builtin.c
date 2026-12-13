// встроенные команды: cd, pwd, echo, umask, jobs, fg, bg, kill, wait, disown, help, exit
#include "builtin.h"
#include "jobs.h"
#include "signals.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int builtin_cd(char **words, int last_status) // cd команда
{
    (void)last_status; // код возврата cd не зависит от прошлой команды

    if (words[1] != NULL && words[2] != NULL) { // лишний аргумент
        fprintf(stderr, "mysh: cd: слишком много аргументов\n");
        return 1;
    }

    const char *target = words[1]; // второе слово команды это куда переходим. например "cd /tmp" это "/tmp"

    if (target == NULL) { // а если написали просто cd без аргумента
        target = getenv("HOME"); // тогда идем домой. берём путь из переменной окружения HOME
        if (target == NULL) {
            fprintf(stderr, "mysh: cd: переменная HOME не задана\n");
            return 1;
        }
    }

    if (chdir(target) != 0) { // пытаемся реально перейти. chdir меняет директорию ЭТОГО процесса
        fprintf(stderr, "mysh: cd: %s: %s\n", target,
                strerror(errno)); // формат по тз: сообщение системного вызова через strerror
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

static int builtin_umask(char **words,
                         int last_status) // umask команда, выставляет или печатает маску прав по умолчанию
{
    (void)last_status;

    if (words[1] == NULL) { // без аргумента - просто показать текущую маску
        mode_t old = umask(0); // umask меняет маску и возвращает старую - другого способа её узнать нет
        umask(old); // поэтому сразу возвращаем её назад, как будто и не трогали
        printf("%04o\n", old); // печатаем в привычном восьмеричном виде, например 0022
        return 0;
    }

    char *end;
    long val = strtol(words[1], &end, 8); // маска всегда восьмеричная
    if (*end != '\0' || val < 0 ||
        val > 0777) { // после числа должен быть конец строки, иначе это не чистое восьмеричное число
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
    Job *cur = jobs_current(); // для маркера "+"
    Job *prev = jobs_previous(); // для маркера "-"

    for (size_t i = 0; i < count; i++) {
        const char *state = (list[i].state == JOB_STOPPED)
                                ? "Stopped"
                                : "Running"; // Done сюда не долетает. jobs_update сам убирает завершенные
        char marker = ' ';
        if (cur != NULL && list[i].id == cur->id)
            marker = '+';
        else if (prev != NULL && list[i].id == prev->id)
            marker = '-';
        printf("[%d]%c %s\t%s\n", list[i].id, marker, state, list[i].cmdline);
    }
    return 0;
}

static int status_to_code(int status) { // тот же расчет, что и в executor.c
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

// находит задание по спецификатору: "%2"/"2", "%+"/"+", "%-"/"-". без аргумента - текущее задание
static Job *resolve_job_spec(const char *spec) {
    if (spec == NULL) return jobs_current();
    if (spec[0] == '%') spec++; // % необязателен

    if (strcmp(spec, "+") == 0) return jobs_current();
    if (strcmp(spec, "-") == 0) return jobs_previous();

    char *end;
    long id = strtol(spec, &end, 10);
    if (*end != '\0' || id <= 0) return NULL;
    return jobs_find((int)id);
}

static int builtin_fg(char **words, int last_status) { // fg команда, переводит задание на передний план
    (void)last_status;
    if (!isatty(STDIN_FILENO) || getpid() != mysh_shell_pid) { // неинтерактивный режим - управление заданиями отключено
        fprintf(stderr, "mysh: fg: нет управления заданиями\n");
        return 1;
    }
    Job *job = resolve_job_spec(words[1]);
    if (job == NULL) {
        if (words[1] == NULL)
            fprintf(stderr, "mysh: fg: нет текущего задания\n");
        else
            fprintf(stderr, "mysh: fg: %s: нет такого задания\n", words[1]);
        return 1;
    }
    jobs_touch(job->id); // стало текущим
    printf("%s\n", job->cmdline); // перед ожиданием печатаем команду задания

    pid_t pgid = job->pgid;
    tcsetpgrp(STDIN_FILENO, pgid); // отдаем терминал
    kill(-pgid, SIGCONT); // будим группу, если была остановлена

    int any_stopped = 0, stop_signal = 0, final_status = 0;
    for (size_t i = 0; i < job->pids_count; i++) {
        int status;
        if (mysh_waitpid(job->pids[i], &status, WUNTRACED) == -1) {
            perror("mysh: waitpid");
            continue;
        }
        if (WIFSTOPPED(status)) {
            any_stopped = 1;
            stop_signal = WSTOPSIG(status);
            continue;
        }
        if (i == job->pids_count - 1) final_status = status_to_code(status);
    }

    tcsetpgrp(STDIN_FILENO, getpgrp()); // забираем терминал обратно

    if (any_stopped) {
        job->state = JOB_STOPPED;
        printf("[%d]+ Stopped\t%s\n", job->id, job->cmdline);
        return 128 + stop_signal;
    }

    jobs_remove(job->id); // отработало целиком - больше не нужно
    return final_status;
}

static int builtin_bg(char **words, int last_status) { // bg команда, продолжает остановленное задание в фоне
    (void)last_status;

    if (!isatty(STDIN_FILENO) || getpid() != mysh_shell_pid) { // неинтерактивный режим - управление заданиями отключено
        fprintf(stderr, "mysh: bg: нет управления заданиями\n");
        return 1;
    }

    Job *job = resolve_job_spec(words[1]);
    if (job == NULL) {
        if (words[1] == NULL)
            fprintf(stderr, "mysh: bg: нет текущего задания\n");
        else
            fprintf(stderr, "mysh: bg: %s: нет такого задания\n", words[1]);
        return 1;
    }

    jobs_touch(job->id);
    job->state = JOB_RUNNING;
    kill(-job->pgid, SIGCONT); // будим группу, терминал не трогаем
    printf("[%d]+ %s &\n", job->id, job->cmdline);
    return 0;
}

// переводит имя/номер сигнала в номер. понимает "9", "TERM", "SIGTERM". -1 если не разобрали
static int parse_signal(const char *s) {
    char *end;
    long n = strtol(s, &end, 10);
    if (*end == '\0') return (int)n; // просто число

    if (strncmp(s, "SIG", 3) == 0) s += 3; // префикс sig необязателен

    static const struct {
        const char *name;
        int sig;
    } table[] = {
        {"HUP", SIGHUP},   {"INT", SIGINT},   {"QUIT", SIGQUIT}, {"ILL", SIGILL},   {"TRAP", SIGTRAP},
        {"ABRT", SIGABRT}, {"BUS", SIGBUS},   {"FPE", SIGFPE},   {"KILL", SIGKILL}, {"USR1", SIGUSR1},
        {"SEGV", SIGSEGV}, {"USR2", SIGUSR2}, {"PIPE", SIGPIPE}, {"ALRM", SIGALRM}, {"TERM", SIGTERM},
        {"CHLD", SIGCHLD}, {"CONT", SIGCONT}, {"STOP", SIGSTOP}, {"TSTP", SIGTSTP}, {"TTIN", SIGTTIN},
        {"TTOU", SIGTTOU},
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (strcmp(s, table[i].name) == 0) return table[i].sig;
    }
    return -1;
}

static int builtin_kill(char **words, int last_status) { // kill команда, шлет сигнал процессу или заданию
    (void)last_status;

    int sig = SIGTERM; // дефолт по тз
    size_t i = 1;

    if (words[i] != NULL && strcmp(words[i], "-s") == 0) { // форма "-s СИГНАЛ"
        if (words[i + 1] == NULL) {
            fprintf(stderr, "mysh: kill: -s: нужен сигнал\n");
            return 1;
        }
        sig = parse_signal(words[i + 1]);
        if (sig == -1) {
            fprintf(stderr, "mysh: kill: %s: неизвестный сигнал\n", words[i + 1]);
            return 1;
        }
        i += 2;
    } else if (words[i] != NULL && words[i][0] == '-' && words[i][1] != '\0') { // форма "-СИГНАЛ"
        sig = parse_signal(words[i] + 1);
        if (sig == -1) {
            fprintf(stderr, "mysh: kill: %s: неизвестный сигнал\n", words[i]);
            return 1;
        }
        i += 1;
    }

    if (words[i] == NULL) {
        fprintf(stderr, "mysh: kill: нужна цель\n");
        return 1;
    }

    int ok = 1;
    for (; words[i] != NULL; i++) {
        if (words[i][0] == '%') { // спецификатор задания. шлем всей группе
            Job *job = resolve_job_spec(words[i]);
            if (job == NULL) {
                fprintf(stderr, "mysh: kill: %s: нет такого задания\n", words[i]);
                ok = 0;
                continue;
            }
            if (kill(-job->pgid, sig) == -1) {
                fprintf(stderr, "mysh: kill: %s: %s\n", words[i], strerror(errno));
                ok = 0;
            }
        } else { // голый pid
            char *end;
            long pid = strtol(words[i], &end, 10);
            if (*end != '\0') {
                fprintf(stderr, "mysh: kill: %s: некорректный pid\n", words[i]);
                ok = 0;
                continue;
            }
            if (kill((pid_t)pid, sig) == -1) {
                fprintf(stderr, "mysh: kill: %s: %s\n", words[i], strerror(errno));
                ok = 0;
            }
        }
    }
    return ok ? 0 : 1;
}

static int builtin_wait(char **words, int last_status) { // wait команда. ждет фоновые задания
    (void)last_status;

    if (words[1] == NULL) { // без аргумента - все фоновые задания
        size_t count;
        Job *list = jobs_list(&count); // снимок текущих заданий
        for (size_t i = 0; i < count; i++) {
            for (size_t j = 0; j < list[i].pids_count; j++) {
                int status;
                if (mysh_waitpid(list[i].pids[j], &status, 0) == -1) perror("mysh: waitpid");
            }
        }
        for (size_t i = 0; i < count; i++) jobs_remove(list[i].id); // все отработали - убираем из таблицы
        return 0;
    }

    if (words[1][0] == '%') { // конкретное задание
        Job *job = resolve_job_spec(words[1]);
        if (job == NULL) {
            fprintf(stderr, "mysh: wait: %s: нет такого задания\n", words[1]);
            return 1;
        }
        int id = job->id;
        int final_status = 0;
        for (size_t i = 0; i < job->pids_count; i++) {
            int status;
            if (mysh_waitpid(job->pids[i], &status, 0) == -1) {
                perror("mysh: waitpid");
                continue;
            }
            if (i == job->pids_count - 1) final_status = status_to_code(status);
        }
        jobs_remove(id);
        return final_status;
    }

    char *end; // голый pid
    long pid = strtol(words[1], &end, 10);
    if (*end != '\0' || pid <= 0) {
        fprintf(stderr, "mysh: wait: %s: некорректный pid\n", words[1]);
        return 1;
    }
    int status;
    if (mysh_waitpid((pid_t)pid, &status, 0) == -1) {
        fprintf(stderr, "mysh: wait: %s: %s\n", words[1], strerror(errno));
        return 1;
    }
    return status_to_code(status);
}

static int builtin_disown(char **words, int last_status) // disown команда. убирает задание из таблицы
{
    (void)last_status;

    Job *job = resolve_job_spec(words[1]);
    if (job == NULL) {
        if (words[1] == NULL)
            fprintf(stderr, "mysh: disown: нет текущего задания\n");
        else
            fprintf(stderr, "mysh: disown: %s: нет такого задания\n", words[1]);
        return 1;
    }
    jobs_remove(job->id); // сами процессы продолжают работу, просто больше не наши задания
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
    printf("  fg [%%n]           - перевести задание на передний план\n");
    printf("  bg [%%n]           - продолжить задание в фоне\n");
    printf("  kill [-s сигнал] цель ... - послать сигнал процессу или заданию\n");
    printf("  wait [pid|%%n]     - подождать фоновые задания\n");
    printf("  disown [%%n]       - убрать задание из таблицы заданий\n");
    printf("  help              - показать этот список\n");
    printf("  exit [код]        - выйти из интерпретатора\n");
    return 0;
}

int mysh_exit_or_warn(int code) // общая логика для exit и Ctrl-D
{
    static int warned = 0; // уже предупреждали про остановленные задания?

    jobs_update(); // актуализируем статусы перед проверкой
    size_t count;
    Job *list = jobs_list(&count);

    int any_stopped = 0;
    for (size_t i = 0; i < count; i++) {
        if (list[i].state == JOB_STOPPED) {
            any_stopped = 1;
            break;
        }
    }

    if (any_stopped && !warned) { // первая попытка - только предупреждаем, не выходим
        fprintf(stderr, "mysh: есть остановленные задания\n");
        warned = 1;
        return 1;
    }

    for (size_t i = 0; i < count; i++) { // реально выходим. будим и убиваем все задания
        kill(-list[i].pgid, SIGHUP);
        if (list[i].state == JOB_STOPPED) kill(-list[i].pgid, SIGCONT); // иначе SIGHUP не дойдет, он остановлен
    }

    exit(code);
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

    return mysh_exit_or_warn(code);
}

typedef struct { // завел таблицу имя-команда
    const char *name; // имя команды как его пишет пользователь
    BuiltinFunc fn; // функция, которая её выполнит
} BuiltinEntry;

static const BuiltinEntry builtins[] = {
    {"cd", builtin_cd},     {"pwd", builtin_pwd},       {"echo", builtin_echo}, {"umask", builtin_umask},
    {"jobs", builtin_jobs}, {"fg", builtin_fg},         {"bg", builtin_bg},     {"kill", builtin_kill},
    {"wait", builtin_wait}, {"disown", builtin_disown}, {"help", builtin_help}, {"exit", builtin_exit},
};

BuiltinFunc builtin_lookup(const char *name) {
    size_t count = sizeof(builtins) / sizeof(builtins[0]); // сколько элементов в массиве builtins

    for (size_t i = 0; i < count; i++) {
        if (strcmp(name, builtins[i].name) == 0) { // сравниваем две строки. совпали целиком
            return builtins[i].fn;
        }
    }
    return NULL; // прошли весь массив, совпадения не нашли. это не builtin
}