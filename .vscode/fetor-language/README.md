# FETOR Language

Подсветка `.fed` и отладка исходника FETOR в VS Code.

1. Собери проект: `cmake --build build --parallel`.
2. Открой `.fed`, выбери **FETOR: source** и нажми **F5**.
3. **F10** выполняет выражение, **F11** входит в функцию, **Shift+F11** выходит.

В **Variables** доступны локальные переменные, аргументы и регистры.
Массивы раскрываются по элементам и строкам матрицы. В **Watch**, Debug Console
и при наведении доступны имена переменных и обращения вида `grid[1][0]`.
Выбор кадра в **Call Stack** показывает переменные именно этого вызова.

Точки останова ставятся в `.fed`. Строка с двумя выражениями получает две точки.
Переменная до присваивания показывается как `<may be uninitialized>`.
Условные точки, logpoints, изменение значений и вычисление произвольных выражений
пока не поддерживаются.

Расширение использует `build/bin/fetor-inspect` и существующее подключение
RemoteTasks через `.vscode/vm.py`. Настройки подключения остаются в
`.local/remotetasks.json`. Требуется Python 3.10+.

Пример `launch.json`:

```json
{
  "version": "0.2.0",
  "configurations": [{
    "type": "fetor",
    "request": "launch",
    "name": "FETOR: source",
    "source": "${file}",
    "cwd": "${workspaceFolder}",
    "stopOnEntry": true
  }]
}
```

Для нескольких файлов используй `"sources": ["main.fed", "helpers.fed"]` вместо
`source`. Для готового бинарника — `"program": "build/vm/current.ptptb"`.
Поле `"input": "input.txt"` задаёт данные для `input()`. По умолчанию ответы
ВМ ожидаются до 90 секунд; это меняется полем `timeout`.

Сборка пакета из каталога расширения:

```sh
npx --yes @vscode/vsce package --allow-missing-repository --no-dependencies
```

Установка: **Extensions → Install from VSIX**, затем **Developer: Reload Window**.
