# EasyAudio 1.0.4 для Clearwave

[Практикум](../docs/PRACTICE.ru.md) · [Русское руководство](../docs/EasyAudio.ru.md) · [Справочник параметров](../docs/PARAMETERS.ru.md)

Основа — [EasyAudio от lichess12345](https://github.com/lichess12345/EasyAudio/tree/91fb00bf864e08ebddcc8cd9ef989e9c27505036), тег `easyaudio-v1.0.4`. Исходники и изменения плагина доступны по [GNU AGPL v3](LICENSE). Ссылки на зависимости и оригинальную версию собраны в [NOTICE.txt](../EasyHost/NOTICE.txt).

1 января 2027 года для Clearwave переведены подписи, меню, подсказки, названия пресетов и представление значений. Изменены размеры некоторых элементов интерфейса и добавлена проверка локализации. Обработка сигнала, идентификаторы параметров, порядок вариантов и значения пресетов сохранены. Служебные имена параметров CLAP оставлены на английском для совместимости с быстрыми настройками Clearwave.

## Сборка и проверка

Запускайте команды из корня Clearwave на Mac с Apple Silicon и macOS 14 или новее. Потребуются Xcode Command Line Tools, Git, CMake от 3.22 и Ninja. Для полной сборки приложения следуйте [инструкции Clearwave](../README.md#сборка-из-исходников).

```sh
brew install cmake ninja
bash EasyRu/build.sh
dir=build/vendor/EasyRu/build
cmake --build "$dir" --parallel 3 --target ClaritySnapshot
tool="$dir/ClaritySnapshot_artefacts/Release/ClaritySnapshot.app/Contents/MacOS/ClaritySnapshot"
"$tool" --ru-test
"$tool" --proctest
```

Первая команда проверки обходит компоненты редактора, в том числе на скрытых вкладках. Она проверяет кириллицу в подсказках, кнопках, меню и заводских пресетах. Вторая проверяет работу плагина на синтетических сигналах и сохранение пользовательского пресета с русским названием. Обе проверки проходят без вывода звука.

В `build.sh` закреплены ревизии JUCE и clap-juce-extensions. Для ограничения нагрузки сборка по умолчанию использует три параллельные задачи. Например, `CMAKE_BUILD_PARALLEL_LEVEL=2 bash EasyRu/build.sh` ограничит их число двумя.

## Как обновить иллюстрации руководства

После сборки и проверки выполните в том же терминале следующие команды.

```sh
"$tool" "$PWD/docs/img/clean.png" 0 "" 1590
"$tool" "$PWD/docs/img/motion.png" 0 tabMotion 1590
"$tool" "$PWD/docs/img/matrix.png" 0 tabShaper 1590
"$tool" "$PWD/docs/img/satclip.png" 0 tabShaper,subSat 1590
"$tool" "$PWD/docs/img/analyzer.png" 0 tabAnalyzer 1590
```
