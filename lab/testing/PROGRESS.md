# Состояние (2026-12-11)

- Ветка: `test/veyon-pk-604-23`. Задание: `TEST_PLAN.md`. Итог: PASS — 34, FIXED — 1, PARTIAL — 10, BLOCKED — 1, MANUAL — 2, NOT TESTED — 2. Подробности — `TEST_REPORT.md`.
- PK-604-23: Veyon 4.11.6 + `lab.dll`. Копия прежнего 4.11.4 там же: `C:\\ProgramData\\VeyonE2E-backup`.
- Временный доступ (убрать после тестов): на PK-604-23 `Documents\\VeyonE2E-setup\\setup.ps1 -Restore` (от администратора),
  на этом ПК WinRM и TrustedHosts — прежние значения в `%LOCALAPPDATA%\\Veyon-e2e-backup\\teacher-winrm.json`.
- Настройки Master вернуть из `%LOCALAPPDATA%\\Veyon-e2e-backup\\20261211-114814`.
- Открытые: B8, B11, B12, B13. Дальше — `MANUAL_TESTS.md`.
