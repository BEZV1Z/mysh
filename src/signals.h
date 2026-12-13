#ifndef MYSH_SIGNALS_H
#define MYSH_SIGNALS_H

#include <signal.h>
#include <sys/types.h>

extern volatile sig_atomic_t mysh_sigint_received; // ставит обработчик SIGINT, читает главный цикл (редактор строки)
extern pid_t mysh_shell_pid; // pid самого шелла (не форкнутого потомка). ставится один раз в shell_init_signals
extern int
    mysh_interactive; // 1 если стандартный ввод - терминал. ставится один раз в main, читают executor.c и builtin.c

void shell_init_signals(
    void); // ставит шелл главным над терминалом и настраивает сигналы. зовем один раз при старте в интерактивном режиме
void child_reset_signals(
    void); // возвращает сигналы в дефолт. зовем в КАЖДОМ forked потомке сразу после fork, до всего остального

pid_t mysh_waitpid(pid_t pid, int *status, int options); // waitpid, который сам повторяется, если его прервал сигнал

#endif