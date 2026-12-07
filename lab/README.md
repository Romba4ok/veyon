# Кнопки в Veyon Master: экзамен, запись экранов, обновление Veyon, установка программ

## Установка на ПК преподавателя
1. Поставить официальный Veyon **4.11.6** x64 (плагин работает только с этой версией).
2. Закрыть Veyon Master.
3. `dist\lab.dll` → `C:\Program Files\Veyon\plugins\`
4. `dist\ffmpeg.exe` → `C:\Program Files\Veyon\`

После переустановки или обновления Veyon на ПК преподавателя `lab.dll` нужно скопировать заново:
установщик очищает папку `plugins`.

## Настройка для установки программ

Один раз на каждом ученическом ПК (PowerShell от админа):

    Enable-PSRemoting -Force
    # нужно без домена, если админ — не встроенная учётка «Администратор»
    New-ItemProperty HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System -Name LocalAccountTokenFilterPolicy -Value 1 -PropertyType DWord -Force

Вторая команда ослабляет удалённый UAC, поэтому пароль админа должен быть надёжным.
Если сеть помечена как «Общедоступная», сначала переключите её на «Частную».

Один раз на ПК преподавателя (без домена, PowerShell от админа). Имена или IP — те же, что в Veyon:

    Start-Service WinRM
    Set-Item WSMan:\localhost\Client\TrustedHosts -Value 'PC-01,PC-02' -Force

## Кнопки
Действуют на выделенные компьютеры (если ничего не выделено — на все показанные).

- **Экзамен** — открывает сайт в Edge на весь экран, блокирует Win, Alt+Tab, Alt+F4, Ctrl-сочетания
  (кроме копирования, вставки, отмены), закрывает диспетчер задач, возвращает окно на передний план и
  включает запись. «Закончить экзамен» всё возвращает. Если связь с преподавателем пропала на 3 минуты,
  ученический ПК выходит из режима сам. Аварийный выход — перезагрузка при выключенном Veyon Master.
  **Нужен `lab.dll` на ученических ПК:** кнопка «Обновить Veyon» ставит его вместе с Veyon.
  Не ограничивает переход по ссылкам внутри сайта и не закрывает второй монитор.
- **Запись экранов** — по mp4 на компьютер в `Видео\Veyon-записи\<дата_время>\`, кадр раз в 2 секунды.
  Пока идёт запись, не закрывайте Veyon Master. Старые папки удаляются вручную.
- **Обновить Veyon** — выбрать скачанный `veyon-…-setup.exe`; ставится без Master, затем копируется
  `lab.dll` и перезапускается служба Veyon.
- **Установить программу** — `.msi` или `.exe`. Ключ тихой установки `.exe` зависит от установщика
  (`/S`, `/VERYSILENT`, `/quiet`).

Пароль админа спрашивается один раз и хранится зашифрованным в `%APPDATA%\lab-admin.xml`.

## Сборка плагина
Нужны Qt 6.10.3 `win64_mingw` и MinGW 13, распакованный официальный Veyon 4.11.6 и заголовки QCA 2.3.12
(всё в `D:\veyon-toolchain`; в QCA добавлены `qca_export.h` и `qca_version.h`). В Git Bash:

    T=/d/veyon-toolchain
    export PATH="$T/qt/6.10.3/mingw_64/bin:$T/qt/Tools/mingw1310_64/bin:$T/qt/Tools/Ninja:$PATH"
    $T/qt/Tools/CMake_64/bin/cmake -S lab/plugin -B $T/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=D:/veyon-toolchain/qt/6.10.3/mingw_64 -DVEYON_DIR=D:/veyon-toolchain/veyon-4.11.6 \
      -DQCA_INCLUDE_DIR=D:/veyon-toolchain/qca-src/qca-v2.3.12/include/QtCrypto
    $T/qt/Tools/CMake_64/bin/cmake --build $T/build
    rm -rf $T/test; mkdir -p $T/test && $T/build/selftest.exe $T/ffmpeg.exe D:/veyon-toolchain/test   # должно вывести OK
    $T/build/selftest.exe --exam https://example.com   # режим экзамена на этом ПК на 20 секунд
