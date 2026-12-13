# mysh

Свой командный интерпретатор для UNIX/Linux на C. Семестровый проект по ТЗ v1.0.

Как всё устроено внутри, что сделано/не сделано и какие есть косяки — смотри `report.md`.

## Сборка

Пишется под C23, компилируется gcc или clang (компилятор берётся из `CC`).

```sh
make all      # обычная сборка, -O2
make debug    # с санитайзерами: -g -fsanitize=address,undefined
make clean    # убрать .o и бинарник
```

Если переключаешься между `all` и `debug`, сначала сделай `make clean` —
иначе возьмутся уже собранные `.o` со старыми флагами и соберётся не то.

Бинарник называется `mysh` и лежит в корне после сборки.

## Как запускать

```sh
./mysh                  # обычный интерактивный режим
./mysh < script.sh       # скормить команды из файла
./mysh -c 'echo привет'  # выполнить одну команду и выйти
./mysh --dump-tokens     # отладка: печатает лексемы построчно (без продолжения строк)
./mysh --dump-ast        # отладка: печатает дерево разбора построчно (без продолжения строк)
```

## Как проверял

```sh
make clean && make debug && ./mysh -c 'echo hi'      # ASan/UBSan
valgrind --leak-check=full --track-fds=yes ./mysh    # собрать перед этим make clean && make all
clang-format --dry-run --Werror src/*.c src/*.h
clang-tidy src/*.c -- -std=c2x -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE
```
