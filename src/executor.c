#include "executor.h"
#include "redir.h"
#include "builtin.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static int status_to_code(int status){ // переводит статус из waitpid в код возврата по ТЗ
    //обычное завершение — просто берём код из exit/return
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    //завершился из за сигнала. код это 128 + номер сигнала
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1; //на всякий случай
}

static int run_builtin(Node *node, BuiltinFunc fn, char **words, int last_status){ // применяет редиректы к builtin без форка, потом возвращает fd назад
    int saved_in = dup(0); //запасная копия fd 0 куда бы он сейчас ни указывал
    int saved_out = dup(1); //запасная копия fd 1

    int ok = 1;
    for (size_t i = 0; i < node->soderzhimoe.simple.count; ++i) { // применяем редиректы как для внешней команды
        if (apply_redirection(&node->soderzhimoe.simple.peren[i]) == -1) { ok = 0; break; } // файл не открылся - дальше не продолжаем
    }

    int result = ok ? fn(words, last_status) : 1; // тз: ошибка открытия файла отменяет команду, код возврата 1

    fflush(stdout); // builtin мог напечатать через printf, это лежит в буфере. сбрасываем ДО восстановления fd, иначе текст уйдет не туда
    dup2(saved_in, 0); // возвращаем старый fd 0 на место
    dup2(saved_out, 1); // возвращаем старый fd 1 на место
    close(saved_in); // запасные копии больше не нужны
    close(saved_out);

    return result;
}

static int execute_simple(Node *node, int last_status){// форкает и запускает одну внешнюю команду
    char **words = node->soderzhimoe.simple.words;

    BuiltinFunc fn = builtin_lookup(words[0]); //проверка на особенное слово
    if (fn != NULL) {
        return run_builtin(node, fn, words, last_status); // builtin без форка, но с редиректами
    }

    pid_t pid = fork(); // разделили код на два процесса
    if (pid == 0) { // если щас в ребенке
        for(size_t i = 0; i < node->soderzhimoe.simple.count; ++i){ // тут просто разбираем редиректы все что есть
            int r;
            r = apply_redirection(&node->soderzhimoe.simple.peren[i]);
            if (r == -1) _exit(1); //смысла выполнять дальше нету если ошибка выходит (например файл не открылся)
        }
        execvp(words[0], words); // приняли имя, массив аргументов. Заменяет процесс текущими командами. Если получилось, обрывается код тут
        int exec_errno = errno; // ВАЖНО: запоминаем errno ДО perror — perror сам делает вызовы, которые errno перезатирают
        perror("mysh: execvp"); // если не получилось выполнить, то продолжается отсюда
        if (exec_errno == ENOENT) { // такого файла/команды вообще нет
            _exit(127); // команда не найдена
        }
        _exit(126); // нашлась, но выполнить не смогли
    }
    int status; // сюда будем записывать результат ребенка. Сюда попадем вообще если это родитель (код выше не выполнился)
    waitpid(pid, &status, 0); // будем ждать пока ребенок с указанным pid не закончится
    return status_to_code(status); // статус по правилам ТЗ. обычный код или 128+сигнал
}

static int execute_and_or(Node *node, int last_status){ // для энд ор
    AndOrData *data = &node->soderzhimoe.and_or;
    int status = execute(data->items[0], last_status); // первая получает статус, который был до всего and_or
    for(size_t i = 1; i < data->count; ++i){
        TokenType op = data->oper[i - 1];
        if (op == TOKEN_AND_AND && status != 0) continue; // если оператор ИИ и прошлая команда выполнилась - продолжим
        if (op == TOKEN_OR_OR && status == 0) continue; // если оператор ИЛИИЛИ и прошлая команда не выполнилась - продолжим
        status = execute(data->items[i], status); // если все прошло - то обновляем статус с результатом следующей выполненной команды
    }
    return status; // в конце вернем результат последней выполненной команды
}

static int execute_list(Node *node, int last_status){
    ListData *data = &node->soderzhimoe.list;
    int status = last_status; // первая команда списка получает статус, который был до всего списка
    for(size_t i = 0; i < data->count; ++i){
        status = execute(data->items[i], status); // команды выполняются одна за другой
        if (i + 1 < data->count && data->razdelit[i] == '&') fprintf(stderr, "mysh:(&) пока не умеем выполнять\n"); // ПОЗЖЕ НАПИСАТЬ ДЛЯ АМПЕРСАНТА ВЫПОЛНЕНИЕ ФОНОМ
    }
    return status;
}

static int execute_pipeline(Node *node, int last_status)
{
    PipelineData *data = &node->soderzhimoe.pipeline;
    if (data->count == 1) return execute(data->items[0], last_status);// нет ни одного пайпа это просто одна команда, незачем возиться с трубами
    pid_t *pids = malloc(data->count * sizeof(pid_t)); // тут запомним всех детей, чтобы потом подождать каждого
    int prev_read = -1; // труба от предыдущей команды, из которой читает текущая. -1 = я первый

    for (size_t i = 0; i < data->count; i++) {
        int fds[2];
        int has_next = (i + 1 < data->count); // есть ли команда после этой
        if (has_next) { // если далее есть  команда, то создадим трубу
            pipe(fds); // труба между этой командой и следующей
        }
        fflush(stdout); // сбрсоили буфер
        pid_t pid = fork();

        if (pid == 0){ // РЕБЕНОК
            if (prev_read != -1) { // если не первый
                dup2(prev_read, 0); // вход из трубы предыдущей команды
                close(prev_read);
            }
            if (has_next) {
                close(fds[0]); // читающий конец трубы не нужен. я только пишу в неё
                dup2(fds[1], 1); // выход в трубу, которую прочитает следующая команда
                close(fds[1]);
            }

            int status = execute(data->items[i], last_status); // просто рекурсивно выполняем этот узел как обычно
            exit(status);
        }

        // РОДИТЕЛЬ
        pids[i] = pid; // запомнили ID только что созданного ребенка в массив с индексом i
        if (prev_read != -1){ // если не первый
            close(prev_read); // родителю эта труба не нужна. он не передаст данные
        }
        if (has_next) {
            close(fds[1]); // родитель не пишет, закрываем пишущий конец у себя
            prev_read = fds[0]; // читающий конец запомним, он станет prev_read для след итерации
        }
    }

    // ЦИКЛ ЗАКОНЧИЛСЯ
    int final_status = 0; // код возврата последней команды. last_status занято параметром поэтому назвал иначе
    for (size_t i = 0; i < data->count; i++) {
        int status;
        waitpid(pids[i], &status, 0);
        if (i == data->count - 1) { // код возврата конвейера это код возврата последней команды
            final_status = status_to_code(status);
        }
    }

    free(pids);
    return final_status;
}

static int execute_subshell(Node *node, int last_status){
    SubshellData *data = &node->soderzhimoe.subshell;
    fflush(stdout); // привычка перед каждым fork
    pid_t pid = fork();

    if (pid == 0) { // РЕБЕНОК. целиком изолированная копия шелла для всего, что в скобках
        for (size_t i = 0; i < data->count; ++i) { // редиректы, стоящие после скобок
            int r = apply_redirection(&data->peren[i]);
            if (r == -1) _exit(1);
        }
        int status = execute(data->body, last_status); // body это NODE_LIST. разбирается само что внутри скобок
        exit(status);
    }

    int status; // родитель ждет
    waitpid(pid, &status, 0);
    return status_to_code(status); // статус по правилам ТЗ. обычный код или 128+сигнал
}

int execute(Node *node, int last_status){
    if(node->type == NODE_SIMPLE) return execute_simple(node, last_status);
    if(node->type == NODE_AND_OR) return execute_and_or(node, last_status);
    if(node->type == NODE_LIST) return execute_list(node, last_status);
    if(node->type == NODE_PIPELINE) return execute_pipeline(node, last_status);
    if(node->type == NODE_SUBSHELL) return execute_subshell(node, last_status);

    fprintf(stderr, "mysh: этот тип узла пока не умеем выполнять\n");
    return 1;
}