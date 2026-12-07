#ifndef MYSH_JOBS_H
#define MYSH_JOBS_H

#include <sys/types.h>
#include <stddef.h>

typedef enum { // состояние задания по тз
    JOB_RUNNING,
    JOB_STOPPED,
    JOB_DONE
} JobState;

typedef struct {
    int id;// номер задания типа "[1]". Переиспользуется
    pid_t pgid; // id группы процессов этого задания
    pid_t *pids; // список отдельных pid всех процессов в этом задании
    size_t pids_count; // колво
    JobState state;
    char *cmdline; // текст команды как ввёл пользователь (для jobs)
} Job;

void jobs_init(void); // готовит таблицу к работе. вызываем один раз при старте шелла

// кладет новое задание в таблицу и возвращает его номер (id)
int jobs_add(pid_t pgid, pid_t *pids, size_t pids_count, const char *cmdline);

Job *jobs_find(int id);// найти задание по номеру
void jobs_remove(int id); // убрать задание из таблицы целиком

#endif