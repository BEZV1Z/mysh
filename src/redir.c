#include "redir.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int apply_redirection(const Perenapravlenie *r) { // применяет один редирект: open + dup2 + close
    int flags; // с какими флагами открывать файл
    int target; // единственная цель почти у всех операторов
    int target2 = -1; // вторая цель, нужна только &> и &>> (один и тот же открытый файл на оба дескриптора)

    switch (r->op) {
        case TOKEN_LESS:
            flags = O_RDONLY; // файл открываем только на чтение
            target = 0; // stdin
            break;
        case TOKEN_RDWR:
            flags = O_RDWR | O_CREAT; // <> и на чтение и на запись, файл не обнуляем
            target = 0; // stdin
            break;
        case TOKEN_GREAT:
            flags = O_WRONLY | O_CREAT | O_TRUNC; // файл открываем только на чтение / если файла нет, создать / если
                                                  // файл есть, обнулить его перед записью
            target = 1; // stdout
            break;
        case TOKEN_DGREAT:
            flags = O_WRONLY | O_CREAT |
                    O_APPEND; // то же самое, но аппенд писать в конец файла, не стирая то, что там уже было
            target = 1;
            break;
        case TOKEN_AND_GREAT: // &> stdout и stderr одновременно в один файл. файл открывается ОДИН раз
            flags = O_WRONLY | O_CREAT | O_TRUNC;
            target = 1;
            target2 = 2;
            break;
        case TOKEN_AND_DGREAT: // &>> то же самое, но дозапись в конец файла
            flags = O_WRONLY | O_CREAT | O_APPEND;
            target = 1;
            target2 = 2;
            break;
        default: // страховка
            fprintf(stderr, "mysh: неизвестный оператор редиректа\n");
            return -1;
    }

    int fd = open(r->file, flags,
                  0666); // 0666 только для O_CREAT (права доступа, которые проставятся, если файл будет реально создан)
    if (fd == -1) { // если опен не открыл файл то ошибка
        fprintf(stderr, "mysh: %s: %s\n", r->file,
                strerror(errno)); // формат по тз: mysh: <имя файла>: <сообщение по strerror>
        return -1;
    }

    if (fd != target) { // fd мог случайно совпасть с target (ядро отдаёт наименьший свободный номер). тогда dup2 не
                        // нужен и закрывать fd потом нельзя
        if (dup2(fd, target) == -1) { // дап2 заставляет указывать дескрптор таргет(0 или 1) туда же куда и фд
            fprintf(stderr, "mysh: %s: %s\n", r->file, strerror(errno));
            close(fd);
            return -1;
        }
    }

    if (target2 != -1 && fd != target2) { // &> и &>>: тот же самый fd дублируем ещё и на второй дескриптор
        if (dup2(fd, target2) == -1) {
            fprintf(stderr, "mysh: %s: %s\n", r->file, strerror(errno));
            if (fd != target) close(fd); // fd мог уже стать target выше. его не закрываем
            return -1;
        }
    }

    if (fd != target && fd != target2) close(fd); // закрываем временный fd, только если он не стал сам одной из целей
    return 0;
}