# Subtick Input Engine

## Русский

Если быстро нажать и отпустить клавишу между двумя шагами физики, SIE учитывает время обоих событий. Это помогает точнее задавать длину коротких участков на волне (Wave) и длительность тяги корабля (Ship).

### Как играть

Включите Enable SIE. Для 60, 120, 240, 480, 720 и 960 FPS используется один профиль. Выбирать частоту вручную не нужно.

Отключите Click Between Frames, Click Between Ticks и встроенные в игру настройки ввода между шагами физики. Используйте только один мод для обработки ввода. Субтиковый ввод может влиять на траекторию и столкновения. Перед отправкой прохождения проверьте правила рейтинга.

### Диагностика

Для обычной игры оставьте Record diagnostics выключенным. Чтобы записать время нажатий и траекторию в CSV-файлы на компьютере, включите эту настройку перед входом в уровень. Выйдите из уровня, чтобы завершить запись, затем отключите настройку.

Только для Windows. Перед установкой удалите старые версии UIE и PulseArc. Мод содержит изменённый код Click Between Ticks от wayago по лицензии MIT.

## English

Time your taps, holds and releases between physics steps. Subtick Input Engine uses input timestamps to keep short taps distinct and make transitions between pressing and releasing more predictable, especially during fast Wave and Ship sections.

### Getting started

Turn on Enable SIE and play. The same timing profile works at 60, 120, 240, 480, 720 and 960 FPS. No FPS preset is needed.

Use one input mod at a time. Disable Click Between Frames, Click Between Ticks and the game's built-in step input options before playing. Subtick movement can affect trajectories and collisions. Check the rules of your leaderboard before submitting runs.

### Troubleshooting

Turn on Record diagnostics before entering a level to save timing and flight CSV files locally. Leave the level to finish writing the files. Switch recording off for everyday play.

Remove older UIE or PulseArc builds before installation. Includes modified Click Between Ticks code by wayago under the MIT license. Windows only.
