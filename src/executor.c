// исполнитель: обходит дерево команд и реально запускает его (fork/exec/pipe/wait)
#include "executor.h"
#include "redir.h"
#include "builtin.h"
#include "jobs.h"
#include "signals.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int status_to_code(int status) { // переводит статус из waitpid в код возврата по ТЗ
    // обычное завершение — просто берём код из exit/return
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    // завершился из за сигнала. код это 128 + номер сигнала
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1; // на всякий случай
}

// 126/127 по конвенции значат "команда не нашлась/не смогла выполниться" (run_external_noreturn).
// тз: неинтерактивный шелл в этом случае завершается сам а не идет дальше по скрипту
static void check_exec_abort(int code) {
    if (!mysh_interactive && (code == 126 || code == 127)) exit(code);
}

static int
execute_exec(Node *node, char **words, int last_status,
             int merge_stderr) { // exec не форкает, редиректы применяет навсегда без сохранения и восстановления
    (void)last_status; // код возврата exec не зависит от прошлой команды

    fflush(stdout); // всё, что успели напечатать до exec, должно уйти по старому назначению fd 1 а не по новому.
                    // поэтому сбрасываем буфер ДО редиректа
    for (size_t i = 0; i < node->soderzhimoe.simple.count;
         ++i) { // редиректы применяем прямо к живым fd самого шелла (или того процесса где эта команда стоит)
        if (apply_redirection(&node->soderzhimoe.simple.peren[i]) == -1) {
            return 1; // файл не открылся. то что уже применилось раньше остается как есть. это и есть навсегда
        }
    }

    if (merge_stderr) { // |& в конвейере: мердж stderr делаем после явных редиректов команды
        if (dup2(1, 2) == -1) {
            perror("mysh: dup2");
            return 1;
        }
    }

    if (words[1] == NULL) { // голый exec только с редиректами. команду не меняем, редиректы остаются навсегда
        return 0;
    }

    child_reset_signals(); // exec заменяет образ процесса - SIG_IGN пережил бы замену, а новой программе нужен дефолт
    execvp(words[1], &words[1]); // пытаемся заменить образ процесса целиком. если получилось то сюда больше не вернемся
    int exec_errno = errno; // ВАЖНО: запоминаем errno ДО дальнейших вызовов. они сами могут его перезатереть
    fprintf(stderr, "mysh: exec: %s: %s\n", words[1],
            strerror(exec_errno)); // формат по тз: mysh: <команда>: <сообщение по strerror>
    if (exec_errno == ENOENT) { // такого файла/команды вообще нет
        if (!mysh_interactive) exit(127); // неинтерактивный шелл тут завершается сам
        return 127; // команда не найдена
    }
    if (!mysh_interactive) exit(126); // неинтерактивный шелл тут завершается сам
    return 126; // нашлась, но выполнить не смогли
}

static int run_builtin(Node *node, BuiltinFunc fn, char **words, int last_status,
                       int merge_stderr) { // применяет редиректы к builtin без форка, потом возвращает fd назад
    int saved_in = dup(0); // запасная копия fd 0 куда бы он сейчас ни указывал
    int saved_out = dup(1); // запасная копия fd 1
    int saved_err = dup(2); // запасная копия fd 2 - берём всегда, не только при merge_stderr. потому что &>/&>> у самой
                            // команды тоже трогают fd 2

    if (saved_in == -1 || saved_out == -1 ||
        saved_err ==
            -1) { // без запасных копий восстановить fd после builtin не получится - безопаснее не выполнять его вообще
        perror("mysh: dup");
        if (saved_in != -1) close(saved_in);
        if (saved_out != -1) close(saved_out);
        if (saved_err != -1) close(saved_err);
        return 1;
    }

    fflush(stdout); // всё, что успели напечатать раньше и еще лежит в буфере должно уйти по старому назначению fd 1, а
                    // не утечь в файл редиректа. сбрасываем до dup2
    int ok = 1;
    for (size_t i = 0; i < node->soderzhimoe.simple.count; ++i) { // применяем редиректы как для внешней команды
        if (apply_redirection(&node->soderzhimoe.simple.peren[i]) == -1) {
            ok = 0;
            break;
        } // файл не открылся - дальше не продолжаем
    }

    if (ok && merge_stderr) { // |&: мердж stderr делаем после редиректов команды, прямо перед вызовом
        if (dup2(1, 2) == -1) {
            perror("mysh: dup2");
            ok = 0;
        }
    }

    int result = ok ? fn(words, last_status) : 1; // тз: ошибка открытия файла отменяет команду, код возврата 1

    fflush(stdout); // builtin мог напечатать через printf, это лежит в буфере. сбрасываем ДО восстановления fd, иначе
                    // текст уйдет не туда
    if (dup2(saved_in, 0) == -1) perror("mysh: dup2"); // возвращаем старый fd 0 на место
    if (dup2(saved_out, 1) == -1) perror("mysh: dup2"); // возвращаем старый fd 1 на место
    if (dup2(saved_err, 2) == -1)
        perror("mysh: dup2"); // возвращаем старый fd 2 на место. теперь ВСЕГДА, не только при merge_stderr
    close(saved_in); // запасные копии больше не нужны
    close(saved_out);
    close(saved_err);

    return result;
}

// применяет все редиректы simple-узла (и мерджит stderr если нужно) в текущем процессе. не форкает
// вынес отдельно, чтобы не дублировать это в execute_simple и execute_pipeline
static int apply_simple_redirects(Node *node, int merge_stderr) {
    for (size_t i = 0; i < node->soderzhimoe.simple.count; ++i) {
        if (apply_redirection(&node->soderzhimoe.simple.peren[i]) == -1) return -1;
    }
    if (merge_stderr) { // |&: мердж stderr делаем после явных редиректов команды, прямо перед exec
        if (dup2(1, 2) == -1) {
            perror("mysh: dup2");
            return -1;
        }
    }
    return 0;
}

// выполняет внешнюю команду (редиректы + execvp) в текущем процессе, не форкает. не возвращается -
// либо execvp заменяет образ процесса, либо сама вызывает _exit
static void run_external_noreturn(Node *node, int merge_stderr) {
    char **words = node->soderzhimoe.simple.words;

    if (apply_simple_redirects(node, merge_stderr) == -1) _exit(1); // файл не открылся - дальше нечего делать

    execvp(words[0], words); // приняли имя, массив аргументов. заменяет процесс текущими командами. если получилось,
                             // обрывается код тут
    int exec_errno = errno; // запоминаем errno до дальнейших вызовов. они сами могут его перезатереть
    fprintf(stderr, "mysh: %s: %s\n", words[0],
            strerror(exec_errno)); // формат по тз: mysh: <команда>: <сообщение по strerror>
    if (exec_errno == ENOENT) { // такого файла/команды вообще нет
        _exit(127); // команда не найдена
    }
    _exit(126); // нашлась, но выполнить не смогли
}

static void describe_node(const Node *node, char *buf, size_t bufsize, size_t *len); // определена ниже, нужна уже здесь

// Ctrl-Z: кладем задание в таблицу и печатаем Stopped
static int report_stopped(Node *node, pid_t pgid, pid_t *pids, size_t count, int stopsig) {
    char cmdline[256];
    size_t len = 0;
    describe_node(node, cmdline, sizeof(cmdline), &len);
    int id = jobs_add(pgid, pids, count, cmdline);
    if (id != -1) {
        Job *j = jobs_find(id);
        if (j != NULL) j->state = JOB_STOPPED;
        printf("[%d]+ Stopped\t%s\n", id, cmdline);
    }
    return 128 + stopsig;
}

static int execute_simple(Node *node, int last_status,
                          int merge_stderr) { // запускает одну команду САМОСТОЯТЕЛЬНО (не внутри конвейера)
    char **words = node->soderzhimoe.simple.words;

    if (strcmp(words[0], "exec") == 0) { // exec особый случай: мимо builtin-таблицы, никогда не форкает
        return execute_exec(node, words, last_status, merge_stderr);
    }

    BuiltinFunc fn = builtin_lookup(words[0]); // проверка на особенное слово
    if (fn != NULL) {
        return run_builtin(node, fn, words, last_status, merge_stderr); // builtin без форка, но с редиректами
    }

    fflush(stdout); // привычка перед каждым fork
    int job_control =
        mysh_interactive && getpid() == mysh_shell_pid; // терминалом рулим только из самого шелла, не из потомка
    pid_t pid = fork(); // разделили код на два процесса
    if (pid == -1) { // форк не удался - процесс не создался вообще, выполнять нечего
        fprintf(stderr, "mysh: fork: %s\n", strerror(errno));
        return 1;
    }
    if (pid == 0) { // РЕБЕНОК. логика 'применить редиректы и exec' вынесена отдельно -- execute_pipeline вызывает ее
                    // напрямую в своем ребенке без повторного форк
        if (job_control) {
            pid_t me = getpid();
            setpgid(me, me); // своя группа - команда одна и есть все задание
            tcsetpgrp(STDIN_FILENO, me); // SIGTTOU пока не в дефолте - можно
        }
        child_reset_signals(); // сигналы, которые шелл игнорировал/перехватывал, потомку нужны в дефолте
        run_external_noreturn(node, merge_stderr); // никогда не возвращается
    }
    if (job_control) {
        setpgid(pid, pid); // и в родителе - на случай гонки
        tcsetpgrp(STDIN_FILENO, pid); // отдаем ей терминал
    }
    int status; // сюда будем записывать результат ребенка. сюда попадем вообще если это родитель (код выше не
                // выполнился)
    if (mysh_waitpid(pid, &status, WUNTRACED) == -1) { // WUNTRACED - видим и Ctrl-Z, не только завершение
        perror("mysh: waitpid");
        return 1;
    }
    if (job_control) tcsetpgrp(STDIN_FILENO, getpgrp()); // забираем терминал обратно
    if (WIFSTOPPED(status)) return report_stopped(node, pid, &pid, 1, WSTOPSIG(status));
    int code = status_to_code(status); // статус по правилам ТЗ. обычный код или 128+сигнал
    check_exec_abort(code);
    return code;
}

static int execute_and_or(Node *node, int last_status) { // для энд ор
    AndOrData *data = &node->soderzhimoe.and_or;
    int status = execute(data->items[0], last_status); // первая получает статус, который был до всего and_or
    for (size_t i = 1; i < data->count; ++i) {
        TokenType op = data->oper[i - 1];
        if (op == TOKEN_AND_AND && status != 0) continue; // если оператор ИИ и прошлая команда выполнилась - продолжим
        if (op == TOKEN_OR_OR && status == 0)
            continue; // если оператор ИЛИИЛИ и прошлая команда не выполнилась - продолжим
        status = execute(data->items[i],
                         status); // если все прошло - то обновляем статус с результатом следующей выполненной команды
    }
    return status; // в конце вернем результат последней выполненной команды
}

// дописывает s в buf (с учетом уже записанного len), не вылезая за bufsize. нужна для describe_node
static void describe_append(char *buf, size_t bufsize, size_t *len, const char *s) {
    size_t n = strlen(s);
    if (*len + 1 >= bufsize) return; // некуда писать
    size_t room = bufsize - 1 - *len;
    if (n > room) n = room;
    memcpy(buf + *len, s, n);
    *len += n;
    buf[*len] = '\0';
}

// просто заново собирает читаемую строку команды, рекурсивно обходя дерево
static void describe_node(const Node *node, char *buf, size_t bufsize, size_t *len) {
    switch (node->type) {
        case NODE_SIMPLE:
            for (size_t i = 0; node->soderzhimoe.simple.words[i] != NULL; i++) {
                if (i > 0) describe_append(buf, bufsize, len, " ");
                describe_append(buf, bufsize, len, node->soderzhimoe.simple.words[i]);
            }
            break;
        case NODE_SUBSHELL:
            describe_append(buf, bufsize, len, "(");
            describe_node(node->soderzhimoe.subshell.body, buf, bufsize, len);
            describe_append(buf, bufsize, len, ")");
            break;
        case NODE_PIPELINE:
            for (size_t i = 0; i < node->soderzhimoe.pipeline.count; i++) {
                if (i > 0)
                    describe_append(buf, bufsize, len,
                                    node->soderzhimoe.pipeline.oper[i - 1] == TOKEN_PIPE_AND ? " |& " : " | ");
                describe_node(node->soderzhimoe.pipeline.items[i], buf, bufsize, len);
            }
            break;
        case NODE_AND_OR:
            for (size_t i = 0; i < node->soderzhimoe.and_or.count; i++) {
                if (i > 0)
                    describe_append(buf, bufsize, len,
                                    node->soderzhimoe.and_or.oper[i - 1] == TOKEN_AND_AND ? " && " : " || ");
                describe_node(node->soderzhimoe.and_or.items[i], buf, bufsize, len);
            }
            break;
        case NODE_LIST: // сюда не попадаем (элемент списка сам NODE_LIST не бывает), но на всякий случай
            for (size_t i = 0; i < node->soderzhimoe.list.count; i++) {
                if (i > 0) describe_append(buf, bufsize, len, "; ");
                describe_node(node->soderzhimoe.list.items[i], buf, bufsize, len);
            }
            break;
    }
}

// функция отвечает за запуск одного элемента списка в фоне (то, что стоит перед &)
static void launch_background(Node *node, int last_status) {
    char cmdline[256];
    size_t len = 0;
    describe_node(node, cmdline, sizeof(cmdline), &len);

    fflush(stdout); // привычка перед каждым fork
    pid_t pid = fork();
    if (pid == -1) {
        fprintf(stderr, "mysh: fork: %s\n", strerror(errno));
        return;
    }

    if (pid == 0) { // РЕБЕНОК выполняет этот элемент списка целиком как обычно, синхронно
        setpgid(0, 0); // своя группа процессов. на случай если родитель не успеет первым
        child_reset_signals(); // сигналы, которые шелл игнорировал/перехватывал, потомку нужны в дефолте
        int status = execute(node, last_status);
        _exit(status);
    }

    setpgid(pid, pid); // и в родителе тоже. защита от гонки "кто первый setpgid вызовет"
    int id =
        jobs_add(pid, &pid, 1, cmdline); // для таблицы заданий это один процесс, даже если внутри node свой конвейер
    if (id != -1) {
        printf("[%d] %d\n", id, (int)pid); // по тз фоновый запуск сразу печатает номер задания и pid
    }
}

static int execute_list(Node *node, int last_status) {
    ListData *data = &node->soderzhimoe.list;
    int status = last_status; // первая команда списка получает статус, который был до всего списка
    for (size_t i = 0; i < data->count; ++i) {
        if (data->razdelit[i] == '&') { // этот элемент в фон. статус не ждём и не трогаем
            launch_background(data->items[i], status);
        } else {
            status = execute(data->items[i], status); // команды выполняются одна за другой
        }
    }
    return status;
}

// выполняет тело subshell (редиректы скобки + сам body) в текущем процессе. не форкает
static int run_subshell_body(Node *node, int last_status, int merge_stderr) {
    SubshellData *data = &node->soderzhimoe.subshell;
    for (size_t i = 0; i < data->count; ++i) { // редиректы стоящие после скобок
        if (apply_redirection(&data->peren[i]) == -1) return 1;
    }
    if (merge_stderr) { // |&: мердж stderr делаем после редиректов скобки, один раз на весь subshell целиком
        if (dup2(1, 2) == -1) {
            perror("mysh: dup2");
            return 1;
        }
    }
    return execute(data->body, last_status); // body это NODE_LIST
}

static int execute_subshell(Node *node, int last_status,
                            int merge_stderr) { // запускает subshell САМОСТОЯТЕЛЬНО (не внутри конвейера)
    fflush(stdout); // привычка перед каждым fork
    int job_control =
        mysh_interactive && getpid() == mysh_shell_pid; // терминалом рулим только из самого шелла, не из потомка
    pid_t pid = fork();

    if (pid == -1) { // форк не удался - subshell выполнить не получится
        fprintf(stderr, "mysh: fork: %s\n", strerror(errno));
        return 1;
    }

    if (pid == 0) { // РЕБЕНОК. целиком изолированная копия шелла для всего, что в скобках
        if (job_control) {
            pid_t me = getpid();
            setpgid(me, me); // своя группа - subshell один и есть всё задание
            tcsetpgrp(STDIN_FILENO, me); // SIGTTOU пока не в дефолте - можно
        }
        child_reset_signals(); // сигналы, которые шелл игнорировал/перехватывал, потомку нужны в дефолте
        int status = run_subshell_body(node, last_status, merge_stderr);
        _exit(status); // _exit, не exit - та же причина, что и в execute_pipeline (не трогать унаследованный stdin
                       // родителя)
    }

    if (job_control) {
        setpgid(pid, pid); // и в родителе - на случай гонки
        tcsetpgrp(STDIN_FILENO, pid); // отдаем ему терминал
    }
    int status; // родитель ждет
    if (mysh_waitpid(pid, &status, WUNTRACED) == -1) { // WUNTRACED - видим и Ctrl-Z, не только завершение
        perror("mysh: waitpid");
        return 1;
    }
    if (job_control) tcsetpgrp(STDIN_FILENO, getpgrp()); // забираем терминал обратно
    if (WIFSTOPPED(status)) return report_stopped(node, pid, &pid, 1, WSTOPSIG(status));
    int code = status_to_code(status); // статус по правилам ТЗ. обычный код или 128+сигнал
    check_exec_abort(code);
    return code;
}

static int execute_pipeline(Node *node, int last_status) {
    PipelineData *data = &node->soderzhimoe.pipeline;
    if (data->count == 1)
        return execute(data->items[0],
                       last_status); // нет ни одного пайпа это просто одна команда, незачем возиться с трубами
    pid_t *pids = malloc(data->count * sizeof(pid_t)); // тут запомним всех детей, чтобы потом подождать каждого
    int prev_read = -1; // труба от предыдущей команды, из которой читает текущая. -1 = я первый
    int launch_failed =
        0; // если pipe/fork где то не удался. дальше по конвейеру не запускаем, но уже созданных детей все равно ждем
    int job_control =
        mysh_interactive && getpid() == mysh_shell_pid; // терминалом рулим только из самого шелла, не из потомка
    pid_t job_pgid = 0; // группа конвейера = pid первого сегмента. 0 - пока не знаем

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
            if (has_next) {
                close(fds[0]);
                close(fds[1]);
            } // труба создана, но пользоваться ей некому
            if (prev_read != -1) close(prev_read);
            pids[i] = -1;
            launch_failed = 1;
            break;
        }

        if (pid == 0) { // РЕБЕНОК
            if (job_control) {
                pid_t me = getpid();
                pid_t my_pgid = (job_pgid == 0) ? me : job_pgid; // первый - сам себе группа, остальные - к ней
                setpgid(me, my_pgid);
                tcsetpgrp(STDIN_FILENO, my_pgid); // SIGTTOU пока не в дефолте - можно
            }
            child_reset_signals(); // сигналы, которые шелл игнорировал/перехватывал, потомку нужны в дефолте
            if (prev_read != -1) { // если не первый
                if (dup2(prev_read, 0) == -1) {
                    perror("mysh: dup2");
                    _exit(1);
                } // вход из трубы предыдущей команды
                close(prev_read);
            }
            if (has_next) {
                close(fds[0]); // читающий конец трубы не нужен. я только пишу в неё
                if (dup2(fds[1], 1) == -1) {
                    perror("mysh: dup2");
                    _exit(1);
                } // выход в трубу, которую прочитает следующая команда
                close(fds[1]);
            }

            int merge_this =
                has_next &&
                (data->oper[i] ==
                 TOKEN_PIPE_AND); // стоял перед "|&" значит мерджим и свой stderr туда куда сейчас смотрит stdout
            Node *seg = data->items[i]; // по грамматике pipeline тут только NODE_SIMPLE или NODE_SUBSHELL

            // зовем "тело без форка" напрямую
            if (seg->type == NODE_SIMPLE) {
                char **seg_words = seg->soderzhimoe.simple.words;
                if (strcmp(seg_words[0], "exec") == 0) {
                    _exit(execute_exec(seg, seg_words, last_status, merge_this));
                }
                BuiltinFunc seg_fn = builtin_lookup(seg_words[0]);
                if (seg_fn != NULL) {
                    _exit(run_builtin(seg, seg_fn, seg_words, last_status, merge_this));
                }
                run_external_noreturn(seg, merge_this); // execvp или _exit внутри. сюда не возвращаемся
            } else if (seg->type == NODE_SUBSHELL) {
                _exit(run_subshell_body(seg, last_status, merge_this));
            } else {
                _exit(execute(seg, last_status)); // по грамматике сюда не попадаем, но на всякий случай
            }
        }

        // РОДИТЕЛЬ
        pids[i] = pid; // запомнили ID только что созданного ребенка в массив с индексом i
        if (job_control) {
            if (job_pgid == 0) job_pgid = pid; // первый ребенок и есть вся группа
            setpgid(pid, job_pgid); // и в родителе - на случай гонки
            tcsetpgrp(STDIN_FILENO, job_pgid); // отдаем терминал всему конвейеру
        }
        if (prev_read != -1) { // если не первый
            close(prev_read); // родителю эта труба не нужна. он не передаст данные
        }
        if (has_next) {
            close(fds[1]); // родитель не пишет, закрываем пишущий конец у себя
            prev_read = fds[0]; // читающий конец запомним, он станет prev_read для след итерации
        }
    }

    // ЦИКЛ ЗАКОНЧИЛСЯ (возможно досрочно, если launch_failed)
    int final_status =
        launch_failed ? 1 : 0; // код возврата последней команды. last_status занято параметром поэтому назвал иначе
    int any_stopped = 0, stop_signal = 0; // Ctrl-Z стопорит всю группу сразу - просто запомним факт
    for (size_t i = 0; i < data->count; i++) {
        if (pids[i] == -1) break; // дальше процессы не запускались вообще - ждать нечего (malloc не зануляет память)
        int status;
        if (mysh_waitpid(pids[i], &status, WUNTRACED) == -1) { // WUNTRACED - видим и Ctrl-Z, не только завершение
            perror("mysh: waitpid");
            continue; // status не трогаем. просто не используем его для final_status в этой итерации
        }
        if (WIFSTOPPED(status)) { // остановлен, не завершен - код не считаем
            any_stopped = 1;
            stop_signal = WSTOPSIG(status);
            continue;
        }
        int code = status_to_code(status); // код этого сегмента конвейера
        check_exec_abort(code);
        if (!launch_failed && i == data->count - 1) { // код возврата конвейера это код возврата последней команды, но
                                                      // только если весь конвейер запустился
            final_status = code;
        }
    }

    if (job_control) tcsetpgrp(STDIN_FILENO, getpgrp()); // забираем терминал обратно

    if (any_stopped) {
        int ret = report_stopped(node, job_pgid, pids, data->count, stop_signal);
        free(pids);
        return ret;
    }

    free(pids);
    return final_status;
}

int execute(Node *node, int last_status) {
    if (node->type == NODE_SIMPLE) return execute_simple(node, last_status, 0);
    if (node->type == NODE_AND_OR) return execute_and_or(node, last_status);
    if (node->type == NODE_LIST) return execute_list(node, last_status);
    if (node->type == NODE_PIPELINE) return execute_pipeline(node, last_status);
    if (node->type == NODE_SUBSHELL) return execute_subshell(node, last_status, 0);

    fprintf(stderr, "mysh: этот тип узла пока не умеем выполнять\n");
    return 1;
}