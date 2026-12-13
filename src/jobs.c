#include "jobs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#define MYSH_MAX_JOBS 64 // фиксированный размер таблицы

typedef struct {
    int used; // 0 = слот свободен, 1 = занят
    Job job; // то что видно наружу
    size_t exited_count; // сколько процессов из этого задания уже реально завершились
} JobSlot;

static JobSlot table[MYSH_MAX_JOBS]; // завели таблицу через массив
static unsigned long next_seq = 1; // счетчик для seq, растет всегда, не переиспользуется

void jobs_init(void) { // обходим все 64 слота и помечаем каждый свободным
    for (size_t i = 0; i < MYSH_MAX_JOBS; i++) {
        table[i].used = 0;
    }
}

void jobs_shutdown(void) { // обходим все слоты, но теперь освобождаем каждый занятый слот
    for (size_t i = 0; i < MYSH_MAX_JOBS; i++) {
        if (table[i].used) {
            free(table[i].job.pids); // список pids
            free(table[i].job.cmdline); // текст команды
            table[i].used = 0;
        }
    }
}

int jobs_add(pid_t pgid, pid_t *pids, size_t pids_count, const char *cmdline) {
    for (size_t i = 0; i < MYSH_MAX_JOBS; i++) {
        if (table[i].used) continue; // ищем первый свободный слот
        table[i].used = 1;
        table[i].exited_count = 0; // заняли и сразу обнулили счетчик умерших процессов
        table[i].job.id = (int)i + 1; // номер задания = индекс слота + 1. (int) т.к. i это size_t, а id это инт
        table[i].job.pgid = pgid;
        table[i].job.pids_count = pids_count; // просто скопировали переданные значения как есть
        table[i].job.pids = malloc(pids_count * sizeof(pid_t)); // своя копия массива pid
        memcpy(table[i].job.pids, pids,
               pids_count * sizeof(pid_t)); // копируем туда содержимое массива, который нам передали
        size_t len = strlen(cmdline); // записали длину строки
        table[i].job.cmdline = malloc(len + 1); // своя копия строки команды
        memcpy(table[i].job.cmdline, cmdline, len + 1); // +1 чтобы записать и '\0'
        table[i].job.state = JOB_RUNNING; // выставили начальное значение
        table[i].job.seq = next_seq++; // новое задание - оно и есть самое свежее ("+")
        return table[i].job.id; // возвращаем номер только что созданного задания
    }

    fprintf(stderr, "mysh: превышено максимальное число фоновых заданий (%d)\n", MYSH_MAX_JOBS);
    return -1;
}

Job *jobs_find(int id) {
    if (id < 1 || id > MYSH_MAX_JOBS) return NULL; // проверили что номер вообще в допустимом диапазоне 1-64
    JobSlot *slot = &table[id - 1]; // иначе берем адрес этого элемента и кладем в локальную переменную-указатель
    if (!slot->used) return NULL; // если НЕ используется (пустой) считать его реальным заданием нельзя и вернем 0
    return &slot->job;
}

void jobs_remove(int id) {
    if (id < 1 || id > MYSH_MAX_JOBS) return;
    JobSlot *slot = &table[id - 1];
    if (!slot->used) return;
    free(slot->job.pids);
    free(slot->job.cmdline); // освободили детей и строку
    slot->used = 0;
}

static JobSlot *find_slot_by_pid(pid_t pid) { // ВНУТРЕННЯЯ ФУНКЦИЯ. Поиск процесса по детям
    for (size_t i = 0; i < MYSH_MAX_JOBS; i++) { // проходимся по всей таблице
        if (!table[i].used) continue; // если процесс НЕ занят следующая итерация
        for (size_t j = 0; j < table[i].job.pids_count; j++) { // проходимся по всем pid
            if (table[i].job.pids[j] == pid) return &table[i]; // нашли совпадение - вернули
        }
    }
    return NULL;
}

void jobs_update(void) {
    int status;
    pid_t pid;

    while ((pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED)) >
           0) { // -1=любой ребенок, whonang = не блокироваться, WUNTRACED и WCONTINUED = сообщать и про остановку и
                // оживление
        JobSlot *slot = find_slot_by_pid(pid);
        if (slot == NULL) continue; // не наше фоновое задание - игнорируем

        if (WIFEXITED(status) ||
            WIFSIGNALED(status)) { // процесс закончился норм или процесс был убит сигналом. без разницы - он закончился
            slot->exited_count++; // увеличиваем счетчик
            if (slot->exited_count < slot->job.pids_count) continue; // в конвейере ещё не все умерли, продолжаем

            printf("[%d]+ Done\t%s\n", slot->job.id, slot->job.cmdline);
            jobs_remove(slot->job.id); // задание целиком отработало - больше в таблице не нужно
        } else if (WIFSTOPPED(status)) {
            slot->job.state = JOB_STOPPED;
            printf("[%d]+ Stopped\t%s\n", slot->job.id, slot->job.cmdline);
        } else if (WIFCONTINUED(status)) {
            slot->job.state = JOB_RUNNING;
        }
    }
}

Job *jobs_list(size_t *out_count) {
    static Job buf[MYSH_MAX_JOBS]; // плотная копия без дыр, только чтобы было удобно отдать наружу
    size_t n = 0;
    for (size_t i = 0; i < MYSH_MAX_JOBS; i++) {
        if (table[i].used) buf[n++] = table[i].job;
    }
    *out_count = n;
    return buf;
}

Job *jobs_current(void) { // ищем максимальный seq среди занятых слотов
    JobSlot *best = NULL;
    for (size_t i = 0; i < MYSH_MAX_JOBS; i++) {
        if (!table[i].used) continue;
        if (best == NULL || table[i].job.seq > best->job.seq) best = &table[i];
    }
    return best ? &best->job : NULL;
}

Job *jobs_previous(void) { // текущее исключаем, среди остальных снова ищем максимальный seq
    Job *cur = jobs_current();
    JobSlot *best = NULL;
    for (size_t i = 0; i < MYSH_MAX_JOBS; i++) {
        if (!table[i].used) continue;
        if (cur != NULL && table[i].job.id == cur->id) continue;
        if (best == NULL || table[i].job.seq > best->job.seq) best = &table[i];
    }
    return best ? &best->job : NULL;
}

void jobs_touch(int id) { // находит задание по номеру через jobs_find, перезаписывает его seq на следующее значение
                          // счётчика next_seq
    Job *j = jobs_find(id);
    if (j != NULL) j->seq = next_seq++; // стало самым свежим - теперь это "+"
}