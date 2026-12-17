# Veyon

Клон https://github.com/veyon/veyon (C++/Qt, CMake, GPL-2.0) для доработки своими дополнениями. Подробности: `README.md` (наш), `lab/README.md`; общий README Veyon — `README.veyon.md`.

## Где что
- `plugins/<имя>/` — функции-дополнения; каждая папка подхватывается автоматически (`plugins/CMakeLists.txt`). Образец: `plugins/textmessage/`.
- `core/` — общая библиотека; `master/` — интерфейс преподавателя; `server/`, `service/`, `worker/` — на компьютере ученика; `configurator/`, `cli/`.
- `3rdparty/` — git-подмодули, не править.
- `tests/unit/` — тесты.

## Сборка (на этой машине ещё не проверялась)
Linux (зависимости — в `README.veyon.md`):

    mkdir build && cd build
    cmake -DWITH_TESTS=ON ..
    make -j4
    ctest

Windows: кросс-сборка MinGW из Linux, скрипт `.ci/windows/build.sh` (MSVC этим скриптом не используется).

## Своё
- `lab/plugin/` — плагин (экзамен — нужен и на ученических ПК; запись, обновление, установка — Master), собирается отдельно против официального Veyon 4.11.6: команды и selftest в `lab/README.md`.
- «Карта кабинетов», «Компьютеры», «Настройки» — прямо в `master/src/` (`MasterShell`, `ComputersPage`, `SettingsPage`, `ComputerCsv`, `PlanFile`, `Map*`, `Floor*`, `RoomCanvas`; из upstream-файлов тронуты `MainWindow`, `UserConfig.h`, `ComputerMonitoring{Widget,Model}`, `VeyonMaster.cpp`, `main.cpp`, `ComputerItemDelegate.h`). Сборка Master и проверка `mapcheck` — `lab/master/`, команды в `lab/README.md`; после правок прогонять режимы `create`, `restore`, `template`, `viewer`, `collect`, после правок оформления — ещё `style`. Оформление — бело-оранжевое, только светлая тема, без градиентов и тяжёлых теней. Цвета заданы только в списке `MAP_THEME_COLORS` (`master/src/MapTheme.h`), в стилях — `@Primary` и т. п. через `MapTheme::resolve()`; главные кнопки используют ActionFill (#C94B00) с белой надписью, поля в фокусе — оранжевую рамку. Синий — смысловой цвет значка перезагрузки. Иконки команд заданы в master/resources/menu-icons.svg; menu-icons.png хранит их альфа-маски при 4× для поставки без QtSvg. Опасное действие до подтверждения — красная рамка (`kind=danger`), кнопка подтверждения — красная (`kind=destructive`). Новую анимацию пускать через `MapTheme::motion()`. Не вызывать `setStyleSheet` у дочерних виджетов в конструкторе `CommandDialog`: Qt запомнит таблицу без правил окна-наследника. `border-radius` больше половины высоты Qt рисует прямым углом. Окно удалённого просмотра — `plugins/remoteaccess/` (использует `master/src/MapTheme.cpp`, собирается там же).
- Панель команд (общая для «Компьютеров» и кабинета на карте) — `master/src/CommandBar.*`. Окна команд: общий каркас и история — `master/src/CommandDialog.*`, сами окна — в `plugins/{desktopservices,textmessage,filetransfer}` и `lab/plugin/LabPlugin.cpp`; эти DLL тоже собирает `lab/master` (`lab.dll` — `lab/plugin`), все лежат в `lab/dist`.
- «Панель управления» (настройки Windows на ученических ПК) — `plugins/remotesettings/`, DLL собирает `lab/plugin` (`remotesettings.dll`, нужна и ученику, и Master). Числовые настройки с единицей «мин» и минимумом 0 имеют галочку «Никогда» (0); в таблице «Автозагрузка» есть кнопка «Оставить только выбранные» (остальное выключается, Veyon и защита Windows не трогаются). Окна PowerShell на ПК скрыты (`CREATE_NO_WINDOW`). Новая настройка — запись `Add-Setting`/`Add-Table` в `agent.ps1` (UTF-8 с BOM), затем `lab/panel/catalog.ps1`; новую операцию запроса добавить и в список `RemoteSettingsPlugin.cpp`; произвольные команды не добавлять. Пароли не писать в журнал и очереди. План и что проверено — `lab/panel/PLAN.md`.
- Установщик «всё в одном» — `lab/installer/build.ps1 -Official <официальный setup.exe>` (кладёт внутрь открытый ключ Veyon; WinRM на ученике закрыт, открывает его Master по ключу — `lab/plugin/ManagementAccess.*`); «Обновить Veyon» запускает его с `/S /UPDATEONLY`: ПК без Veyon пропускаются, Master появляется только там, где уже был. Без Veyon двойной щелчок открывает мастер Inno Setup (`wizard.iss`, только спрашивает — ставит всё равно `setup.ps1`); в `[Code]` цвет задан числом, Inno не читает `MapTheme`.
- Логотип — `lab/brand/` (герб колледжа с монитором, значок CaspianScreen пользователя из `D:\Коды\translation`): значки `.exe` и окон, боковая панель, заставка, установщик. Значки внутри официальных файлов (трей и блокировка на ПК ученика) остаются от Veyon.
- Оформление Veyon Configurator — `lab/plugin/ConfiguratorTheme.cpp` (тема накладывается из `lab.dll`, сам Configurator официальный).
- «Файлы ПК» (смотреть, отправить, забрать файлы ученика) — `plugins/filebrowser/`, DLL собирает `lab/plugin` (`filebrowser.dll`, нужна и ученику, и Master); проверка — `mapcheck files`.
- Командная строка на выбранных ПК — `lab/console.ps1` (вшит в плагин, UTF-8 с BOM); окна хода установки и командной строки вместо консоли — `lab/plugin/TaskWindows.*`; кнопки «Обновить Veyon» и «Командная строка» — в `SettingsPage` у администратора, на панели команд их нет.
- `lab/testing/scripts/rollout.ps1` — помощники для раската на кабинеты через окно Master (описание — `ROLLOUT.md`); пароли не хранят.
- `lab/install.ps1` — установка по WinRM, вшит в плагин; сохранять в UTF-8 с BOM. Пароли в репозиторий не класть.
- Скорость панели: реестр в `agent.ps1` читать через `Get-Reg`/`Open-RegKey` (.NET, ключ закрывать), не `Get-ItemProperty`; долгое (сеть, обход папок) — в `$Heavy` и `isHeavyRow`, читается по кнопке; тяжёлые для сети операции идут не больше чем по `RemoteSettingsManager::ParallelHeavy` ПК.
- Новый вид «Панели управления» (оболочка, вкладки, плашки «Одинаково/Разные», режимы урока, разделы администратора, установка из временной общей папки) — `plugins/remotesettings/`, этапы и что не проверено — `lab/panel/PLAN.md`. Инструкция преподавателю — `lab/panel/INSTRUCTION.md`. Название, описание и значок каждой настройки в строке — `plugins/remotesettings/RowStyles.inc` (новую настройку добавлять и туда). Установка из папки: `ShareHost.*`, `share.ps1` (помощник с правами администратора), `Install-FromShare` в `agent.ps1`; пароль папки никогда не писать в журнал и командную строку.
- «Навести порядок» — своя кнопка на панели команд (`plugins/remotesettings/CleanupDialog.*`, действия `clean.*` в `agent.ps1`, раздел `cleanup` в панели не показывается). Закрытие программ на своём ПК не запускать.
- «Блокировка» (сайты и программы на уроке) — `lab/plugin/{LessonBlock,BlockDialog}.*`; свои значения политик браузеров с номерами 1001+, после экзамена восстанавливаются (`m_block->restore()`). Список установленных программ — `master/src/ProgramPicker.*` (собирается в `lab.dll` и `desktopservices.dll`, спрашивает `lab.dll`). Проверки: `selftest`, `mapcheck create`, по сети — `mapcheck live <папка> - check` с переменной `VEYON_TEST_BLOCK=1` (закрывает только «Таблицу символов» на этом ПК). Экзамен с программами на своём ПК не запускать: закрывает браузеры.
- «Блокировка» экрана (`plugins/screenlock`) тоже собирается в `lab/master` и ставится вместо официальной: она звала `removeLocalHostInterfaces()` и вешала Master на ПК преподавателя (DNS на каждый ПК). Свой ПК отсеивает `master/src/OwnComputers.h` (без DNS) — им же пользуется `removeTeacherComputers` в `lab.dll`. `plugins/demo` («Демонстрация») исправлена так же (собирается в `lab/master`, `demo.dll` ставится вместо официальной).
- Не звать в коде Master `removeLocalHostInterfaces()` и не передавать режимам Veyon компьютеры не в сети: имя каждого ненайденного ПК ищется на главном потоке ~2 с, и окно висит. Режимы запускать через `startFeature()` из `master/src/StartFeature.h`; свой ПК в `lab.dll` отсеивает `removeTeacherComputers`.
- Общий пароль админа — `master/src/AdminCredential.*` (файл `%APPDATA%\lab-admin.xml`, формат Export-Clixml): «Настройки», «Пароль админа» в окне доступа, `install.ps1`. `mapcheck` подменяет `APPDATA`, чтобы не трогать настоящий файл.
- Сбор файлов (`plugins/filetransfer/FileCollect*`, `CollectOptions.h`): на ученических ПК официальный плагин, поэтому протокол не менять — всё новое делать на стороне преподавателя.
- Рабочая ветка `lab` (от тега `v4.11.6`). `origin` — приватный `Romba4ok/veyon` (Actions отключены), `upstream` — официальный Veyon.

## Правила
- Базовая ветка `main` идёт впереди релизов; для работы с установленной версией брать тег этой версии (`git tag`).
- Свои изменения — в отдельной ветке, новую функцию — отдельным плагином, чтобы обновления из upstream не конфликтовали.
- GPL-2.0: при передаче изменённых сборок другим нужно отдавать и исходники.
- Файлы `translations/` не править (ведутся через Transifex).
