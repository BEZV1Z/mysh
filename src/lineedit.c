#include "lineedit.h"
#include "signals.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

// рисует хвост строки после pos и возвращает курсор назад на pos - общий кусок для вставки/удаления
static void redraw_tail(const char *buf, size_t pos, size_t len) {
    fwrite(buf + pos, 1, len - pos, stdout);
    for (size_t i = pos; i < len; i++) putchar('\b');
    fflush(stdout);
}

char *line_edit_read(const char *prompt) {
    struct termios orig, raw;
    if (tcgetattr(STDIN_FILENO, &orig) == -1) return NULL; // не терминал - сюда звать не должны были

    raw = orig;
    raw.c_lflag &= ~(ICANON | ECHO); // без канонического режима и без эха - сами рисуем ввод
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);

    fputs(prompt, stdout);
    fflush(stdout);

    size_t cap = 128, len = 0, pos = 0;
    char *buf = malloc(cap);
    int eof = 0;

    for (;;) {
        char c;
        ssize_t n = read(STDIN_FILENO, &c, 1);

        if (n == -1) {
            if (errno == EINTR) {
                if (mysh_sigint_received) { // Ctrl-C - бросаем строку, новое приглашение
                    mysh_sigint_received = 0; // перевод строки уже напечатал обработчик сигнала
                    len = 0;
                    pos = 0;
                    fputs(prompt, stdout);
                    fflush(stdout);
                }
                continue;
            }
            break; // реальная ошибка чтения
        }
        if (n == 0) {
            eof = 1;
            break;
        } // настоящий eof потока (не терминал Ctrl-D - см. ниже)

        if (c == 4) { // Ctrl-D
            if (len == 0) {
                eof = 1;
                break;
            } // на пустой строке - это eof
            continue; // иначе просто игнорируем, не часть требуемого подмножества
        }

        if (c == '\n' || c == '\r') { // Enter
            putchar('\n');
            break;
        }

        if (c == 127 || c == 8) { // Backspace (DEL или BS)
            if (pos > 0) {
                memmove(buf + pos - 1, buf + pos, len - pos);
                pos--;
                len--;
                putchar('\b');
                redraw_tail(buf, pos, len);
                putchar(' ');
                putchar('\b'); // стираем хвостовой символ, оставшийся от старой длинной строки
                for (size_t i = pos; i < len; i++) putchar('\b');
                fflush(stdout);
            }
            continue;
        }

        if (c == '\x1b') { // escape-последовательность - нам нужны только стрелки
            char seq[2];
            if (read(STDIN_FILENO, &seq[0], 1) != 1) continue;
            if (seq[0] != '[') continue;
            if (read(STDIN_FILENO, &seq[1], 1) != 1) continue;
            if (seq[1] == 'C' && pos < len) { // вправо
                putchar(buf[pos]);
                pos++;
                fflush(stdout);
            } else if (seq[1] == 'D' && pos > 0) { // влево
                pos--;
                putchar('\b');
                fflush(stdout);
            }
            continue;
        }

        if ((unsigned char)c < 32) continue; // прочие управляющие символы - вне требуемого подмножества

        if (len + 1 >= cap) {
            cap *= 2;
            buf = realloc(buf, cap);
        } // печатаемый символ - вставляем под курсор
        memmove(buf + pos + 1, buf + pos, len - pos);
        buf[pos] = c;
        len++;
        pos++;
        putchar(c);
        redraw_tail(buf, pos, len);
    }

    tcsetattr(STDIN_FILENO, TCSANOW, &orig); // канонический режим обратно - raw нужен только во время чтения

    if (eof && len == 0) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    return buf;
}