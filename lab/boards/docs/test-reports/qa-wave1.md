# QA волна 1: Host (ПК) <-> Android, протокол v1.2

Проверяющий: независимый QA (код не писал, продуктовые файлы не менял). Дата: 2026-12-02.
Проверялось состояние файлов с хэшами (md5, неизменны на всём финальном прогоне):
`pc/host.py 5558ddf9`, `pc/server.py a6bf2d24`, `pc/cast.py 3f77072d`, `pc/inputctl.py a10d2b8f`,
`HostCrypto.kt 4637dbb8`, `HostLink.kt d5abb8b1`, `docs/PROTOCOL.md eee7eef7` (v1.2), `docs/protocol-vectors.json 6229a7d4`.
Во время работы host.py/server.py/HostLink.kt/PROTOCOL.md менялись другим агентом (SAS от mk, §2а mutual x, PAIR_BEGINS=3):
тесты приведены к v1.2; итоговые результаты получены на зафиксированной версии выше.

## Вердикт: FAIL (3 найденных дефекта, один из них блокирует функцию "Транслировать на доску" / отправку файлов с ПК)

## Что запускалось и результат

| Проверка | Команда | Исход |
|---|---|---|
| Векторы протокола в Kotlin | kotlinc Sign.kt HostCrypto.kt HostCryptoCheck.kt; java -jar | passed, 49 ok, 0 FAIL |
| ShareLogic в Kotlin | kotlinc ShareLogic.kt ShareCheck.kt; java -jar | passed, 22 ok, 0 FAIL |
| Host unit/HTTP | `python pc/test_host.py` | passed, 55 tests |
| Админ-окно | `python pc/test_admin.py` | passed (ok) |
| Ввод | `python pc/test_inputctl.py` | passed (OK) |
| Раздача с ПК на доски | `python pc/test_cast.py` | passed, 33 tests |
| Flutter | `cd X:\app; flutter test` (subst X:, потом снят) | passed, 275 tests |
| Flutter analyze | `flutter analyze lib test` | passed, No issues found |
| import server | `python -c "import server"` с временными APPDATA/USERPROFILE | passed (ModuleNotFoundError pyaudiowpatch появляется только если подменить APPDATA ДО старта интерпретатора: user-site лежит в %APPDATA%; это артефакт запуска, не дефект) |
| Новый сквозной набор | `python -X utf8 -m unittest -v test_e2e` (из pc/) | 31 тест: 28 passed, 3 failed (все 3 = найденные дефекты, см. ниже), ~17 с, из них ~1 мин на kotlinc при первом запуске |

Покрытие Kotlin<->Python: настоящий `server.H` на свободном порту 127.0.0.1, временные APPDATA/USERPROFILE, `server.inputctl` заменён
настоящим `inputctl.Controller` с фиктивным sender (SendInput не вызывается), `start_encoder` заглушен (ffmpeg не запускается).

## Kotlin <-> Python (класс KotlinE2E, 14 тестов)

Клиент: скомпилированный Kotlin (`HostE2EClient.kt` + НАСТОЯЩИЕ Sign.kt, HostCrypto.kt, ShareLogic.kt, kotlinc 2.1.21, JVM).
ЧЕСТНАЯ ОГОВОРКА: `HostLink.kt` сам не запускается на JVM (Context, SharedPreferences, org.json, Settings, SystemClock), поэтому шаги
`pair`, `signed`, `nextN`, `askInfo/verifyHost`, `request`, `filesUrl`+`Share.upload`, `streamUrl`, `verified/inbound` ПОВТОРЕНЫ в клиенте вручную по тексту
HostLink.kt (без Android). Криптография и подпись - настоящие. Если HostLink.kt изменится, клон надо сверить.

Проверено (passed):
- Сопряжение begin->finish, SAS у Kotlin и Host совпал; K, расшифрованный Kotlin = K в devices.json Host; неверный код -> bad_code; повторное использование кода -> off; отказ не меняет ключ; повторная привязка выдаёт новый ключ.
- Взаимная проверка §2а: `/host/info?c=` -> `x` сошёлся в Kotlin (`HostCrypto.xOk`).
- Подписанные `/host/info`, `/stream` (200, video/MP2T, байты доходят, `kick` закрывает), `/stream` без подписи -> 403, `/ctl/open|events|close` с `bh` (в т.ч. тело с кириллицей и эмодзи: bh совпал, текст доехал как UTF-16 `П`,`р`; кнопка мыши и клавиша отпущены при close), `/files/put` (имя `Отчёт №1 + план & ещё.txt` с юникодом, пробелами, `+`, `&`, 300 КБ; коллизия -> `(2)`; `..\..\evil.dll` -> `evil.dll`).
- Повтор того же запроса байт-в-байт -> 403 `bad sig` (info, ctl/events, files/put).
- Чужой `a` (чужой ip или чужой порт) -> 403 `bad addr`; номер при этом не сжигается; клиент не отправляет `/stream`, `/ctl`, `/files` вообще (verifyHost получает `bad addr`).
- Подделанный ПК по UDP (три варианта: отвечает неверным x; ретранслирует настоящему Host; ретранслирует с подменой `a`): Kotlin получает `unverified` / `bad addr` / `bad sig`, до фальшивки доходит только `/host/info`, ни `/stream`, ни `/ctl`, ни `/files`, ни содержимое файла.
- Удалённая доска: открытый `/stream` закрывается за <2 с, затем 403 `unknown device`, `ShareLogic.errorCode` -> `revoked`; заблокированная -> `blocked`; нет права -> `perm`; повреждённый sha -> 422; `size` != Content-Length -> 400 `size mismatch`; в папке нет ни файла, ни .part.
- Запросы Host -> доска: подпись `Host.outbound` (с `a`) принимает Kotlin-проверка; повтор -> `bad sig`; чужой локальный адрес -> `bad addr` без траты номера.
- `HostCrypto.safeName` не пропускает путей/запрещённых символов/зарезервированных имён.

Не прошло: `test_11_board_agent_hello_interop` (дефект D1).

## Сценарии безопасности ТЗ §101 (класс Security, независимая подпись на Python, host.py для подписи не используется)

passed: неизвестное устройство получает 403 `unknown device` на всех маршрутах, кодер не стартует, на диске ничего не появляется; известный IP без привязки / чужой ключ / подмена n или пути / 11 неудач -> 429 даже для законной доски; подделанное имя (имя не идентификатор; ключ платы B под именем A -> bad sig; управляющие символы и длина имени очищаются; чужой dev_id показывает "заменяет доску", отказ не отбирает ключ, одобрение гасит старый ключ и сбрасывает права); повтор `/ctl/events` и `/files/put` -> 403, файл записан один раз, номер вне окна 120 с -> 403; control при наличии view -> 403 `no permission: control` для open/events/close, Controller не создаётся; видео без view -> 403, кодер не стартует; звук: аудио-PID не приходит без `audio`, появляется при выдаче права и исчезает при отзыве на лету; файлы без `files_put` -> 403, папка не создаётся; код сопряжения: истёк, истёк между begin и finish, повтор, 3 неверных -> `pairing busy` даже с верным кодом, две платы с разных IP (127.0.0.1/127.0.0.2) одним кодом: вторая получает `pairing off`; повреждённый sha (422 / 400), обрыв тела (нет файла и .part), дубль ключей query, `size` != Content-Length; 14 вариантов имён файла (`../`, `..\`, `C:\`, UNC, `CON`, `nul.txt`, `a:b`, ADS, точки/пробелы, NUL, bidi, `COM¹`, `/etc/passwd`, 300 символов; `..`, `...`, пусто, `/` -> 400) - все файлы строго в `CaspianShare\Received\<плата>\`, даже имя платы `../../evil`; мусор: 14 сырых запросов (нечитаемая строка, 70 КБ в строке и заголовке, 150 заголовков, битый/отрицательный/огромный Content-Length, битый %-код, HTTP/9.9, TRACE и т.д.) - ни одного 500, мусорный JSON в `/pair/*` (400/403) и в подписанном `/ctl/events` (400, либо 200 с applied 0, 3000 событий), в журнале нет трассировок; отзыв во время `/stream` (remove/block/потеря view/kick) - соединение закрыто <2 с и снято из рассылки; отзыв во время ctl-сеанса (remove/block/снятие control/кнопка "Прекратить"/`/ctl/close`/таймаут hb) - отпущены обе кнопки мыши, SHIFT и A (реальный `Controller`, фиктивный sender), управление свободно, события после отзыва получают 403/409; mutual x (независимый расчёт HMAC совпал, `c` обязателен: 400 `bad c`).

## Найденные дефекты

**D1 (HIGH). Host.verify_board не принимает ответ `/h/hello` настоящей доски: "Транслировать на доску" и отправка файлов ПК -> доска не заработают.**
- Kotlin: `HostLink.kt:396` (inbound `/h/hello`) возвращает `200 to HostCrypto.proveX(...)` - тело это голая hex-строка; `Agent.kt` отдаёт её как `text/plain` без обёртки.
- Python: `host.py:639-642` (`verify_board`) делает `json.loads(text).get("x")` и ждёт `{"x":"..."}`; тест-заглушка `test_cast.py:75-81` тоже отвечает JSON, поэтому `test_cast.py` проходит, а с настоящей доской - нет. PROTOCOL.md §2а: "ответ тела `x = hex ...`" допускает оба прочтения.
- Воспроизведение: `python -X utf8 -m unittest test_e2e.KotlinE2E.test_11_board_agent_hello_interop` (Kotlin отвечает на hello, Host проверяет).
- Ожидаемо: verify_board принимает честный ответ. Фактически: `BoardError "доска не подтвердила подлинность (возможна подмена адреса)"`, до `/h/cast` и `/h/files/put` дело не доходит.
- Починить в одном месте (либо Kotlin возвращает `{"x":"..."}`, либо Host принимает голый hex) и уточнить §2а.

**D2 (LOW/MEDIUM). Большой отказанный файл: доска получает обрыв соединения вместо причины.** `server.py:post` отвечает 403/400 до чтения тела и закрывает сокет с непрочитанными данными; при теле 8 МБ в 4 из 5 попыток клиент получил `ConnectionAbortedError`/reset, а не `403 no permission: files_put` (первая попытка прошла). Для Android (`Share.upload` -> `catch Exception` -> "net") пользователь увидит "нет сети" вместо "нет права"/"заблокирована"/"отозвана"; возможно, привязка при revoke не удалится (клиент не увидит `unknown device`). Тест: `KnownIssues.test_large_refused_upload_still_gets_answer`. Идея: читать и отбрасывать тело до разумного предела либо `Connection: close` после `shutdown(SHUT_WR)` и дочитывания.

**D3 (LOW). Глубоко вложенный JSON даёт 500 и трассировку в журнале.** Подписанный `/ctl/events` с телом `[`*30000 (30 КБ, < лимита 64 КБ) -> `json.loads` -> RecursionError, `jbody` ловит только ValueError (`server.py` jbody/handle_one -> 500 "error"). Нужна подпись и право control, сервер не падает. Для `/pair/begin` (8 КБ) тот же приём даёт корректный 400. Тест: `KnownIssues.test_deep_json_is_400_not_500`. Исправление: ловить RecursionError в `jbody`.

## Замечания (не дефекты теста, решения за вами)

- N1 (LOW). Окно сопряжения глушится любым в сети: достаточно 3 корректных `/pair/begin` (например `{"dev_id":"x","A":"2"}`) - законная плата получит `pairing busy` до повторного открытия окна (PAIR_BEGINS=3, v1.2). Компромисс осознанный (защита SAS), но DoS-вектор для LAN; `PAIR_TRIES=5` теперь недостижим (максимум 3 proof за окно).
- N2 (INFO). PROTOCOL §2 перечисляет `revoked`, но Host для удалённой доски отвечает `unknown device` (`revoked` бывает только в `register()`). Клиент (`isRevoked`, `ShareLogic.errorCode`) обрабатывает оба - расхождение только в документе.
- N3 (INFO). `GET /update/<apk>` отдаётся без привязки (допустимо: APK подписан, список имён фиксирован), но в §0 это исключение не указано.
- N4 (INFO). Файлы `.part` на Host - скрытые `.<hex>.part`; в моём тесте обрыва тела они удаляются.

## Изменённые и добавленные файлы (только новые)
- `pc/test_e2e.py` - Kotlin-клиент + Security + KnownIssues (классы независимы; без kotlinc/java класс KotlinE2E пропускается; `E2E_JAR=<jar>` ускоряет; `KOTLINC=<путь>`).
- `app/android/app/src/test/kotlin/com/example/board_viewer/HostE2EClient.kt` - REPL-клиент (kotlinc Sign.kt HostCrypto.kt ShareLogic.kt HostE2EClient.kt).
- `docs/test-reports/qa-wave1.md` - этот отчёт.
Продуктовый код, spec-файлы и существующие тесты не менялись. Не коммитилось.

## НЕ проверено (нужна доска/реальная среда)
- Реальная Android-доска: Agent.kt на порту 8790 (разбор HTTP, `Uri.getQueryParameter`, '+' в query), MainActivity/MethodChannel, Dart-часть против настоящего HostLink, SharedPreferences (в т.ч. `n:`/`m:`), `SystemClock`, bringToFront.
- Сам HostLink.kt и Share.kt не запускались (клон шагов, см. оговорку выше); org.json-разбор ответов не проверялся.
- Реальный SendInput/UAC/защищённый рабочий стол, DPI и многомониторные координаты (inputctl тестировался с фиктивным sender).
- Реальный ffmpeg, MPEG-TS из кодера (PMT-разбор аудио-PID на настоящем потоке), libmpv, Wi-Fi/потери/NAT (проверка `a` при пробросе портов не оценивалась), IPv6.
- Трей, окно администратора (UI), автозапуск, брандмауэр, ACL папки данных (`acl=True` только при запуске как `__main__`).
- Нагрузка: 120 запросов/с на `/ctl/events` не мерялась; долгие передачи (>1 ГБ), нехватка места на диске (507) только заглушкой в test_host.
- Только Windows-путь Received с кириллицей в реальном USERPROFILE пользователя.
