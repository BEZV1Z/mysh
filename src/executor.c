#include "executor.h"
#include "redir.h"
#include "builtin.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int status_to_code(int status){ // переводит статус из waitpid в код возврата по ТЗ
    //обычное завершение — просто берём код из exit/return
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    //завершился из за сигнала. код это 128 + номер сигнала
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1; //на всякий случай
}

static int execute_exec(Node *node, char **words, int last_status, int merge_stderr){ // exec не форкает, редиректы применяет навсегда без сохранения и восстановления
    (void)last_status; // код возврата exec не зависит от прошлой команды

    fflush(stdout); // всё, что успели напечатать до exec, должно уйти по старому назначению fd 1 а не по новому. поэтому сбрасываем буфер ДО редиректа
    for (size_t i = 0; i < node->soderzhimoe.simple.count; ++i) { // редиректы применяем прямо к живым fd самого шелла (или того процесса где эта команда стоит)
        if (apply_redirection(&node->soderzhimoe.simple.peren[i]) == -1) {
            return 1; // файл не открылся. то что уже применилось раньше остается как есть. это и есть навсегда
        }
    }

    if (merge_stderr) { // |& в конвейере: мердж stderr делаем после явных редиректов команды
        if (dup2(1, 2) == -1) { perror("mysh: dup2"); return 1; }
    }

    if (words[1] == NULL) { // голый exec только с редиректами. команду не меняем, редиректы остаются навсегда
        return 0;
    }

    execvp(words[1], &words[1]); // пытаемся заменить образ процесса целиком. если получилось то сюда больше не вернемся
    int exec_errno = errno; // ВАЖНО: запоминаем errno ДО дальнейших вызовов. они сами могут его перезатереть
    fprintf(stderr, "mysh: exec: %s: %s\n", words[1], strerror(exec_errno)); // формат по тз: mysh: <команда>: <сообщение по strerror>
    if (exec_errno == ENOENT) { // такого файла/команды вообще нет
        return 127; // команда не найдена
    }
    return 126; // нашлась, но выполнить не смогли
}

static int run_builtin(Node *node, BuiltinFunc fn, char **words, int last_status, int merge_stderr){ // применяет редиректы к builtin без форка, потом возвращает fd назад
    int saved_in = dup(0); //запасная копия fd 0 куда бы он сейчас ни указывал
    int saved_out = dup(1); //запасная копия fd 1
    int saved_err = merge_stderr ? dup(2) : -1; //запасная копия fd 2 - нужна только если будем её подменять (|& в конвейере)

    if (saved_in == -1 || saved_out == -1 || (merge_stderr && saved_err == -1)) { // без запасных копий восстановить fd после builtin не получится - безопаснее не выполнять его вообще
        perror("mysh: dup");
        if (saved_in != -1) close(saved_in);
        if (saved_out != -1) close(saved_out);
        if (saved_err != -1) close(saved_err);
        return 1;
    }

    fflush(stdout); // всё, что успели напечатать раньше и еще лежит в буфере должно уйти по старому назначению fd 1, а не утечь в файл редиректа. сбрасываем до dup2
    int ok = 1;
    for (size_t i = 0; i < node->soderzhimoe.simple.count; ++i) { // применяем редиректы как для внешней команды
        if (apply_redirection(&node->soderzhimoe.simple.peren[i]) == -1){ ok = 0; break;} // файл не открылся - дальше не продолжаем
    }

    if (ok && merge_stderr){ // |&: мердж stderr делаем после редиректов команды, прямо перед вызовом
        if (dup2(1, 2) == -1) { perror("mysh: dup2"); ok = 0; }
    }

    int result = ok ? fn(words, last_status) : 1; // тз: ошибка открытия файла отменяет команду, код возврата 1

    fflush(stdout); // builtin мог напечатать через printf, это лежит в буфере. сбрасываем ДО восстановления fd, иначе текст уйдет не туда
    if (dup2(saved_in, 0) == -1) perror("mysh: dup2"); // возвращаем старый fd 0 на место
    if (dup2(saved_out, 1) == -1) perror("mysh: dup2"); // возвращаем старый fd 1 на место
    close(saved_in); // запасные копии больше не нужны
    close(saved_out);
    if (merge_stderr) {
        if (dup2(saved_err, 2) == -1) perror("mysh: dup2"); // возвращаем старый fd 2 на место
        close(saved_err);
    }

    return result;
}

static int execute_simple(Node *node, int last_status, int merge_stderr){// форкает и запускает одну внешнюю команду
    char **words = node->soderzhimoe.simple.words;

    if (strcmp(words[0], "exec") == 0) { // exec особый случай: мимо builtin-таблицы, никогда не форкает
        return execute_exec(node, words, last_status, merge_stderr);
    }

    BuiltinFunc fn = builtin_lookup(words[0]); //проверка на особенное слово
    if (fn != NULL) {
        return run_builtin(node, fn, words, last_status, merge_stderr); // builtin без форка, но с редиректами
    }

    pid_t pid = fork(); // разделили код на два процесса
    if (pid == -1) { // форк не удался - процесс не создался вообще, выполнять нечего
        fprintf(stderr, "mysh: fork: %s\n", strerror(errno));
        return 1;
    }
    if (pid == 0) { // если щас в ребенке
        for(size_t i = 0; i < node->soderzhimoe.simple.count; ++i){ // тут просто разбираем редиректы все что есть
            int r;
            r = apply_redirection(&node->soderzhimoe.simple.peren[i]);
            if (r == -1) _exit(1); //смысла выполнять дальше нету если ошибка выходит (например файл не открылся)
        }
        if (merge_stderr) { // |&: мердж stderr делаем после редиректов команды, прямо перед exec
            if (dup2(1, 2) == -1) { perror("mysh: dup2"); _exit(1); }
        }
        execvp(words[0], words); // приняли имя, массив аргументов. заменяет процесс текущими командами. если получилось, обрывается код тут
        int exec_errno = errno; // запоминаем errno до дальнейших вызовов. они сами могут его перезатереть
        fprintf(stderr, "mysh: %s: %s\n", words[0], strerror(exec_errno)); // формат по тз: mysh: <команда>: <сообщение по strerror>
        if (exec_errno == ENOENT) { // такого файла/команды вообще нет
            _exit(127); // команда не найдена
        }
        _exit(126); // нашлась, но выполнить не смогли
    }
    int status; // сюда будем записывать результат ребенка. сюда попадем вообще если это родитель (код выше не выполнился)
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
        if (i + 1 < data->count && data->razdelit[i] == '&') fprintf(stderr, "mysh:(&) пока не умеем выполнять\n"); // ПОЗЖЕ НАПИСАТЬ ДЛЯ АМПЕРСАНТА ВЫПОЛНЕНИЕ ФОНОМ (ждет модуль jobs)
    }
    return status;
}

static int execute_subshell(Node *node, int last_status, int merge_stderr){
    SubshellData *data = &node->soderzhimoe.subshell;
    fflush(stdout); // привычка перед каждым fork
    pid_t pid = fork();

    if (pid == -1) { // форк не удался - subshell выполнить не получится
        fprintf(stderr, "mysh: fork: %s\n", strerror(errno));
        return 1;
    }

    if (pid == 0) { // РЕБЕНОК. целиком изолированная копия шелла для всего, что в скобках
        for (size_t i = 0; i < data->count; ++i) { // редиректы, стоящие после скобок
            int r = apply_redirection(&data->peren[i]);
            if (r == -1) _exit(1);
        }
        if (merge_stderr) { // |&: мердж stderr делаем после редиректов скобки, один раз на весь subshell целиком
            if (dup2(1, 2) == -1) { perror("mysh: dup2"); _exit(1); }
        }
        int status = execute(data->body, last_status); // body это NODE_LIST
        _exit(status); // _exit, не exit - та же причина, что и в execute_pipeline (не трогать унаследованный stdin родителя)
    }

    int status; // родитель ждет
    waitpid(pid, &status, 0);
    return status_to_code(status); // статус по правилам ТЗ. обычный код или 128+сигнал
}

static int execute_ex(Node *node, int last_status, int merge_stderr); // нужен раньше execute_pipeline, которая его вызывает

static int execute_pipeline(Node *node, int last_status){
    PipelineData *data = &node->soderzhimoe.pipeline;
    if (data->count == 1) return execute(data->items[0], last_status);// нет ни одного пайпа это просто одна команда, незачем возиться с трубами
    pid_t *pids = malloc(data->count * sizeof(pid_t)); // тут запомним всех детей, чтобы потом подождать каждого
    int prev_read = -1; // труба от предыдущей команды, из которой читает текущая. -1 = я первый
    int launch_failed = 0; // если pipe/fork где то не удался. дальше по конвейеру не запускаем, но уже созданных детей все равно ждем

    for (size_t i = 0; i < data->count; i++) {
        int fds[2];
        int has_next = (i + 1 < data->count); // есть ли команда после этой
        if (has_next) { // если далее есть  команда, то создадим трубу
            if (pipe(fds) == -1) { // тз: результат каждого системного вызова проверяется
                fprintf(stderr, "mysh: pipe: %s\n", strerror(errno));
                if (prev_read != -1) close(prev_read);
                pids[i] = -1; // этот и все последующие слоты не запускались вообще
                launch_failed = 1;
                break;
            }
        }
        fflush(stdout); // сбрсоили буфер
        pid_t pid = fork();

        if (pid == -1) { // форк не удался - эта команда (и все, что после нее) не запустится
            fprintf(stderr, "mysh: fork: %s\n", strerror(errno));
            if (has_next) { close(fds[0]); close(fds[1]); } // труба создана, но пользоваться ей некому
            if (prev_read != -1) close(prev_read);
            pids[i] = -1;
            launch_failed = 1;
            break;
        }

        if (pid == 0){ // РЕБЕНОК
            if (prev_read != -1) { // если не первый
                if (dup2(prev_read, 0) == -1) { perror("mysh: dup2"); _exit(1); } // вход из трубы предыдущей команды
                close(prev_read);
            }
            if (has_next) {
                close(fds[0]); // читающий конец трубы не нужен. я только пишу в неё
                if (dup2(fds[1], 1) == -1) { perror("mysh: dup2"); _exit(1); } // выход в трубу, которую прочитает следующая команда
                close(fds[1]);
            }

            // этот сегмент конвейера стоял перед "|&", а не перед "|"? тогда его stderr после
            // собственных редиректов тоже нужно отправить туда же, куда сейчас смотрит stdout
            int merge_this = has_next && (data->oper[i] == TOKEN_PIPE_AND);
            int status = execute_ex(data->items[i], last_status, merge_this); // команда или subshell (так требует грамматика pipeline)
            _exit(status);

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

    // ЦИКЛ ЗАКОНЧИЛСЯ (возможно досрочно, если launch_failed)
    int final_status = launch_failed ? 1 : 0; // код возврата последней команды. last_status занято параметром поэтому назвал иначе
    for (size_t i = 0; i < data->count; i++) {
        if (pids[i] == -1) break; // дальше процессы не запускались вообще - ждать нечего (malloc не зануляет память)
        int status;
        waitpid(pids[i], &status, 0);
        if (!launch_failed && i == data->count - 1) { // код возврата конвейера это код возврата последней команды, но только если весь конвейер запустился
            final_status = status_to_code(status);
        }
    }

    free(pids);
    return final_status;
}
}

static int execute_ex(Node *node, int last_status, int merge_stderr){ // как execute(), но умеет передать merge_stderr (нужно только внутри конвейера, его элементам)
    if (node->type == NODE_SIMPLE) return execute_simple(node, last_status, merge_stderr);
    if (node->type == NODE_SUBSHELL) return execute_subshell(node, last_status, merge_stderr);
    return execute(node, last_status); // по грамматике pipeline сюда не попадаем (там только simple и subshell), но на всякий случай
}

int execute(Node *node, int last_status){
    if(node->type == NODE_SIMPLE) return execute_simple(node, last_status, 0);
    if(node->type == NODE_AND_OR) return execute_and_or(node, last_status);
    if(node->type == NODE_LIST) return execute_list(node, last_status);
    if(node->type == NODE_PIPELINE) return execute_pipeline(node, last_status);
    if(node->type == NODE_SUBSHELL) return execute_subshell(node, last_status, 0);

    fprintf(stderr, "mysh: этот тип узла пока не умеем выполнять\n");
    return 1;
}