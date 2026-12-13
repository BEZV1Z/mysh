#include "signals.h"
#include <errno.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

volatile sig_atomic_t mysh_sigint_received = 0; // флаг "пришел Ctrl-C"
pid_t mysh_shell_pid = 0; // pid самого шелла
int mysh_interactive = 0; // 1 если stdin - терминал

static void sigint_handler(int signo) // ловит Ctrl-C
{
    signal(SIGINT, sigint_handler); // signal() после срабатывания сбрасывается - ставим заново
    (void)signo;
    int saved_errno = errno; // не портим errno прерванного кода
    mysh_sigint_received = 1;
    ssize_t wr = write(STDOUT_FILENO, "\n", 1);
    (void)wr; // ошибку вывода в обработчике сигнала все равно не обработать
    errno = saved_errno;
}

void shell_init_signals(void) {
    pid_t pid = getpid();
    mysh_shell_pid = pid; // запомнили себя

    if (setpgid(pid, pid) == -1 && errno != EPERM) {
        perror("mysh: setpgid");
    }
    if (tcsetpgrp(STDIN_FILENO, pid) == -1) { // стали группой переднего плана терминала
        perror("mysh: tcsetpgrp");
    }

    // эти сигналы шелл игнорирует - их ловят задания, а не сам интерпретатор
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);
    signal(SIGTTOU, SIG_IGN); // иначе tcsetpgrp выше остановил бы сам шелл

    signal(SIGINT, sigint_handler); // не игнорируем и не дефолт - свой обработчик
}

void child_reset_signals(void) {
    // возвращаем дефолт - потомку эти сигналы нужны живыми
    signal(SIGQUIT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
    signal(SIGINT, SIG_DFL);
}

pid_t mysh_waitpid(pid_t pid, int *status, int options) {
    pid_t r;
    do {
        r = waitpid(pid, status, options); // если прервано сигналом - просто повторяем вызов
    } while (r == -1 && errno == EINTR);
    return r;
}