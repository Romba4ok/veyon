# Обновляет plugins/remotesettings/catalog.json: список функций панели без значений (по нему окно
# показывает их сразу, не дожидаясь ответа компьютеров). Запускать после добавления настройки в agent.ps1.
$ErrorActionPreference = 'Stop'
$panel = Join-Path $PSScriptRoot '..\..\plugins\remotesettings'
$code = [IO.File]::ReadAllText("$panel\agent.ps1", [Text.Encoding]::UTF8)
$answer = & ([scriptblock]::Create($code)) ([pscustomobject]@{ op = 'catalog'; scope = 'user' })
[IO.File]::WriteAllText("$panel\catalog.json", ($answer | ConvertTo-Json -Depth 6 -Compress), (New-Object Text.UTF8Encoding $false))
"настроек: $($answer.settings.Count), таблиц: $($answer.tables.Count)"
