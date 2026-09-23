# FETOR (.fed)

Вариант 3

## Синтаксис

- Функции: `function имя(аргументы) [as тип] ... end function`; тип аргумента задаётся через `as`. Тело функции необязательно.
- Типы: `bool`, `byte`, `int`, `uint`, `long`, `ulong`, `char`, `string`, пользовательские типы и массивы `тип()`.
- Операторы: `dim имена as тип`, `if ... then ... [else ...] end if`, `while ... wend`, `do ... loop while/until ...`, `break`, `выражение;`.
- Выражения: присваивание `=`, численные, битовые и логические операции, скобки, вызовы функций и обращения к массивам через `(...)`.
- Литералы: десятичные, `0x`/`0X`, `0b`/`0B`, строки, символы, `true`/`false`.
- Идентификаторы: `[a-zA-Z_][a-zA-Z_0-9]*`.

Операторы и их приоритеты заданы в `lib/frontend/grammar/FETOR.g4`.

## Сборка и запуск

```powershell
mingw32-make gen
cmake -S . -B build -G "MinGW Makefiles"
cmake --build build -j 4
./build/bin/fetor.exe examples/all.fed build/all.dot
```

`fetor::parse(строка)` возвращает дерево и список ошибок. Программа принимает входной `.fed` и выходной `.dot`; ошибки пишет в `stderr`.
