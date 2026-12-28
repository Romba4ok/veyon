# Управление окнами Veyon CCU для сквозных проверок: . .\gui.ps1
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Drawing, System.Windows.Forms
Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class Win {
	public delegate bool EnumProc(IntPtr h, IntPtr l);
	[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
	[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
	[DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
	[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
	[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
	[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
	[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
	[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
	[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
	[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
	[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
	[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
	[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
	[DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
	[StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
	[DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
	[DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, int data, UIntPtr extra);
	public static List<IntPtr> WindowsOf(uint pid) {
		var found = new List<IntPtr>();
		EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && IsWindowVisible(h)) found.Add(h); return true; }, IntPtr.Zero);
		return found;
	}
}
'@
[void][Win]::SetProcessDPIAware()
$script:E2E = "$env:LOCALAPPDATA\Veyon-e2e"
$script:Shots = Join-Path (Split-Path $PSScriptRoot) 'screenshots'
New-Item -ItemType Directory -Force $script:Shots | Out-Null

function Get-Master { Get-Process veyon-master -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$script:E2E\*" } | Select-Object -First 1 }

# все видимые окна проверяемого Master, верхние первыми
function Get-Windows {
	$process = Get-Master
	if (-not $process) { return }
	foreach ($h in [Win]::WindowsOf($process.Id)) {
		$title = New-Object Text.StringBuilder 200
		[void][Win]::GetWindowText($h, $title, 200)
		$r = New-Object Win+RECT
		[void][Win]::GetWindowRect($h, [ref]$r)
		if ($r.Right - $r.Left -gt 40) { [pscustomobject]@{ Handle = $h; Title = $title.ToString(); X = $r.Left; Y = $r.Top; W = $r.Right - $r.Left; H = $r.Bottom - $r.Top } }
	}
}

function Save-Shot([string]$Name, $Window = (Get-Windows | Select-Object -First 1)) {
	$bitmap = New-Object Drawing.Bitmap $Window.W, $Window.H
	$graphics = [Drawing.Graphics]::FromImage($bitmap)
	$dc = $graphics.GetHdc()
	[void][Win]::PrintWindow($Window.Handle, $dc, 2)
	$graphics.ReleaseHdc($dc)
	$path = Join-Path $script:Shots "$Name.png"
	$bitmap.Save($path)
	$graphics.Dispose(); $bitmap.Dispose()
	$path
}

function Get-Elements($Window = (Get-Windows | Select-Object -First 1)) {
	$root = [Windows.Automation.AutomationElement]::FromHandle($Window.Handle)
	$all = $root.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
	foreach ($element in $all) {
		$c = $element.Current
		if ($c.IsOffscreen -or $c.BoundingRectangle.IsEmpty) { continue }
		[pscustomobject]@{
			Type = $c.ControlType.ProgrammaticName -replace '^ControlType\.'; Name = $c.Name; Id = ($c.AutomationId -split '\.')[-1]
			Enabled = $c.IsEnabled; X = [int]($c.BoundingRectangle.X + $c.BoundingRectangle.Width / 2)
			Y = [int]($c.BoundingRectangle.Y + $c.BoundingRectangle.Height / 2); Element = $element
		}
	}
}

function Set-Front($Window) {
	if ([Win]::GetForegroundWindow() -ne $Window.Handle) {
		# Windows не отдаёт передний план чужому процессу без недавнего ввода — нажимаем и отпускаем Alt
		[Win]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [Win]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
		[void][Win]::SetForegroundWindow($Window.Handle)
	}
	Start-Sleep -Milliseconds 200
}

# настоящий щелчок мышью по точке экрана; не щёлкает, если сверху чужое окно
function Invoke-Click([int]$X, [int]$Y, [switch]$Right, [switch]$Double) {
	$owner = 0
	$front = [Win]::GetForegroundWindow()
	[void][Win]::GetWindowThreadProcessId($front, [ref]$owner)
	if ($owner -ne (Get-Master).Id) { Set-Front (Get-Windows | Select-Object -First 1) }
	[void][Win]::GetWindowThreadProcessId([Win]::GetForegroundWindow(), [ref]$owner)
	if ($owner -ne (Get-Master).Id) { throw 'Master не на переднем плане, щелчок отменён' }
	[void][Win]::SetCursorPos($X, $Y)
	Start-Sleep -Milliseconds 120
	$under = [Win]::WindowFromPoint((New-Object Win+POINT -Property @{ X = $X; Y = $Y }))
	[void][Win]::GetWindowThreadProcessId($under, [ref]$owner)
	if ($owner -ne (Get-Master).Id) { throw "точку $X,$Y перекрывает чужое окно, щелчок отменён" }
	$down, $up = if ($Right) { 8, 16 } else { 2, 4 }
	foreach ($i in 1..$(if ($Double) { 2 } else { 1 })) {
		[Win]::mouse_event($down, 0, 0, 0, [UIntPtr]::Zero); [Win]::mouse_event($up, 0, 0, 0, [UIntPtr]::Zero)
		Start-Sleep -Milliseconds 60
	}
	Start-Sleep -Milliseconds 400
}

# щелчок по элементу по objectName (Id) или тексту
function Invoke-Element([string]$Id, [string]$Name, $Window = (Get-Windows | Select-Object -First 1)) {
	$found = @(Get-Elements $Window | Where-Object { ($Id -and $_.Id -eq $Id) -or ($Name -and $_.Name -eq $Name) })
	if (-not $found) { throw "нет элемента $Id$Name" }
	if (-not $found[0].Enabled) { throw "элемент $Id$Name недоступен" }
	Set-Front $Window
	Invoke-Click $found[0].X $found[0].Y
}

$script:TestPcUid = '{a7468c73-4758-53ad-92ff-998b115f78ca}'
$script:MasterConfig = "$env:APPDATA\Veyon\Config\VeyonMaster.json"

# копия настроек и отметка одного тестового ПК: остальные Master даже не подключает
function Start-TestMaster {
	if (Get-Process veyon-master -ErrorAction SilentlyContinue) { throw 'Master уже запущен' }
	$backup = "$env:LOCALAPPDATA\Veyon-e2e-backup\" + (Get-Date -Format 'yyyyMMdd-HHmmss')
	New-Item -ItemType Directory -Force $backup | Out-Null
	Copy-Item "$env:APPDATA\Veyon" "$backup\Veyon" -Recurse
	$json = Get-Content $script:MasterConfig -Raw -Encoding UTF8 | ConvertFrom-Json
	$json.UI.CheckedNetworkObjects = [pscustomobject]@{ JsonStoreArray = @($script:TestPcUid) }
	[IO.File]::WriteAllText($script:MasterConfig, ($json | ConvertTo-Json -Depth 20), (New-Object Text.UTF8Encoding($false)))
	Start-Process "$script:E2E\veyon-master.exe" -WorkingDirectory $script:E2E
	$timer = [Diagnostics.Stopwatch]::StartNew()
	while ($timer.Elapsed.TotalSeconds -lt 40 -and -not (Get-Windows)) { Start-Sleep -Milliseconds 300 }
	"окно через $([int]$timer.Elapsed.TotalMilliseconds) мс, копия настроек: $backup"
}

# список элементов окна одной таблицей
function Show-Elements($Window = (Get-Windows | Select-Object -First 1), [string[]]$Type) {
	Get-Elements $Window | Where-Object { -not $Type -or $_.Type -in $Type } | ForEach-Object {
		'{0} "{1}" #{2} @{3},{4}{5}' -f $_.Type, (($_.Name -replace '\s+', ' ')), $_.Id, $_.X, $_.Y, $(if ($_.Enabled) { '' } else { ' off' })
	}
}

function Show-Windows { Get-Windows | ForEach-Object { "'$($_.Title)' $($_.X),$($_.Y) $($_.W)x$($_.H)" } }

# счётчик получателей на панели команд
function Get-Counter($Window = (Get-Windows | Select-Object -Last 1)) { (Get-Elements $Window | Where-Object Id -eq 'counter').Name }

function Send-Keys([string]$Keys) { [Windows.Forms.SendKeys]::SendWait($Keys); Start-Sleep -Milliseconds 500 }

# ввод любого текста (кириллица, казахский) через буфер обмена
# Ctrl+клавиша по коду: SendKeys с русской раскладкой печатает букву вместо сочетания
function Send-Ctrl([byte]$Key) {
	[Win]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero); [Win]::keybd_event($Key, 0, 0, [UIntPtr]::Zero)
	[Win]::keybd_event($Key, 0, 2, [UIntPtr]::Zero); [Win]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero)
	Start-Sleep -Milliseconds 400
}
function Send-Text([string]$Text) { [Windows.Forms.Clipboard]::SetText($Text); Send-Ctrl 0x56 }

# щелчок в поле и замена содержимого
function Set-Field([string]$Id, [string]$Text, $Window = (Get-Windows | Select-Object -First 1)) {
	Invoke-Element -Id $Id -Window $Window
	Send-Ctrl 0x41; Send-Keys '{DEL}'
	if ($Text) { Send-Text $Text }
}

function Get-Main { Get-Windows | Where-Object Title -eq 'Veyon CCU' | Select-Object -First 1 }
function Get-Popup { Get-Windows | Where-Object Title -ne 'Veyon CCU' | Select-Object -First 1 }

# выделить единственную карточку тестового ПК и убедиться, что получатель ровно один
function Select-TestPc {
	$main = Get-Main
	$elements = Get-Elements $main
	$cards = @($elements | Where-Object { $_.Type -eq 'ListItem' -and $_.Id -eq 'computerMonitoringWidget' })
	if ($cards.Count -ne 1 -or $cards[0].Name -notlike '*604-pk-23*') { throw "ожидалась одна карточка 604-pk-23, есть: $($cards.Name -join '; ')" }
	if (($elements | Where-Object Id -eq 'counter').Name -ne 'Выбран 1 ПК') { Set-Front $main; Invoke-Click $cards[0].X $cards[0].Y }
	if ((Get-Elements $main | Where-Object Id -eq 'counter').Name -ne 'Выбран 1 ПК') { throw 'тестовый ПК не выделен' }
}

# команда из группы панели: выделить ПК, открыть группу, нажать пункт по названию
function Invoke-Command2([string]$Group, [string]$Item) {
	Select-TestPc
	Invoke-Element -Id $Group -Window (Get-Main)
	Start-Sleep -Milliseconds 800
	$menu = Get-Popup
	$found = Get-Elements $menu | Where-Object { $_.Name -eq $Item } | Select-Object -First 1
	if (-not $found) { throw "в группе $Group нет «$Item»: $((Get-Elements $menu).Name -join ' | ')" }
	Invoke-Click $found.X $found.Y
	Start-Sleep -Milliseconds 800
}

# пункты группы без нажатия
function Show-Group([string]$Group) {
	Invoke-Element -Id $Group -Window (Get-Main); Start-Sleep -Milliseconds 800
	$menu = Get-Popup
	"$Group : " + ((Get-Elements $menu | Where-Object Type -eq 'MenuItem' | ForEach-Object { $_.Name + $(if (-not $_.Enabled) { ' (off)' }) }) -join ' | ')
	Send-Keys '{ESC}'
}

# крупный снимок экрана тестового ПК: окно удалённого просмотра, открытое с карточки
function Get-StudentView([string]$Name) {
	Select-TestPc
	# кнопки «Просмотр»/«Управление» нарисованы на самой карточке, отдельных элементов у них нет
	$card = Get-Elements (Get-Main) | Where-Object { $_.Type -eq 'ListItem' -and $_.Id -eq 'computerMonitoringWidget' } | Select-Object -First 1
	Set-Front (Get-Main); Invoke-Click ($card.X - 45) ($card.Y + 73)
	Start-Sleep -Seconds 3
	$viewer = Get-Windows | Where-Object { $_.Title -ne 'Veyon CCU' } | Sort-Object { $_.W * $_.H } -Descending | Select-Object -First 1
	if (-not $viewer) { throw 'окно просмотра не открылось' }
	Save-Shot $Name $viewer
	[void][Win]::PostMessage($viewer.Handle, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
	Start-Sleep -Seconds 1
}

# демонстрация: «Урок → Демонстрация…», в окне выбора - режим и «Показать» (свой экран, источник - прошлый выбор);
# Mode как прежде: *FullScreen - на весь экран, иначе в окне. Без окна выбора (нет caspian-host и VNC) - сразу показ
function Invoke-Demo([string]$Mode) {
	Invoke-Element -Id 'groupLesson' -Window (Get-Main); Start-Sleep -Milliseconds 800
	$item = Get-Elements (Get-Popup) | Where-Object Id -eq 'Demo' | Select-Object -First 1
	if (-not $item) { throw 'нет команды «Демонстрация»' }
	Invoke-Click $item.X $item.Y
	$picker = $null
	for ($i = 0; $i -lt 20 -and -not $picker; $i++) { Start-Sleep -Milliseconds 500; $picker = Get-Windows | Where-Object Title -eq 'Демонстрация' | Select-Object -First 1 }
	if (-not $picker) { return }
	Start-Sleep 1
	Invoke-Element -Id $(if ($Mode -match 'FullScreen') { 'castFullscreen' } else { 'castWindowMode' }) -Window $picker
	Invoke-Element -Id 'castSourceGo' -Window $picker
	Start-Sleep -Seconds 1
}

# кадр экрана тестового ПК штатной кнопкой «Сделать снимок» (полное разрешение)
function Get-StudentShot([string]$Name) {
	Select-TestPc
	$folder = "$env:APPDATA\Veyon\Screenshots"
	$before = @(Get-ChildItem $folder -File -ErrorAction SilentlyContinue).Name
	Invoke-Element -Id 'screenshot' -Window (Get-Main)
	Start-Sleep -Seconds 2
	$popup = Get-Popup
	if ($popup) {
		"окно после снимка: $((Get-Elements $popup | Where-Object Type -eq 'Text').Name -join ' ')"
		$ok = Get-Elements $popup | Where-Object { $_.Type -eq 'Button' -and $_.Name -match 'OK|Да|Закрыть' } | Select-Object -First 1
		if ($ok) { Invoke-Click $ok.X $ok.Y }
	}
	$new = Get-ChildItem $folder -File | Where-Object { $_.Name -notin $before } | Select-Object -First 1
	if (-not $new) { throw 'файл снимка не появился' }
	Copy-Item $new.FullName (Join-Path $script:Shots "$Name.png") -Force
	"$($new.Name) -> $(Join-Path $script:Shots "$Name.png")"
}

function Close-Message { $p = Get-Popup; if ($p) { $ok = Get-Elements $p | Where-Object { $_.Name -eq 'OK' }; if ($ok) { Set-Front $p; Invoke-Click $ok.X $ok.Y; Start-Sleep -Milliseconds 500 } } }

# остановить идущий режим пунктом его группы
function Stop-Mode([string]$Group, [string]$Id) {
	Invoke-Element -Id $Group -Window (Get-Main); Start-Sleep -Milliseconds 900
	$item = Get-Elements (Get-Popup) | Where-Object Id -eq $Id | Select-Object -First 1
	if (-not $item) { throw "в группе $Group нет пункта $Id (не открыто ли окно сообщения?)" }
	Invoke-Click $item.X $item.Y; Start-Sleep -Seconds 3
}

# цвет точки на миниатюре тестового ПК (мгновенно, без окон сообщений)
function Get-ThumbColor {
	$main = Get-Main
	$card = Get-Elements $main | Where-Object { $_.Type -eq 'ListItem' -and $_.Id -eq 'computerMonitoringWidget' } | Select-Object -First 1
	$bitmap = New-Object Drawing.Bitmap $main.W, $main.H
	$graphics = [Drawing.Graphics]::FromImage($bitmap); $dc = $graphics.GetHdc()
	[void][Win]::PrintWindow($main.Handle, $dc, 2); $graphics.ReleaseHdc($dc)
	$color = $bitmap.GetPixel($card.X - 50 - $main.X, $card.Y - 46 - $main.Y)
	$graphics.Dispose(); $bitmap.Dispose()
	'{0},{1},{2}' -f $color.R, $color.G, $color.B
}

# сколько секунд до нужного цвета миниатюры
function Wait-Thumb([scriptblock]$Test, [int]$Timeout = 30) {
	$timer = [Diagnostics.Stopwatch]::StartNew()
	while ($timer.Elapsed.TotalSeconds -lt $Timeout) {
		$c = Get-ThumbColor
		if (& $Test $c) { return [math]::Round($timer.Elapsed.TotalSeconds, 1) }
		Start-Sleep -Milliseconds 400
	}
	"НЕТ за $Timeout с (цвет $c)"
}

function Get-Viewer { Get-Windows | Where-Object Title -like '*Удалённ*' | Select-Object -First 1 }
function Close-Window($Window) { if ($Window) { [void][Win]::PostMessage($Window.Handle, 0x10, [IntPtr]::Zero, [IntPtr]::Zero); Start-Sleep -Seconds 1 } }

# открыть диалог команды и вернуть его окно; получатель проверен перед открытием
function Open-CommandDialog([string]$Group, [string]$Item) {
	Close-Window (Get-Viewer)
	Set-Front (Get-Main)
	Invoke-Command2 $Group $Item
	Start-Sleep -Milliseconds 800
	$dialog = Get-Popup
	if (-not $dialog) { throw "окно «$Item» не открылось" }
	$dialog
}

# точка экрана ученика (1920×1080) -> точка на этом экране внутри окна просмотра
function ConvertTo-ViewerPoint([int]$X, [int]$Y, [int]$Width = 1920, [int]$Height = 1080) {
	$view = Get-Elements (Get-Viewer) | Where-Object Id -eq 'VncViewWidget' | Select-Object -First 1
	$r = $view.Element.Current.BoundingRectangle
	$scale = [Math]::Min([Math]::Min($r.Width / $Width, $r.Height / $Height), 1)
	[pscustomobject]@{
		X = [int]($r.X + ($r.Width - $Width * $scale) / 2 + $X * $scale)
		Y = [int]($r.Y + ($r.Height - $Height * $scale) / 2 + $Y * $scale)
	}
}

function Click-Student([int]$X, [int]$Y, [switch]$Right) {
	$p = ConvertTo-ViewerPoint $X $Y
	Invoke-Click $p.X $p.Y -Right:$Right
}

# открыть окно удалённого доступа кнопкой на карточке («Просмотр» или «Управление»)
function Open-Viewer([switch]$Control) {
	Close-Window (Get-Viewer)
	Set-Front (Get-Main); Select-TestPc
	$card = Get-Elements (Get-Main) | Where-Object { $_.Type -eq 'ListItem' -and $_.Id -eq 'computerMonitoringWidget' } | Select-Object -First 1
	Invoke-Click ($card.X + $(if ($Control) { 44 } else { -45 })) ($card.Y + 73)
	Start-Sleep -Seconds 4
	if (-not (Get-Viewer)) { throw 'окно удалённого доступа не открылось' }
	Get-Viewer
}

# все строки списка раздачи, включая прокрученные за край
function Get-TransferList {
	$d = Get-Windows | Where-Object Title -eq 'Раздать файлы'
	$root = [Windows.Automation.AutomationElement]::FromHandle($d.Handle)
	$root.FindAll('Descendants', [Windows.Automation.Condition]::TrueCondition) |
		Where-Object { $_.Current.ControlType.ProgrammaticName -eq 'ControlType.ListItem' -and $_.Current.AutomationId -like '*files*' } |
		ForEach-Object { $_.Current.Name }
}

# выбрать файлы в обычном окне Windows: пути вставляются только в поле «Имя файла»
function Add-TransferFiles([string[]]$Paths) {
	Invoke-Element -Id 'addFiles' -Window (Get-Windows | Where-Object Title -eq 'Раздать файлы')
	Start-Sleep -Seconds 2
	$picker = Get-Windows | Where-Object Title -eq 'Файлы для раздачи'
	if (-not $picker) { throw 'нет окна выбора' }
	$name = Get-Elements $picker | Where-Object Id -eq '1148' | Select-Object -First 1
	Set-Front $picker; Invoke-Click $name.X $name.Y
	Send-Ctrl 0x41; Send-Text (($Paths | ForEach-Object { '"' + $_ + '"' }) -join ' '); Send-Keys '{ENTER}'
	Start-Sleep -Seconds 1
	if (Get-Windows | Where-Object Title -eq 'Файлы для раздачи') { throw 'окно выбора не закрылось' }
}

# отправка только если в списке ровно ожидаемые файлы
function Start-Transfer([string[]]$Expected) {
	$listed = @(Get-TransferList)
	$difference = Compare-Object ($listed | Sort-Object) ($Expected | Sort-Object)
	if ($listed.Count -ne $Expected.Count -or $difference) { throw "список не тот, передача не запущена: $($listed -join '; ')" }
	Invoke-Element -Id 'runCommand' -Window (Get-Windows | Where-Object Title -eq 'Раздать файлы')
}
