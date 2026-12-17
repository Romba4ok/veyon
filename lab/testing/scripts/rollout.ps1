# Помощники для массовой работы с кабинетами через окно Veyon Master на этом ПК (нажатия и чтение элементов, без прямых вызовов обработчиков).
# Подключение: . .\rollout.ps1   (Master должен быть открыт и на переднем плане; пока скрипт работает, мышь и клавиатуру не трогать).
# Пароли здесь не хранятся: пароль админа вводит встроенный пункт Master «Инструменты → Пароль админа → Ввести и нажать Enter».
# Перед каждой операцией скрипты сверяют получателя (Target) и останавливаются, если он не тот.
# Какие кабинеты можно трогать, решает пользователь; список комнат (Y в выпадающем списке) зависит от каталога — смотреть на экране.
# Порядок для кабинета: Select-Room → Update-Selected (сеть) → для ПК без новой версии Install-One (файл + запуск + пароль) → проверка Update-Selected.
$script:Installer = Join-Path $PSScriptRoot '..\..\dist\veyon-lab-4.11.6-setup.exe'

. "$PSScriptRoot\gui.ps1"
$script:E2E = 'D:\Veyon'
$script:Shots = Join-Path $env:TEMP "veyon-gui-shots"
New-Item -ItemType Directory -Force $script:Shots | Out-Null

# уменьшенный снимок окна Master (или указанного): читать дешевле
function Snap([string]$Name, $Window = (Get-Windows | Select-Object -First 1)) {
	$full = Save-Shot "full-$Name" $Window
	$image = [Drawing.Image]::FromFile($full)
	$scale = [Math]::Min(1, 1100 / $image.Width)
	$small = New-Object Drawing.Bitmap $image, ([int]($image.Width * $scale)), ([int]($image.Height * $scale))
	$small.Save("$script:Shots\$Name.png"); $small.Dispose(); $image.Dispose()
}
# весь экран как есть: видно меню и всплывающие окна
function Screen([string]$Name) {
	$bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds
	$bitmap = New-Object Drawing.Bitmap $bounds.Width, $bounds.Height
	$graphics = [Drawing.Graphics]::FromImage($bitmap); $graphics.CopyFromScreen(0, 0, 0, 0, $bitmap.Size); $graphics.Dispose()
	$small = New-Object Drawing.Bitmap $bitmap, 1100, ([int](1100 * $bounds.Height / $bounds.Width))
	$small.Save("$script:Shots\$Name.png"); $small.Dispose(); $bitmap.Dispose()
}

# выделить ровно один ПК по имени; иначе ничего не делаем
function Select-Pc([string]$Pc = '604-pk-23') {
	$main = Get-Main
	$elements = Get-Elements $main
	$card = @($elements | Where-Object { $_.Type -eq 'ListItem' -and $_.Id -eq 'computerMonitoringWidget' -and $_.Name -match "- $Pc$" })
	if ($card.Count -ne 1) { throw "нет одной карточки $Pc" }
	if (($elements | Where-Object Id -eq 'counter').Name -ne 'Выбран 1 ПК') { Set-Front $main; Invoke-Click $card[0].X $card[0].Y }
	$counter = (Get-Elements $main | Where-Object Id -eq 'counter').Name
	if ($counter -ne 'Выбран 1 ПК') { throw "выделен не один ПК: $counter" }
}
function Target($Window) { (Get-Elements $Window | Where-Object Id -eq 'target').Name }
function Texts($Window) { (Get-Elements $Window | Where-Object { $_.Type -in 'Text','Edit' -and $_.Name } | ForEach-Object { $_.Name -replace '\s+', ' ' }) -join ' | ' }
function Menu([string]$Group, [string]$Item) {
	Select-Pc
	Invoke-Element -Id $Group -Window (Get-Main); Start-Sleep -Milliseconds 900
	$found = Get-Elements (Get-Popup) | Where-Object { $_.Name -eq $Item } | Select-Object -First 1
	if (-not $found) { throw "в группе нет «$Item»" }
	Invoke-Click $found.X $found.Y; Start-Sleep -Milliseconds 1500
}

# «Обновить Veyon…» из настроек для уже выбранных ПК
function Start-Update([string]$Expected) {
	Invoke-Element -Id 'nav2' -Window (Get-Main); Start-Sleep 1
	Invoke-Element -Id 'updateVeyon' -Window (Get-Main); Start-Sleep 3
	$p = Get-Popup
	$name = Get-Elements $p | Where-Object Id -eq '1148' | Select-Object -First 1
	Set-Front $p; Invoke-Click $name.X $name.Y; Start-Sleep -Milliseconds 700
	Send-Ctrl 0x41; Send-Text $script:Installer; Send-Keys '{ENTER}'; Start-Sleep 3
	$d = Get-Popup
	$text = Texts $d
	if ($text -notlike "*$Expected*") { throw "получатели не те: $text" }
	$text
	Invoke-Element -Id 'runCommand' -Window $d; Start-Sleep 3
}
function Update-State([string]$Shot = 'update-run') {
	$d = Get-Windows | Where-Object Title -eq 'Обновить Veyon' | Select-Object -First 1
	if (-not $d) { 'окна обновления нет'; return }
	Texts $d
	Snap $Shot $d
}


function Test-Uac([string]$Path) {
	# шапка окна UAC: однотонная полоса; цвет зависит от темы и цвета выделения, а место — от масштаба экрана
	Add-Type -AssemblyName System.Drawing
	$known = @(@(67, 53, 25), @(255, 244, 206), @(255, 211, 92))
	$bmp = New-Object Drawing.Bitmap $Path
	$hit = 0
	try {
		for ($y = 230; $y -lt $bmp.Height; $y += 3) { for ($x = 0; $x -lt $bmp.Width; $x += 3) {
			$c = $bmp.GetPixel($x, $y)
			foreach ($k in $known) { if ([Math]::Abs($c.R - $k[0]) -lt 5 -and [Math]::Abs($c.G - $k[1]) -lt 5 -and [Math]::Abs($c.B - $k[2]) -lt 5) { $hit++; break } }
		} }
	} finally { $bmp.Dispose() }
	$hit
}
function Get-Menu { Get-Windows | Where-Object { $_.Title -ne 'Veyon CCU' -and $_.Title -notmatch 'Удалённое управление' } | Select-Object -First 1 }

function Find-Card([string]$Pc) {
	$main = Get-Main; Set-Front $main
	$s = Get-Elements $main | Where-Object Id -eq 'computersSearch' | Select-Object -First 1
	Invoke-Click $s.X $s.Y; Send-Ctrl 0x41; Send-Text $Pc; Start-Sleep 3
	$cards = @()
	foreach ($try in 1..5) {
		$cards = @(Get-Elements $main | Where-Object { $_.Type -eq 'ListItem' -and $_.Id -eq 'computerMonitoringWidget' })
		if ($cards.Count -eq 1) { break }
		Start-Sleep 2
	}
	if ($cards.Count -ne 1 -or $cards[0].Name -notmatch "$Pc$") { throw "карточек по запросу ${Pc}: $($cards.Count)" }
	$cards[0]
}

function Enter-AdminPassword([string]$Pc) {
	Close-Window (Get-Viewer)
	$card = Find-Card $Pc
	Invoke-Click $card.X $card.Y; Start-Sleep 1
	Invoke-Click ($card.X + 44) ($card.Y + 73); Start-Sleep 6
	$v = Get-Viewer
	if (-not $v) { return 'окно управления не открылось' }
	if ($v.Title -notmatch "^$Pc ") { Close-Window $v; return "не то окно: $($v.Title)" }
	$full = Save-Shot "uac-$Pc" $v
	$hits = Test-Uac $full
	if ($hits -lt 250) { Close-Window $v; return "окна UAC нет (совпадений $hits)" }
	Set-Front $v
	$tools = Get-Elements $v | Where-Object { $_.Id -eq 'tools' } | Select-Object -First 1
	Invoke-Click $tools.X $tools.Y; Start-Sleep -Milliseconds 900
	$m = Get-Elements (Get-Menu) | Where-Object Name -eq 'Пароль админа' | Select-Object -First 1
	if (-not $m) { Close-Window $v; return 'нет пункта «Пароль админа»' }
	Invoke-Click $m.X $m.Y; Start-Sleep -Milliseconds 900
	$e = Get-Elements (Get-Menu) | Where-Object Name -eq 'Ввести и нажать Enter' | Select-Object -First 1
	if (-not $e) { Close-Window $v; return 'нет пункта «Ввести»' }
	Invoke-Click $e.X $e.Y; Start-Sleep 5
	Close-Window (Get-Viewer)
	'пароль введён'
}

function Start-Installer([string]$Pc) {
	Close-Window (Get-Viewer)
	$card = Find-Card $Pc
	Invoke-Click $card.X $card.Y; Start-Sleep 1
	$main = Get-Main; Set-Front $main
	if ((Get-Elements $main | Where-Object Id -eq 'counter').Name -ne 'Выбран 1 ПК') { return 'выбран не один ПК' }
	Invoke-Element -Id 'groupPrograms' -Window $main; Start-Sleep -Milliseconds 900
	$i = Get-Elements (Get-Menu) | Where-Object Name -eq 'Запустить приложение' | Select-Object -First 1
	if (-not $i) { return 'нет пункта запуска' }
	Invoke-Click $i.X $i.Y; Start-Sleep 3
	$w = Get-Windows | Where-Object Title -eq 'Запустить приложение' | Select-Object -First 1
	if (-not $w) { return 'окно запуска не открылось' }
	if ((Target $w) -notmatch "^$Pc ") { Close-Window $w; return "получатель не тот: $(Target $w)" }
	Set-Front $w
	$e = Get-Elements $w | Where-Object Id -eq 'programSearch' | Select-Object -First 1
	Invoke-Click $e.X $e.Y; Send-Text 'cmd /c start %USERPROFILE%\veyon-lab-4.11.6-setup.exe'; Send-Keys '{ENTER}'; Start-Sleep 1
	$go = Get-Elements $w | Where-Object Id -eq 'runCommand' | Select-Object -First 1
	Invoke-Click $go.X $go.Y; Start-Sleep 5
	Enter-AdminPassword $Pc
}
function Update-One([string]$Pc) {
	Close-Window (Get-Windows | Where-Object Title -eq 'Обновить Veyon' | Select-Object -First 1)
	Close-Window (Get-Viewer)
	$main = Get-Main; Set-Front $main
	Invoke-Element -Id 'nav1' -Window $main; Start-Sleep 1
	$card = Find-Card $Pc
	Invoke-Click $card.X $card.Y; Start-Sleep 1
	if ((Get-Elements $main | Where-Object Id -eq 'counter').Name -ne 'Выбран 1 ПК') { return 'выбран не один ПК' }
	Invoke-Element -Id 'nav2' -Window $main; Start-Sleep 2
	Invoke-Element -Id 'updateVeyon' -Window $main; Start-Sleep 3
	$p = Get-Popup; Set-Front $p
	Send-Text $script:Installer; Send-Keys '{ENTER}'; Start-Sleep 4
	$w = Get-Popup
	if ((Target $w) -notmatch "^$Pc ") { return "получатель не тот: $(Target $w)" }
	$go = Get-Elements $w | Where-Object Id -eq 'runCommand' | Select-Object -First 1
	Set-Front $w; Invoke-Click $go.X $go.Y
	foreach ($i in 1..12) {
		Start-Sleep 8
		$x = Get-Windows | Where-Object Title -eq 'Обновить Veyon' | Select-Object -First 1
		$items = @(Get-Elements $x | Where-Object { $_.Type -in 'Text','TreeItem' -and $_.Name } | ForEach-Object { $_.Name })
		if ($items -match 'Готово 1 из 1') { $j = [array]::IndexOf($items, $Pc); $r = ($items | Where-Object { $_ -match '^(OK|ОШИБКА)' } | Select-Object -First 1); return $r.Substring(0, [Math]::Min(110, $r.Length)) }
	}
	'нет ответа'
}
Add-Type -Namespace W -Name U -MemberDefinition '[DllImport("user32.dll")] public static extern void keybd_event(byte b, byte s, uint f, UIntPtr e);' -ErrorAction SilentlyContinue
Add-Type -Namespace W -Name M -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, int d, UIntPtr e);' -ErrorAction SilentlyContinue

# выбрать все ПК кабинета, кроме ПК преподавателя; roomY — строка кабинета в списке (605: 288, 606: 328, 609: 448, 604: 248)
function Select-Room([int]$RoomY, [string]$Teacher) {
	$main = Get-Main; Set-Front $main
	Invoke-Element -Id 'nav1' -Window $main; Start-Sleep 1
	$s = Get-Elements $main | Where-Object Id -eq 'computersSearch' | Select-Object -First 1
	Invoke-Click $s.X $s.Y; Send-Ctrl 0x41; Send-Keys '{DEL}'; Start-Sleep 2
	$f = (Get-Elements $main | Where-Object Id -eq 'computersFilters').Name
	if ($f -match '·') {
		Invoke-Element -Id 'computersFilters' -Window $main; Start-Sleep -Milliseconds 900
		$r0 = Get-Elements (Get-Menu) | Where-Object Name -eq 'Сбросить фильтры' | Select-Object -First 1
		Invoke-Click $r0.X $r0.Y; Start-Sleep 3
	}
	Invoke-Click 391 124; Start-Sleep 1
	Invoke-Click 386 $RoomY; Start-Sleep 7
	Invoke-Element -Id 'selectAll' -Window $main; Start-Sleep 2
	if ((Get-Elements $main | Where-Object Id -eq 'counter').Name -notmatch '^Выбрано') { Invoke-Element -Id 'selectAll' -Window $main; Start-Sleep 2 }
	[W.M]::SetCursorPos(1200, 700) | Out-Null
	foreach ($i in 1..8) { [W.M]::mouse_event(0x0800, 0, 0, -360, [UIntPtr]::Zero); Start-Sleep -Milliseconds 200 }
	Start-Sleep 2
	$t = Get-Elements $main | Where-Object { $_.Id -eq 'computerMonitoringWidget' -and $_.Name -match [regex]::Escape($Teacher) } | Select-Object -First 1
	if ($t) { [W.U]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero); Invoke-Click $t.X $t.Y; [W.U]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero); Start-Sleep 1 }
	(Get-Elements $main | Where-Object Id -eq 'counter').Name
}

# «Обновить Veyon» выбранным ПК; возвращает таблицу результатов
function Update-Selected([string]$Expect, [string]$Prefix) {
	$main = Get-Main; Set-Front $main
	Invoke-Element -Id 'nav2' -Window $main; Start-Sleep 2
	Invoke-Element -Id 'updateVeyon' -Window $main; Start-Sleep 3
	$p = Get-Popup; Set-Front $p
	Send-Text $script:Installer; Send-Keys '{ENTER}'; Start-Sleep 4
	$w = Get-Popup
	if ((Target $w) -notmatch $Expect) { throw "получатели не те: $(Target $w)" }
	$go = Get-Elements $w | Where-Object Id -eq 'runCommand' | Select-Object -First 1
	Set-Front $w; Invoke-Click $go.X $go.Y
	foreach ($i in 1..40) {
		Start-Sleep 15
		$x = Get-Windows | Where-Object Title -eq 'Обновить Veyon' | Select-Object -First 1
		if (-not $x) { continue }
		$t = @(Get-Elements $x | Where-Object { $_.Type -eq 'Text' -and $_.Name -match 'Готово' } | ForEach-Object { $_.Name })
		if ($t -match 'Готово (\d+) из \1\b') { "$(Get-Date -Format HH:mm:ss) $t"; break }
	}
	$x = Get-Windows | Where-Object Title -eq 'Обновить Veyon' | Select-Object -First 1; Set-Front $x
	$all = @{}
	foreach ($pass in 1..10) {
		$items = @(Get-Elements $x | Where-Object { $_.Type -in 'TreeItem','Text' -and $_.Name } | ForEach-Object { $_.Name })
		for ($i = 0; $i -lt $items.Count; $i++) { if ($items[$i] -match "$Prefix\d+$") { $all[$items[$i]] = $items[$i+1] } }
		[W.M]::SetCursorPos($x.X + 400, $x.Y + 300) | Out-Null
		foreach ($k in 1..3) { [W.M]::mouse_event(0x0800, 0, 0, -360, [UIntPtr]::Zero); Start-Sleep -Milliseconds 150 }
		Start-Sleep -Milliseconds 400
	}
	Close-Window $x
	"ПК в списке: $($all.Count); OK: $(@($all.GetEnumerator() | Where-Object { $_.Value -match '^OK' }).Count)"
	$all.GetEnumerator() | Sort-Object Name | Where-Object { $_.Value -notmatch '^OK' } | ForEach-Object { "$($_.Name) : $($_.Value.Substring(0, [Math]::Min(80, $_.Value.Length)))" }
}
# панель управления для выбранных ПК: набор «Мой набор» + питание; step: 'set' или 'power'
function Open-Panel([string]$Nav) {
	$main = Get-Main; Set-Front $main
	Invoke-Element -Id 'nav1' -Window $main; Start-Sleep 1
	Invoke-Element -Id 'controlPanel' -Window $main; Start-Sleep 4
	$w = Get-Windows | Where-Object Title -like '*Панель управления' | Select-Object -First 1; Set-Front $w
	if ($Nav -eq 'power') { Invoke-Click 478 351; Start-Sleep 3 }
	foreach ($k in 1..60) { Start-Sleep 5; $sum = (Get-Elements $w | Where-Object { $_.Id -eq 'panelSummary' }).Name; if ($sum -notmatch 'собираются') { break } }
	"сводка: $sum"
	$w
}

function Confirm-Apply {
	foreach ($k in 1..10) {
		Start-Sleep 2
		$d = Get-Windows | Where-Object { $_.Title -like '*Панель управления' -and $_.Width -lt 700 } | Select-Object -First 1
		if (-not $d) { $d = @(Get-Windows | Where-Object { $_.Title -like '*Панель управления' }) | Where-Object { (Texts $_) -match 'Применить изменения\?' } | Select-Object -First 1 }
		if ($d) { break }
	}
	if (-not $d) { throw 'нет окна подтверждения' }
	Set-Front $d
	$txt = (Texts $d) -replace '\s+', ' '
	$b = Get-Elements $d | Where-Object { $_.Type -eq 'Button' -and $_.Name -eq 'Применить' } | Select-Object -First 1
	$txt.Substring(0, [Math]::Min(400, $txt.Length))
	Invoke-Click $b.X $b.Y
}
# выставить «никогда» для монитора и сна от сети; возвращает, сколько изменений отправлено
function Set-PowerNever($w) {
	Set-Front $w
	$edits = @(Get-Elements $w | Where-Object { $_.Id -eq 'edit' -and $_.Enabled } | Sort-Object Y)
	if ($edits.Count -lt 2) { return 'поля не найдены' }
	Invoke-Click $edits[0].X $edits[0].Y; Send-Ctrl 0x41; Send-Text '0'; Send-Keys '{TAB}'; Start-Sleep 1
	Send-Ctrl 0x41; Send-Text '0'; Send-Keys '{TAB}'; Start-Sleep 1
	$ch = (Get-Elements $w | Where-Object { $_.Type -eq 'Text' -and $_.Name -match '^Изменения' } | Select-Object -First 1).Name
	if (-not $ch) { return 'уже везде «никогда»: менять нечего' }
	# галочка «Запомнить для новых ПК» не нужна
	$box = Get-Elements $w | Where-Object { $_.Type -eq 'CheckBox' -and $_.Name -match 'Запомнить' } | Select-Object -First 1
	if ($box) { Invoke-Click $box.X $box.Y; Start-Sleep 1 }
	$ap = Get-Elements $w | Where-Object { $_.Id -eq 'panelApply' } | Select-Object -First 1
	Invoke-Click $ap.X $ap.Y
	"$ch → " + (Confirm-Apply)
}
function Install-One([string]$Pc) {
	Close-Window (Get-Viewer)
	$main = Get-Main; Set-Front $main
	$card = Find-Card $Pc
	Invoke-Click $card.X $card.Y; Start-Sleep 1
	if ((Get-Elements $main | Where-Object Id -eq 'counter').Name -ne 'Выбран 1 ПК') { return 'выбран не один ПК' }
	Invoke-Element -Id 'groupFiles' -Window $main; Start-Sleep -Milliseconds 900
	$i = Get-Elements (Get-Menu) | Where-Object Name -match '^Отправить' | Select-Object -First 1
	Invoke-Click $i.X $i.Y; Start-Sleep 3
	$w = Get-Windows | Where-Object Title -match '^Отправить' | Select-Object -First 1; Set-Front $w
	if ((Target $w) -notmatch "^$Pc ") { Close-Window $w; return "получатель не тот (файл): $(Target $w)" }
	Invoke-Element -Id 'addFiles' -Window $w; Start-Sleep 2
	Send-Text $script:Installer; Send-Keys '{ENTER}'; Start-Sleep 3
	$w = Get-Windows | Where-Object Title -match '^Отправить' | Select-Object -First 1; Set-Front $w
	$dest = Get-Elements $w | Where-Object { $_.Type -eq 'Edit' } | Select-Object -First 1
	Invoke-Click $dest.X $dest.Y; Send-Ctrl 0x41; Send-Text 'VeyonUpdate'; Start-Sleep 1
	# старый установщик на ПК не должен остаться: без этой галочки «существует» принималось за успех и запускалась прежняя версия
	Invoke-Element -Id 'transferOptions' -Window $w; Start-Sleep 1
	$over = Get-Elements $w | Where-Object Id -eq 'overwrite' | Select-Object -First 1
	if (-not $over) { Close-Window $w; return 'нет галочки «Заменять существующие файлы»' }
	Invoke-Click $over.X $over.Y; Start-Sleep 1
	if ((Target $w) -notmatch "^$Pc ") { Close-Window $w; return 'получатель не тот' }
	$go = Get-Elements $w | Where-Object Id -eq 'runCommand' | Select-Object -First 1
	Invoke-Click $go.X $go.Y
	$ok = $false
	$t = ''
	foreach ($k in 1..150) { Start-Sleep 5; try { $t = (Get-Elements $w | Where-Object { $_.Type -eq 'Text' } | ForEach-Object { $_.Name }) -join ' | ' } catch { continue }; if ($t -match 'Отправка завершена') { $ok = $true; break }; if ($t -match 'существует') { $ok = $true; break }; if ($t -match 'ошибк|Не удалось') { break } }
	try { Close-Window $w } catch {}; Start-Sleep 1
	if (-not $ok) { return "файл не передан: $($t.Substring(0,[Math]::Min(150,$t.Length)))" }
	Set-Front $main
	Invoke-Click $card.X $card.Y; Start-Sleep 1
	Invoke-Element -Id 'groupPrograms' -Window $main; Start-Sleep -Milliseconds 900
	$i = Get-Elements (Get-Menu) | Where-Object Name -match '^Запустить' | Select-Object -First 1
	Invoke-Click $i.X $i.Y; Start-Sleep 3
	$w = Get-Windows | Where-Object Title -match '^Запустить' | Select-Object -First 1
	if ((Target $w) -notmatch "^$Pc ") { Close-Window $w; return "получатель не тот (запуск): $(Target $w)" }
	Set-Front $w
	$e = Get-Elements $w | Where-Object Id -eq 'programSearch' | Select-Object -First 1
	Invoke-Click $e.X $e.Y; Send-Text 'cmd /c start %USERPROFILE%\VeyonUpdate\veyon-lab-4.11.6-setup.exe'; Send-Keys '{ENTER}'; Start-Sleep 1
	$go = Get-Elements $w | Where-Object Id -eq 'runCommand' | Select-Object -First 1
	Invoke-Click $go.X $go.Y; Start-Sleep 6
	Enter-AdminPassword $Pc
}
function Run-Only([string]$Pc) {
	Close-Window (Get-Viewer)
	$main = Get-Main; Set-Front $main
	$card = Find-Card $Pc
	Invoke-Click $card.X $card.Y; Start-Sleep 1
	if ((Get-Elements $main | Where-Object Id -eq 'counter').Name -ne 'Выбран 1 ПК') { return 'выбран не один ПК' }
	Invoke-Element -Id 'groupPrograms' -Window $main; Start-Sleep -Milliseconds 900
	$i = Get-Elements (Get-Menu) | Where-Object Name -match '^Запустить' | Select-Object -First 1
	if (-not $i) { return 'нет пункта запуска' }
	Invoke-Click $i.X $i.Y; Start-Sleep 3
	$w = Get-Windows | Where-Object Title -match '^Запустить' | Select-Object -First 1
	if (-not $w) { return 'окно запуска не открылось' }
	if ((Target $w) -notmatch "^$Pc ") { Close-Window $w; return "получатель не тот: $(Target $w)" }
	Set-Front $w
	$e = Get-Elements $w | Where-Object Id -eq 'programSearch' | Select-Object -First 1
	Invoke-Click $e.X $e.Y; Send-Text 'cmd /c start %USERPROFILE%\VeyonUpdate\veyon-lab-4.11.6-setup.exe'; Send-Keys '{ENTER}'; Start-Sleep 1
	$go = Get-Elements $w | Where-Object Id -eq 'runCommand' | Select-Object -First 1
	Invoke-Click $go.X $go.Y; Start-Sleep 6
	Enter-AdminPassword $Pc
}

# только чтение: какие ПК отвечают по Veyon (11100) и WinRM (5985); на ПК ничего не меняется
function Test-Ports([string[]]$Names) {
	$probe = foreach ($n in $Names) {
		$i = [pscustomobject]@{ Name = $n; W = [Net.Sockets.TcpClient]::new(); V = [Net.Sockets.TcpClient]::new(); A = $null; B = $null }
		try { $i.A = $i.W.ConnectAsync($n, 5985); $i.B = $i.V.ConnectAsync($n, 11100) } catch {}
		$i
	}
	Start-Sleep -Seconds 6
	foreach ($i in $probe) {
		[pscustomobject]@{ Name = $i.Name; WinRM = [bool]($i.A -and $i.A.Status -eq 'RanToCompletion'); Veyon = [bool]($i.B -and $i.B.Status -eq 'RanToCompletion') }
		$i.W.Dispose(); $i.V.Dispose()
	}
}
