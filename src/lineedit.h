#ifndef MYSH_LINEEDIT_H
#define MYSH_LINEEDIT_H

// читает строку в raw-режиме с редактированием (вставка, стрелки, backspace). NULL - это Ctrl-D на пустой строке
char *line_edit_read(const char *prompt);

#endif