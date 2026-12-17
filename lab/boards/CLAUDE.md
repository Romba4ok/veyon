# CaspianScreen — трансляция экрана ПК на Android-доски по сети и управление досками

**README.md — полное описание** (возможности, сборка, устройство). Читай нужный раздел, а не весь файл.

- `pc/` — Windows, Python: `server.py` (ffmpeg-захват, HTTP-поток, UDP-автопоиск, трей, раздача APK для обновления), `capsource.py` (монитор/область/окно), `admin.py` + `ui/` (окно, доски, подписанные запросы), `cast.py` (окна «Транслировать» и «Файлы»: команды /h/cast, /h/stop, /h/files/put, очередь, история), `fleet.py` (названия/группы, журнал, расписание), `audioroute.py`/`procaudio.py` (звук). Тесты: `python pc/test_admin.py`, `test_host.py`, `test_inputctl.py`, `test_cast.py`.
- `app/` — Android, Flutter: `lib/main.dart` (состояние, сеть, плеер), `lib/ui.dart` (весь вид). Kotlin в `android/app/src/main/kotlin/...`: `Agent` (HTTP-агент, проверка подписи), `Sign` (HMAC, без Android), `ControlService` (спец. возможности: касания, клавиатура, команды), `CaptureService` (снимок экрана). Тесты: `cd app; flutter test` (снимки экранов — `app/build/screens/`).
- Сборка APK — только из пути без кириллицы: `subst X: "D:\Коды\Translation"`, затем `cd X:\app; flutter build apk --release --split-per-abi --target-platform android-arm,android-arm64`. R8 выключен намеренно (ломает libmpv).
- Сборка exe — из `pc/`: `pyinstaller --noconfirm --onefile --noconsole --name CaspianScreen --icon icon.ico --add-binary "ffmpeg.exe;." --add-data "icon.png;." --add-data "icon.ico;." --add-data "ui;ui" --hidden-import _portaudiowpatch server.py`. Готовые файлы пользователь берёт из `release/control/` (exe, APK, adb) — туда и класть.
- Запуск без сборки: `python pc/server.py`.

## Правила
- Изменил поведение — обнови README (он же инструкция для админов).
- Подпись запросов к доске: `admin.signed` (Python) и `Sign.kt` должны давать одинаковый HMAC; при изменении сверить на одном примере (`kotlinc` есть в Android Studio). Параметр `k` в запросах занят ключом при `/pair` — не называть так другие поля.
- Порты: TCP 8765–8784 (поток и APK), TCP 8790 (агент на доске), UDP 41234 (поиск ПК), UDP 41235 (объявления досок). Поток без шифрования — только внутренняя сеть.
- В Git Bash аргументы вида `#/devices` и `/path` портятся: для node/скриптов с такими аргументами — `MSYS_NO_PATHCONV=1`.
- Проверить на реальной доске я не могу: в конце пиши, что проверено, а что должен проверить пользователь на доске.
