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
    int id; // номер задания типа "[1]". Переиспользуется
    pid_t pgid; // id группы процессов этого задания
    pid_t *pids; // список отдельных pid всех процессов в этом задании
    size_t pids_count; // колво
    JobState state;
    char *cmdline; // текст команды как ввёл пользователь (для jobs)
    unsigned long seq; // растет всегда, не переиспользуется. нужен чтобы найти "+"/"-" задание
} Job;

void jobs_init(void); // готовит таблицу к работе. вызываем один раз при старте шелла

// кладет новое задание в таблицу и возвращает его номер (id)
int jobs_add(pid_t pgid, pid_t *pids, size_t pids_count, const char *cmdline);

Job *jobs_find(int id); // найти задание по номеру
void jobs_remove(int id); // убрать задание из таблицы целиком
void jobs_update(void); // проверяет через waitpid не остановился или ожил ли кто-то из фоновых
Job *jobs_list(size_t *out_count); // отдает список всех занятых заданий
void jobs_shutdown(void); // освобождает память всех занятых заданий. вызовем один раз перех выходом из шелла

Job *jobs_current(void); // текущее задание ("+") - последнее тронутое
Job *jobs_previous(void); // предыдущее задание ("-")
void jobs_touch(int id); // отметить задание как последнее тронутое (стало текущим)

#endif