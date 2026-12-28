# Исполнитель «Панели управления» на ученическом ПК. Запускается службой Veyon (SYSTEM), текст и запрос
# приходят через stdin, на диск не пишутся. Выполняются только операции из списков ниже: значения из запроса —
# данные, в код они не подставляются.
#
# Запрос:  { op: "query", category: "power", scope: "user" }
#          { op: "apply", scope: "user", changes: [ { id, value, key } ] }
#          { op: "key" }                                        открытый ключ, чтобы зашифровать пароль
#          { op: "password", account, data, forbid }            data — пароль, зашифрованный этим ключом
# Ответ:   { settings: [...], tables: [...], results: [...] }
param($Request)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$WarningPreference = 'SilentlyContinue'

class Unsupported : System.Exception { Unsupported([string]$m) : base($m) {} }
function Unsupported([string]$why) { throw [Unsupported]::new($why) }

$Settings = [ordered]@{}
$Tables = [ordered]@{}

# --- пользователь и его реестр ----------------------------------------------------------------------------

$script:user = $null
function Get-ActiveUser {
	if ($null -eq $script:user) {
		$name = (Get-CimInstance Win32_ComputerSystem).UserName
		$script:user = if ($name) {
			[pscustomobject]@{ Name = $name; Sid = ([Security.Principal.NTAccount]$name).Translate([Security.Principal.SecurityIdentifier]).Value }
		} else { $false }
	}
	if (-not $script:user) { Unsupported 'на компьютере никто не вошёл' }
	$script:user
}

function Get-AdminSids {
	@(Get-LocalGroupMember -SID 'S-1-5-32-544' -ErrorAction SilentlyContinue | ForEach-Object { $_.SID.Value })
}

# Кусты реестра, к которым применяется настройка: user — вошедший, all — все профили и будущие,
# students — все, кроме администраторов, и будущие. Незагруженные кусты подключаются на время запроса.
$script:loaded = @()
$script:only = $null	# один куст: чтение и возврат значения у конкретного пользователя
function Get-Hives([string]$scope) {
	if ($script:only) { return @($script:only) }
	if ($scope -eq 'user') { return @("Registry::HKEY_USERS\$((Get-ActiveUser).Sid)") }
	$admins = if ($scope -eq 'students') { Get-AdminSids } else { @() }
	$profiles = @(Get-ChildItem 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList' |
		Where-Object { $_.PSChildName -match '^S-1-(5-21|12-1)-' -and $admins -notcontains $_.PSChildName } |
		ForEach-Object { [pscustomobject]@{ Key = $_.PSChildName; File = Join-Path $_.GetValue('ProfileImagePath') 'NTUSER.DAT' } })
	$profiles += [pscustomobject]@{ Key = 'VeyonDefault'; File = "$env:SystemDrive\Users\Default\NTUSER.DAT" }
	foreach ($p in $profiles) {
		if (-not (Test-Path "Registry::HKEY_USERS\$($p.Key)")) {
			if (-not (Test-Path -LiteralPath $p.File)) { continue }
			$null = & reg.exe load "HKU\$($p.Key)" $p.File 2>&1
			if ($LASTEXITCODE -ne 0) { continue }
			$script:loaded += $p.Key
		}
		"Registry::HKEY_USERS\$($p.Key)"
	}
}

function Close-Hives {
	[GC]::Collect(); [GC]::WaitForPendingFinalizers()
	foreach ($key in $script:loaded) { $null = & reg.exe unload "HKU\$key" 2>&1 }
	$script:loaded = @()
}

# реестр читается через .NET: поставщик PowerShell на ключах HKLM:\SOFTWARE\Classes тратит больше секунды на одно значение.
# Открытый ключ закрывать, иначе подключённый куст пользователя не отключится
function Open-RegKey([string]$path) {
	$hive, $sub = ($path -replace '^Registry::', '' -replace '^HKLM:', 'HKEY_LOCAL_MACHINE' -replace '^HKCU:', 'HKEY_CURRENT_USER') -split '\\', 2
	$root = switch ($hive) {
		'HKEY_LOCAL_MACHINE' { [Microsoft.Win32.Registry]::LocalMachine }
		'HKEY_USERS' { [Microsoft.Win32.Registry]::Users }
		'HKEY_CURRENT_USER' { [Microsoft.Win32.Registry]::CurrentUser }
	}
	if ($null -eq $root) { return $null }
	try { $root.OpenSubKey($sub) } catch { $null }
}

function Get-Reg([string]$path, [string]$name, $default = $null) {
	$key = Open-RegKey $path
	if ($null -eq $key) { return $default }
	try {
		$value = $key.GetValue($(if ($name -eq '(default)') { '' } else { $name }), $null)
		if ($null -eq $value) { return $default }
		$value
	} finally { $key.Close() }
}

function Set-Reg([string]$path, [string]$name, $value, [string]$type = 'String') {
	if (-not (Test-Path -LiteralPath $path)) { New-Item -Path $path -Force | Out-Null }
	New-ItemProperty -LiteralPath $path -Name $name -Value $value -PropertyType $type -Force | Out-Null
}

function Remove-Reg([string]$path, [string]$name) {
	Remove-ItemProperty -LiteralPath $path -Name $name -ErrorAction SilentlyContinue
}

# значение в реестре пользователей: читается у вошедшего (или из профиля по умолчанию), пишется по области
function Get-UserReg([string]$sub, [string]$name, $default = $null) {
	$root = if ($script:only -or $script:scope -eq 'user') { @(Get-Hives 'user')[0] } else {
		try { "Registry::HKEY_USERS\$((Get-ActiveUser).Sid)" } catch { @(Get-Hives $script:scope)[-1] }
	}
	Get-Reg "$root\$sub" $name $default
}

function Set-UserReg([string]$sub, [string]$name, $value, [string]$type = 'String', [string]$scope = $script:scope) {
	foreach ($root in Get-Hives $scope) { Set-Reg "$root\$sub" $name $value $type }
}

# то, что из SYSTEM не сделать (окна и рабочий стол вошедшего), выполняется разовой задачей от его имени
function Invoke-InSession([string]$userName, [string]$code) {
	$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($code))
	$task = "VeyonRemoteSettings-$([guid]::NewGuid().ToString('N'))"
	try {
		$action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -WindowStyle Hidden -EncodedCommand $encoded"
		$principal = New-ScheduledTaskPrincipal -UserId $userName -LogonType Interactive
		Register-ScheduledTask -TaskName $task -Action $action -Principal $principal -Force | Out-Null
		Start-ScheduledTask -TaskName $task
		$timer = [Diagnostics.Stopwatch]::StartNew()
		do { Start-Sleep -Milliseconds 300 } while ((Get-ScheduledTask -TaskName $task).State -eq 'Running' -and $timer.Elapsed.TotalSeconds -lt 20)
	} finally {
		Unregister-ScheduledTask -TaskName $task -Confirm:$false -ErrorAction SilentlyContinue
	}
}

# обновить рабочий стол вошедшего пользователя
function Update-Desktop {
	$user = try { Get-ActiveUser } catch { return }
	$code = @'
Add-Type -Namespace Veyon -Name Shell -MemberDefinition '
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern bool SystemParametersInfo(int action, int param, string value, int flags);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, string l, uint flags, uint timeout, out IntPtr result);'
$wallpaper = (Get-ItemProperty 'HKCU:\Control Panel\Desktop').WallPaper
[Veyon.Shell]::SystemParametersInfo(20, 0, $wallpaper, 3) | Out-Null
rundll32.exe user32.dll,UpdatePerUserSystemParameters 1, True
$r = [IntPtr]::Zero
foreach ($area in 'ImmersiveColorSet', 'Policy', 'Environment') { [Veyon.Shell]::SendMessageTimeout([IntPtr]0xffff, 0x1A, [IntPtr]::Zero, $area, 2, 3000, [ref]$r) | Out-Null }
'@
	Invoke-InSession $user.Name $code
}

# --- описание настроек ------------------------------------------------------------------------------------

function Add-Setting([string]$category, [string]$group, [string]$id, [string]$title, [string]$type, [hashtable]$more) {
	$more.category = $category; $more.group = $group; $more.id = $id; $more.title = $title; $more.type = $type
	$Settings[$id] = $more
}

function Add-Table([string]$category, [string]$id, [string]$title, [string[]]$columns, [scriptblock]$rows, [hashtable]$actions = @{}) {
	$Tables[$id] = @{ category = $category; id = $id; title = $title; columns = $columns; rows = $rows; actions = $actions }
}

function New-Options([System.Collections.IDictionary]$map) {
	@($map.GetEnumerator() | ForEach-Object { @{ value = "$($_.Key)"; label = "$($_.Value)" } })
}

# переключатель в реестре пользователя: $on / $off — значения реестра для «включено» и «выключено»
function Add-UserSwitch([string]$category, [string]$group, [string]$id, [string]$title, [string]$sub, [string]$name, $on, $off, $default) {
	Add-Setting $category $group $id $title 'bool' @{
		user = $true; sub = $sub; name = $name; on = $on; off = $off; default = $default
		get = { param($s) (Get-UserReg $s.sub $s.name $s.default) -eq $s.on }
		set = { param($s, $v) Set-UserReg $s.sub $s.name $(if ($v) { $s.on } else { $s.off }) 'DWord' }
	}
}

# --- персонализация ---------------------------------------------------------------------------------------

$store = "$env:ProgramData\VeyonRemoteSettings"
function Initialize-Store {
	if (-not (Test-Path "$store\images")) { New-Item -ItemType Directory -Force "$store\images" | Out-Null }
	# пользователи только читают: иначе картинку можно было бы подменить
	$null = & icacls.exe $store /inheritance:r /grant '*S-1-5-18:(OI)(CI)F' '*S-1-5-32-544:(OI)(CI)F' '*S-1-5-32-545:(OI)(CI)RX' 2>&1
}

function Save-Image([string]$data) {
	$bytes = [Convert]::FromBase64String($data)
	if ($bytes.Length -lt 100 -or $bytes.Length -gt 12MB) { throw 'картинка пустая или слишком большая' }
	if (-not ($bytes[0] -eq 0xFF -and $bytes[1] -eq 0xD8)) { throw 'ожидалась картинка JPEG' }
	Initialize-Store
	$hash = [BitConverter]::ToString([Security.Cryptography.SHA1]::Create().ComputeHash($bytes)).Replace('-', '').ToLower()
	$path = "$store\images\$hash.jpg"
	[IO.File]::WriteAllBytes($path, $bytes)
	$path
}

Add-Setting personalization 'Рабочий стол' 'desk.wallpaper' 'Картинка рабочего стола' 'image' @{
	user = $true
	get = { Get-UserReg 'Control Panel\Desktop' 'WallPaper' '' }
	set = {
		param($s, $v)
		# значение — путь (откат) или base64 новой картинки
		$path = if ($v -eq 'default') { "$env:SystemRoot\Web\Wallpaper\Windows\img0.jpg" }
			elseif ($v.Length -lt 260 -and ($v -eq '' -or (Test-Path -LiteralPath $v))) { $v } else { Save-Image $v }
		Set-UserReg 'Control Panel\Desktop' 'WallPaper' $path
		$script:desktopChanged = $true
		$path
	}
}

$Styles = [ordered]@{ fill = 'Заполнение'; fit = 'По размеру'; stretch = 'Растянуть'; center = 'По центру'; tile = 'Замостить' }
$StyleValues = @{ fill = '10', '0'; fit = '6', '0'; stretch = '2', '0'; center = '0', '0'; tile = '0', '1' }
Add-Setting personalization 'Рабочий стол' 'desk.style' 'Как показывать картинку' 'choice' @{
	user = $true
	options = { New-Options $Styles }
	get = {
		$style = Get-UserReg 'Control Panel\Desktop' 'WallpaperStyle' '10'
		$tile = Get-UserReg 'Control Panel\Desktop' 'TileWallpaper' '0'
		if ($tile -eq '1') { 'tile' } else { @($StyleValues.Keys | Where-Object { $_ -ne 'tile' -and $StyleValues[$_][0] -eq $style })[0] }
	}
	set = {
		param($s, $v)
		Set-UserReg 'Control Panel\Desktop' 'WallpaperStyle' $StyleValues[$v][0]
		Set-UserReg 'Control Panel\Desktop' 'TileWallpaper' $StyleValues[$v][1]
		$script:desktopChanged = $true
	}
}

Add-Setting personalization 'Рабочий стол' 'desk.color' 'Цвет фона (виден без картинки)' 'color' @{
	user = $true
	get = {
		$rgb = (Get-UserReg 'Control Panel\Colors' 'Background' '0 0 0') -split ' '
		'#{0:X2}{1:X2}{2:X2}' -f [int]$rgb[0], [int]$rgb[1], [int]$rgb[2]
	}
	set = {
		param($s, $v)
		$parts = foreach ($i in 1, 3, 5) { [Convert]::ToInt32($v.Substring($i, 2), 16) }
		Set-UserReg 'Control Panel\Colors' 'Background' ($parts -join ' ')
		$script:desktopChanged = $true
	}
}

$Personalize = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Themes\Personalize'
$Themes = [ordered]@{ light = 'Светлая'; dark = 'Тёмная' }
foreach ($theme in @(@('theme.apps', 'Тема приложений', 'AppsUseLightTheme'), @('theme.system', 'Тема Windows', 'SystemUsesLightTheme'))) {
	Add-Setting personalization 'Цвета' $theme[0] $theme[1] 'choice' @{
		user = $true; name = $theme[2]
		options = { New-Options $Themes }
		get = { param($s) if ((Get-UserReg $Personalize $s.name 1) -eq 0) { 'dark' } else { 'light' } }
		set = { param($s, $v) Set-UserReg $Personalize $s.name ([int]($v -eq 'light')) 'DWord'; $script:desktopChanged = $true }
	}
}

Add-Setting personalization 'Цвета' 'theme.accent' 'Цвет акцента' 'color' @{
	user = $true
	get = {
		# DWORD старше 0x7FFFFFFF на части ПК читается числом без знака
		$raw = [long](Get-UserReg 'SOFTWARE\Microsoft\Windows\DWM' 'AccentColor' ([int]0xffd77800))
		$abgr = [BitConverter]::GetBytes([uint32]($raw -band 4294967295L))
		'#{0:X2}{1:X2}{2:X2}' -f $abgr[0], $abgr[1], $abgr[2]
	}
	set = {
		param($s, $v)
		$r, $g, $b = foreach ($i in 1, 3, 5) { [Convert]::ToByte($v.Substring($i, 2), 16) }
		$abgr = [BitConverter]::ToInt32([byte[]]($r, $g, $b, 0xff), 0)
		Set-UserReg 'SOFTWARE\Microsoft\Windows\DWM' 'AccentColor' $abgr 'DWord'
		Set-UserReg 'SOFTWARE\Microsoft\Windows\DWM' 'ColorizationColor' ([BitConverter]::ToInt32([byte[]]($b, $g, $r, 0xc4), 0)) 'DWord'
		Set-UserReg 'SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\Accent' 'AccentColorMenu' $abgr 'DWord'
		$script:desktopChanged = $true
	}
}

Add-UserSwitch personalization 'Заставка и блокировка' 'saver.on' 'Заставка включена' 'Control Panel\Desktop' 'ScreenSaveActive' '1' '0' '0'
$Settings['saver.on'].set = { param($s, $v) Set-UserReg $s.sub $s.name $(if ($v) { '1' } else { '0' }); $script:desktopChanged = $true }
Add-Setting personalization 'Заставка и блокировка' 'saver.minutes' 'Заставка через' 'number' @{
	user = $true; min = 1; max = 240; unit = 'мин'
	get = { [int]([int](Get-UserReg 'Control Panel\Desktop' 'ScreenSaveTimeOut' '900') / 60) }
	set = {
		param($s, $v)
		Set-UserReg 'Control Panel\Desktop' 'ScreenSaveTimeOut' "$([int]$v * 60)"
		# без файла заставки Windows ничего не покажет и не заблокирует экран
		foreach ($root in Get-Hives $script:scope) {
			if (-not (Get-Reg "$root\Control Panel\Desktop" 'SCRNSAVE.EXE')) { Set-Reg "$root\Control Panel\Desktop" 'SCRNSAVE.EXE' "$env:SystemRoot\System32\scrnsave.scr" }
		}
		$script:desktopChanged = $true
	}
}
Add-UserSwitch personalization 'Заставка и блокировка' 'saver.lock' 'Блокировать вход после заставки' 'Control Panel\Desktop' 'ScreenSaverIsSecure' '1' '0' '0'
$Settings['saver.lock'].set = { param($s, $v) Set-UserReg $s.sub $s.name $(if ($v) { '1' } else { '0' }); $script:desktopChanged = $true }

Add-Setting personalization 'Заставка и блокировка' 'lock.image' 'Картинка экрана блокировки' 'image' @{
	check = {
		$edition = (Get-Reg 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' 'EditionID')
		if ($edition -notmatch 'Enterprise|Education|IoTEnterprise') { Unsupported "политика экрана блокировки не действует в редакции $edition" }
	}
	get = { Get-Reg 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\Personalization' 'LockScreenImage' '' }
	set = {
		param($s, $v)
		$key = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\Personalization'
		if ($v -eq '') { Remove-Reg $key 'LockScreenImage'; return '' }
		$path = if ($v.Length -lt 260 -and (Test-Path -LiteralPath $v)) { $v } else { Save-Image $v }
		Set-Reg $key 'LockScreenImage' $path
		$path
	}
}

$Explorer = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\Advanced'
Add-Setting personalization 'Панель задач' 'taskbar.search' 'Поиск на панели задач' 'choice' @{
	user = $true
	options = { New-Options ([ordered]@{ '0' = 'Скрыт'; '1' = 'Значок'; '2' = 'Поле поиска' }) }
	get = { "$(Get-UserReg 'SOFTWARE\Microsoft\Windows\CurrentVersion\Search' 'SearchboxTaskbarMode' 2)" }
	set = { param($s, $v) Set-UserReg 'SOFTWARE\Microsoft\Windows\CurrentVersion\Search' 'SearchboxTaskbarMode' ([int]$v) 'DWord' }
}
Add-UserSwitch personalization 'Панель задач' 'taskbar.taskview' 'Кнопка «Представление задач»' $Explorer 'ShowTaskViewButton' 1 0 1
Add-UserSwitch personalization 'Панель задач' 'taskbar.small' 'Маленькие значки (Windows 10)' $Explorer 'TaskbarSmallIcons' 1 0 0
$Icons = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\HideDesktopIcons\NewStartPanel'
Add-UserSwitch personalization 'Значки рабочего стола' 'icons.computer' 'Этот компьютер' $Icons '{20D04FE0-3AEA-1069-A2D8-08002B30309D}' 0 1 1
Add-UserSwitch personalization 'Значки рабочего стола' 'icons.bin' 'Корзина' $Icons '{645FF040-5081-101B-9F08-00AA002F954E}' 0 1 0
Add-UserSwitch personalization 'Значки рабочего стола' 'icons.files' 'Папка пользователя' $Icons '{59031a47-3f72-44a7-89c5-5595fe6b30ee}' 0 1 1

# --- электропитание ---------------------------------------------------------------------------------------

function Invoke-Powercfg([string[]]$arguments) {
	$output = & powercfg.exe @arguments 2>&1
	if ($LASTEXITCODE -ne 0) { throw "powercfg: $("$output".Trim())" }
	$output
}

$script:schemes = $null
function Get-Schemes {
	if ($null -eq $script:schemes) {
		# текст powercfg переведён, поэтому берутся только GUID, имя в скобках и звёздочка
		$script:schemes = @(Invoke-Powercfg '/list' | ForEach-Object {
			if ("$_" -match '([0-9a-fA-F]{8}-[0-9a-fA-F-]{27})\s+\((.*)\)\s*(\*?)\s*$') {
				[pscustomobject]@{ Guid = $Matches[1]; Name = $Matches[2]; Active = $Matches[3] -eq '*' }
			}
		})
	}
	$script:schemes
}

# Схема с ПК преподавателя, которой здесь нет: Master прикладывает её файл (powercfg /export) и значения, отличные от
# «Сбалансированной». Сначала импорт файла с тем же GUID и именем; файл ссылается на параметры оборудования ПК
# преподавателя, и на другом ПК powercfg часто отказывает («Не удается найти файл») - тогда копия «Сбалансированной»
# с тем же GUID и именем и перенос значений (параметров, которых на этом ПК нет, пропускаются)
function Import-Scheme($change) {
	$name = "$($change.value)"
	$file = $change.scheme
	if (-not $file -or "$($file.name)" -ne $name -or (Get-Schemes | Where-Object Name -eq $name)) { return }
	$guid = "$($file.guid)"
	$free = $guid -match '^[0-9a-fA-F]{8}-[0-9a-fA-F-]{27}$' -and -not (Get-Schemes | Where-Object Guid -eq $guid)
	$created = $null
	if ($file.data) {
		$bytes = [Convert]::FromBase64String("$($file.data)")
		if ($bytes.Length -gt 0 -and $bytes.Length -le 512KB) {
			$path = Join-Path $env:TEMP "veyon-scheme-$([guid]::NewGuid()).pow"
			[IO.File]::WriteAllBytes($path, $bytes)
			# отказ powercfg при $ErrorActionPreference = 'Stop' приходит исключением: это не ошибка, а повод для запасного пути
			try {
				$output = if ($free) { Invoke-Powercfg '/import', $path, $guid } else { Invoke-Powercfg '/import', $path }
				$created = if ($free) { $guid } elseif ("$output" -match '[0-9a-fA-F]{8}-[0-9a-fA-F-]{27}') { $Matches[0] }
			} catch { $created = $null }
			finally { Remove-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue }
		}
	}
	if (-not $created) {
		$balanced = '381b4222-f694-41f0-9685-ff5bb260df2e'
		$output = if ($free) { Invoke-Powercfg '/duplicatescheme', $balanced, $guid } else { Invoke-Powercfg '/duplicatescheme', $balanced }
		if ("$output" -notmatch '[0-9a-fA-F]{8}-[0-9a-fA-F-]{27}') { throw 'схема не создана' }
		$created = $Matches[0]
		foreach ($v in @($file.values)) {
			if (@($v).Count -ne 4 -or "$($v[0])$($v[1])" -notmatch '^[\w-]+$') { continue }
			# параметра нет на этом ПК (другое оборудование) - пропускаем
			try { Invoke-Powercfg '/setacvalueindex', $created, "$($v[0])", "$($v[1])", "$([uint32]$v[2])" | Out-Null } catch { }
			try { Invoke-Powercfg '/setdcvalueindex', $created, "$($v[0])", "$($v[1])", "$([uint32]$v[3])" | Out-Null } catch { }
		}
	}
	Invoke-Powercfg '/changename', $created, $name | Out-Null
	$script:schemes = $null
	if (-not (Get-Schemes | Where-Object Name -eq $name)) { throw "схема «$name» не создалась" }
}

Add-Setting power 'Схема электропитания' 'power.scheme' 'Активная схема' 'choice' @{
	options = { @(Get-Schemes | ForEach-Object { @{ value = $_.Name; label = $_.Name } }) }
	get = { (Get-Schemes | Where-Object Active | Select-Object -First 1).Name }
	prepare = { param($s, $change) Import-Scheme $change }
	set = {
		param($s, $v)
		$scheme = Get-Schemes | Where-Object Name -eq $v | Select-Object -First 1
		if (-not $scheme) { Unsupported "на компьютере нет схемы «$v», а с ПК преподавателя её прислать не удалось" }
		Invoke-Powercfg '/setactive', $scheme.Guid | Out-Null
		$script:schemes = $null
	}
}
Add-Setting power 'Схема электропитания' 'power.newScheme' 'Создать копию активной схемы с именем' 'action' @{
	input = $true
	set = {
		param($s, $v)
		if (Get-Schemes | Where-Object Name -eq $v) { throw "схема «$v» уже есть" }
		$active = (Get-Schemes | Where-Object Active).Guid
		$copy = "$(Invoke-Powercfg '/duplicatescheme', $active)"
		if ($copy -notmatch '[0-9a-fA-F]{8}-[0-9a-fA-F-]{27}') { throw 'схема не создана' }
		Invoke-Powercfg '/changename', $Matches[0], $v | Out-Null
		$script:schemes = $null
	}
}

$script:power = @{}
function Get-PowerIndex([string]$sub, [string]$setting) {
	$key = "$sub/$setting"
	if (-not $script:power.ContainsKey($key)) {
		# /qh: скрытые настройки (кнопки, крышка) обычный /query не показывает
		$output = & powercfg.exe /qh SCHEME_CURRENT $sub $setting 2>&1
		# последние два шестнадцатеричных числа — значения от сети и от аккумулятора (подписи переведены)
		$numbers = @([regex]::Matches("$output", '0x([0-9a-fA-F]{8})') | ForEach-Object { [Convert]::ToUInt32($_.Groups[1].Value, 16) })
		$script:power[$key] = if ($LASTEXITCODE -eq 0 -and $numbers.Count -ge 2) { @($numbers[-2], $numbers[-1]) } else { $null }
	}
	if ($null -eq $script:power[$key]) { Unsupported 'этой настройки нет на компьютере' }
	$script:power[$key]
}

$script:battery = $null
function Test-Battery {
	if ($null -eq $script:battery) { $script:battery = @(Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue).Count -gt 0 }
	$script:battery
}

function Add-PowerSetting([string]$group, [string]$id, [string]$title, [string]$sub, [string]$setting, [hashtable]$more) {
	foreach ($source in 'ac', 'dc') {
		$copy = @{} + $more
		$copy.sub = $sub; $copy.setting = $setting; $copy.index = [int]($source -eq 'dc')
		$copy.check = if ($source -eq 'dc') { { if (-not (Test-Battery)) { Unsupported 'нет аккумулятора' } } } else { $null }
		$copy.get = { param($s) $v = (Get-PowerIndex $s.sub $s.setting)[$s.index]; if ($s.factor) { [int]($v / $s.factor) } else { "$v" } }
		$copy.set = {
			param($s, $v)
			$null = Get-PowerIndex $s.sub $s.setting
			$number = if ($s.factor) { [int]$v * $s.factor } else { [int]$v }
			Invoke-Powercfg $(if ($s.index) { '/setdcvalueindex' } else { '/setacvalueindex' }), 'SCHEME_CURRENT', $s.sub, $s.setting, "$number" | Out-Null
			Invoke-Powercfg '/setactive', 'SCHEME_CURRENT' | Out-Null
			$script:power = @{}
		}
		$suffix = if ($source -eq 'ac') { 'от сети' } else { 'от аккумулятора' }
		Add-Setting power $group "$id.$source" "$title — $suffix" $(if ($more.factor) { 'number' } else { 'choice' }) $copy
	}
}

$Buttons = { New-Options ([ordered]@{ '0' = 'Ничего'; '1' = 'Сон'; '2' = 'Гибернация'; '3' = 'Завершение работы' }) }
Add-PowerSetting 'Экран и сон' 'power.monitor' 'Выключать монитор через' SUB_VIDEO VIDEOIDLE @{ factor = 60; min = 0; max = 600; unit = 'мин (0 — никогда)' }
Add-PowerSetting 'Экран и сон' 'power.sleep' 'Спящий режим через' SUB_SLEEP STANDBYIDLE @{ factor = 60; min = 0; max = 600; unit = 'мин (0 — никогда)' }
Add-PowerSetting 'Экран и сон' 'power.hibernate' 'Гибернация через' SUB_SLEEP HIBERNATEIDLE @{ factor = 60; min = 0; max = 600; unit = 'мин (0 — никогда)' }
Add-Setting power 'Экран и сон' 'power.hibernation' 'Гибернация разрешена' 'bool' @{
	get = { (Get-Reg 'HKLM:\SYSTEM\CurrentControlSet\Control\Power' 'HibernateEnabled' 0) -eq 1 }
	set = { param($s, $v) Invoke-Powercfg '/hibernate', $(if ($v) { 'on' } else { 'off' }) | Out-Null }
}
Add-PowerSetting 'Кнопки и крышка' 'power.button' 'Кнопка питания' SUB_BUTTONS PBUTTONACTION @{ options = $Buttons }
Add-PowerSetting 'Кнопки и крышка' 'power.sleepbutton' 'Кнопка сна' SUB_BUTTONS SBUTTONACTION @{ options = $Buttons }
Add-PowerSetting 'Кнопки и крышка' 'power.lid' 'Закрытие крышки' SUB_BUTTONS LIDACTION @{ options = $Buttons }
Add-PowerSetting 'Оборудование' 'power.usb' 'Отключение USB для экономии' '2a737441-1930-4402-8d77-b2bebba308a3' '48e6b7a6-50f5-4782-a5d4-53bb8f07e226' @{ options = { New-Options ([ordered]@{ '0' = 'Запрещено'; '1' = 'Разрешено' }) } }
Add-PowerSetting 'Оборудование' 'power.disk' 'Отключать жёсткий диск через' SUB_DISK DISKIDLE @{ factor = 60; min = 0; max = 600; unit = 'мин (0 — никогда)' }
Add-PowerSetting 'Оборудование' 'power.procmin' 'Минимальное состояние процессора' SUB_PROCESSOR PROCTHROTTLEMIN @{ factor = 1; min = 0; max = 100; unit = '%' }
Add-PowerSetting 'Оборудование' 'power.procmax' 'Максимальное состояние процессора' SUB_PROCESSOR PROCTHROTTLEMAX @{ factor = 1; min = 5; max = 100; unit = '%' }
Add-PowerSetting 'Оборудование' 'power.pcie' 'Экономия питания PCI Express' SUB_PCIEXPRESS ASPM @{ options = { New-Options ([ordered]@{ '0' = 'Выключена'; '1' = 'Умеренная'; '2' = 'Максимальная' }) } }
Add-PowerSetting 'Оборудование' 'power.waketimers' 'Таймеры пробуждения' SUB_SLEEP RTCWAKE @{ options = { New-Options ([ordered]@{ '0' = 'Запрещены'; '1' = 'Разрешены'; '2' = 'Только важные' }) } }
Add-Setting power 'Оборудование' 'power.states' 'Доступные режимы сна' 'info' @{
	get = { (@(& powercfg.exe /a 2>&1) | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) -join "`n" }
}

# --- общие сведения ---------------------------------------------------------------------------------------

function Add-Info([string]$category, [string]$group, [string]$id, [string]$title, [scriptblock]$get) {
	Add-Setting $category $group $id $title 'info' @{ get = $get }
}

function Get-Os { if (-not $script:os) { $script:os = Get-CimInstance Win32_OperatingSystem }; $script:os }
function Test-RebootPending {
	(Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\WindowsUpdate\Auto Update\RebootRequired') -or
	(Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Component Based Servicing\RebootPending')
}

Add-Info home 'Обзор' 'home.os' 'Версия Windows' { "$((Get-Os).Caption -replace '^\D*Microsoft ', '') · сборка $((Get-Os).BuildNumber)" }
Add-Info home 'Обзор' 'home.user' 'Активный пользователь' { try { (Get-ActiveUser).Name } catch { 'никто не вошёл' } }
Add-Info home 'Обзор' 'home.uptime' 'Работает без перезагрузки' { $t = (Get-Date) - (Get-Os).LastBootUpTime; '{0} дн. {1} ч.' -f $t.Days, $t.Hours }
Add-Info home 'Обзор' 'home.disk' 'Свободно на системном диске' { $d = Get-PSDrive $env:SystemDrive[0]; '{0:N0} ГБ из {1:N0}' -f ($d.Free / 1GB), (($d.Free + $d.Used) / 1GB) }
Add-Info home 'Обзор' 'home.scheme' 'Схема электропитания' { (Get-Schemes | Where-Object Active).Name }
Add-Info home 'Обзор' 'home.reboot' 'Требуется перезагрузка' { if (Test-RebootPending) { 'да' } else { 'нет' } }

# --- приложения по умолчанию ------------------------------------------------------------------------------

# Записать выбор пользователя напрямую Windows не даёт (защита UserChoice), а политика сопоставлений действует
# лишь в домене. Защиту не обходим: программа выбирается в окнах самой Windows, которые прощёлкиваются на
# экране ученика в его сеансе. index — место категории на странице Windows 10 (-1 — там её нет)
$DefaultKinds = @(
	@('Приложения по умолчанию', 'def.browser', 'Веб-браузер', 'http', 5),
	@('Приложения по умолчанию', 'def.mail', 'Электронная почта', 'mailto', 0),
	@('Приложения по умолчанию', 'def.maps', 'Карты', 'bingmaps', 1),
	@('Приложения по умолчанию', 'def.audio', 'Музыкальный проигрыватель (.mp3)', '.mp3', 2),
	@('Приложения по умолчанию', 'def.photo', 'Просмотр фотографий (.jpg)', '.jpg', 3),
	@('Приложения по умолчанию', 'def.video', 'Видеопроигрыватель (.mp4)', '.mp4', 4),
	@('Типы файлов', 'def.pdf', 'Документы PDF', '.pdf', -1),
	@('Типы файлов', 'def.txt', 'Текстовые файлы (.txt)', '.txt', -1),
	@('Типы файлов', 'def.png', 'Картинки (.png)', '.png', -1),
	@('Типы файлов', 'def.zip', 'Архивы (.zip)', '.zip', -1),
	@('Типы файлов', 'def.docx', 'Документы (.docx)', '.docx', -1),
	@('Типы файлов', 'def.xlsx', 'Таблицы (.xlsx)', '.xlsx', -1),
	@('Типы файлов', 'def.pptx', 'Презентации (.pptx)', '.pptx', -1))

# названия вида «@{пакет?ms-resource://…}» и «@файл.dll,-номер» — так, как их показывает Windows
function Resolve-Name([string]$text) {
	if (-not $text.StartsWith('@')) { return $text }
	if (-not ('Veyon.Shlwapi' -as [type])) {
		Add-Type -Namespace Veyon -Name Shlwapi -MemberDefinition '[DllImport("shlwapi.dll", CharSet = CharSet.Unicode)] public static extern int SHLoadIndirectString(string source, System.Text.StringBuilder result, int size, IntPtr reserved);'
	}
	$result = New-Object Text.StringBuilder 512
	if ([Veyon.Shlwapi]::SHLoadIndirectString($text, $result, 512, [IntPtr]::Zero) -eq 0) { "$result" } else { '' }
}

# названия и списки программ читаются по одному разу: типов много, и без этого раздел открывался минутами
$script:progNames = @{}
$script:handlers = @{}
$script:registered = $null

function Get-ProgIdName([string]$id) {
	if (-not $script:progNames.ContainsKey($id)) { $script:progNames[$id] = "$(Find-ProgIdName $id)" }
	$script:progNames[$id]
}
function Find-ProgIdName([string]$id) {
	# у zip-папок Windows в окне выбора называет это «Проводник», а в файле программы — по-английски
	if ($id -eq 'CompressedFolder') { return 'Проводник' }
	$sid = (Get-ActiveUser).Sid
	foreach ($root in "Registry::HKEY_USERS\$($sid)_Classes", 'HKLM:\SOFTWARE\Classes') {
		foreach ($value in @((Get-Reg "$root\$id\Application" 'ApplicationName'), (Get-Reg "$root\$id\shell\open" 'FriendlyAppName'))) {
			$name = Resolve-Name "$value"
			if ($name) { return $name }
		}
		$command = Get-Reg "$root\$id\shell\open\command" '(default)'
		if ($command -match '^\s*"([^"]+\.exe)"' -or $command -match '^\s*(\S+\.exe)') {
			$file = [Environment]::ExpandEnvironmentVariables($Matches[1])
			$title = (Get-Item -LiteralPath $file -ErrorAction SilentlyContinue).VersionInfo.FileDescription
			return $(if ($title) { $title } else { Split-Path $file -Leaf })
		}
	}
	''
}

# программы для типа файла или ссылки: заявленные в Windows (для всех и поставленные только вошедшему) и те,
# что числятся в «Открыть с помощью»
# программы, объявившие себя в Windows, с их разделами реестра
function Get-RegisteredApps {
	if ($null -eq $script:registered) {
		$sid = (Get-ActiveUser).Sid
		$script:registered = @(foreach ($source in @(@('HKLM:', 'Machine'), @("Registry::HKEY_USERS\$sid", 'User'))) {
			$key = Open-RegKey "$($source[0])\SOFTWARE\RegisteredApplications"
			if (-not $key) { continue }
			$list = @($key.GetValueNames() | ForEach-Object { , @($_, "$($key.GetValue($_))") })
			$key.Close()
			foreach ($pair in $list) {
				$registered = $pair[0]
				$path = "$($source[0])\$($pair[1])"
				$entry = @{ registered = $registered; scope = $source[1]; path = $path; name = $null; types = @{} }
				foreach ($section in 'FileAssociations', 'URLAssociations') {
					$values = Open-RegKey "$path\$section"
					if ($values) {
						try { foreach ($type in $values.GetValueNames()) { $entry.types["$section $type"] = "$($values.GetValue($type))" } } finally { $values.Close() }
					}
				}
				$entry
			}
		})
	}
	$script:registered
}
function Get-Handlers([string]$type) {
	if (-not $script:handlers.ContainsKey($type)) { $script:handlers[$type] = @(Find-Handlers $type) }
	$script:handlers[$type]
}
function Find-Handlers([string]$type) {
	$sid = (Get-ActiveUser).Sid
	$section = if ($type.StartsWith('.')) { 'FileAssociations' } else { 'URLAssociations' }
	$found = [ordered]@{}
	foreach ($app in Get-RegisteredApps) {
		$progId = $app.types["$section $type"]
		if (-not $progId) { continue }
		if ($null -eq $app.name) {
			$app.name = Resolve-Name "$(Get-Reg $app.path 'ApplicationName')"
			if (-not $app.name) { $app.name = Get-ProgIdName $progId }
			if (-not $app.name) { $app.name = $app.registered -replace '[.-][0-9A-Z]{16,}$', '' }
		}
		if (-not $found.Contains($app.name)) { $found[$app.name] = @{ name = $app.name; progId = $progId; registered = $app.registered; scope = $app.scope } }
	}
	if ($type.StartsWith('.')) {
		foreach ($path in "Registry::HKEY_USERS\$sid\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$type\OpenWithProgids",
			"Registry::HKEY_USERS\$($sid)_Classes\$type\OpenWithProgids", "HKLM:\SOFTWARE\Classes\$type\OpenWithProgids") {
			$key = Open-RegKey $path
			if (-not $key) { continue }
			$progIds = @($key.GetValueNames())
			$key.Close()
			foreach ($progId in $progIds) {
				$name = if ($progId) { Get-ProgIdName $progId }
				# та же программа под именем файла («Word» и «Microsoft Word») вторым пунктом не нужна
				if ($name -and -not @($found.Keys | Where-Object { $_.Contains($name) -or $name.Contains($_) }).Count) {
					$found[$name] = @{ name = $name; progId = $progId; registered = ''; scope = '' }
				}
			}
		}
	}
	@($found.Values)
}

function Get-ChosenProgId([string]$type) {
	$sub = if ($type.StartsWith('.')) { "Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$type" }
		else { "Software\Microsoft\Windows\Shell\Associations\UrlAssociations\$type" }
	$key = "Registry::HKEY_USERS\$((Get-ActiveUser).Sid)\$sub"
	# новые сборки Windows 11 пишут выбор в UserChoiceLatest, а в UserChoice остаётся прежний
	$id = Get-Reg "$key\UserChoiceLatest\ProgId" 'ProgId'
	if ($id) { $id } else { Get-Reg "$key\UserChoice" 'ProgId' }
}

function Get-DefaultName([string]$type, $handlers) {
	$id = Get-ChosenProgId $type
	if (-not $id) { return 'не выбрано (Windows спросит при открытии)' }
	$known = $handlers | Where-Object { $_.progId -eq $id } | Select-Object -First 1
	if ($known) { return $known.name }
	$name = Get-ProgIdName $id
	# выбор остался, а самой программы уже нет: Windows при открытии спросит заново
	if ($name) { $name } elseif ($id -like 'AppX*') { 'программа удалена' } else { "не найдена: $(($id -split '\.')[0])" }
}

# выполняется в сеансе ученика. Windows 11: для браузера — кнопка на его странице, для остального — поиск типа
# и окно «Выберите приложение»; Windows 10 — списки на странице «Приложения по умолчанию»
$ChooseDefault = @'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type -Namespace Veyon -Name Input -MemberDefinition '
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
[DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
[DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint x, uint y, uint data, IntPtr extra);'
[Veyon.Input]::SetProcessDPIAware() | Out-Null
$A = [Windows.Automation.AutomationElement]
function Text([string]$b) { [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($b)) }
$name = Text '{name}'; $type = Text '{type}'; $registered = Text '{registered}'; $index = {index}

function Condition($property, $value) { New-Object Windows.Automation.PropertyCondition($property, $value) }
function Frames { $A::RootElement.FindAll('Children', (Condition $A::ClassNameProperty 'ApplicationFrameWindow')) }
# элемент в окнах приложений Windows; ждёт, пока появится
function Find($property, $value, [scriptblock]$suits = { $true }, $seconds = 8) {
	$until = (Get-Date).AddSeconds($seconds)
	do {
		foreach ($frame in Frames) {
			foreach ($e in $frame.FindAll('Descendants', (Condition $property $value))) { if (& $suits $e) { return $e } }
		}
		Start-Sleep -Milliseconds 400
	} while ((Get-Date) -lt $until)
}
# только щелчком мыши: программное нажатие эти кнопки не принимают
function Click($element) {
	if (-not $element) { throw 'нет элемента' }
	$pattern = $null
	if ($element.TryGetCurrentPattern([Windows.Automation.ScrollItemPattern]::Pattern, [ref]$pattern)) { $pattern.ScrollIntoView() }
	Start-Sleep -Milliseconds 700
	$r = $element.Current.BoundingRectangle
	if ($r.IsEmpty) { throw 'элемент не виден' }
	[Veyon.Input]::SetCursorPos([int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2)) | Out-Null
	[Veyon.Input]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero)
	[Veyon.Input]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
}
function Front { foreach ($frame in Frames) { [Veyon.Input]::SetForegroundWindow([IntPtr]$frame.Current.NativeWindowHandle) | Out-Null } }

$chooserBefore = @(Get-Process OpenWith -ErrorAction SilentlyContinue | ForEach-Object Id)
Get-Process SystemSettings -ErrorAction SilentlyContinue | Stop-Process -Force
try {
	if ([Environment]::OSVersion.Version.Build -lt 22000) {
		Start-Process 'ms-settings:defaultapps'
		if (Find $A::AutomationIdProperty 'SystemSettings_DefaultApps_Browser_Button' -seconds 12) {
			$buttons = @(foreach ($frame in Frames) {
				$frame.FindAll('Descendants', (Condition $A::ControlTypeProperty ([Windows.Automation.ControlType]::Button))) |
					Where-Object { $_.Current.AutomationId -like 'SystemSettings_DefaultApps_*_Button' -and $_.Current.AutomationId -notmatch '_App\d|Reset' } })
			$buttons = @($buttons | Sort-Object { $_.Current.BoundingRectangle.Y })
			# порядок категорий проверяется по браузеру: он последний из шести
			if ($buttons.Count -ge 6 -and $buttons[5].Current.AutomationId -eq 'SystemSettings_DefaultApps_Browser_Button') {
				Front
				Click $buttons[$index]
				Click (Find $A::NameProperty $name { param($e) $e.Current.AutomationId -like 'SystemSettings_DefaultApps_*_App*' })
			}
		}
	} elseif ($type -eq 'http' -and $registered) {
		Start-Process "ms-settings:defaultapps?registeredApp{scope}=$([Uri]::EscapeDataString($registered))"
		$button = Find $A::AutomationIdProperty 'SystemSettings_DefaultApps_DefaultBrowserAction_Button' -seconds 12
		Front
		Click $button
	} else {
		Start-Process 'ms-settings:defaultapps'
		$box = Find $A::AutomationIdProperty 'TextBox' -seconds 12
		$box.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).SetValue($type)
		# строка называется по-разному, если программа уже выбрана и если ещё нет
		$row = Find $A::ControlTypeProperty ([Windows.Automation.ControlType]::Group) { param($e) $e.Current.AutomationId -like 'SystemSettings_DefaultApps_SetAnyDefault*ButtonEntityItem' -and $e.Current.Name -like "$type,*" }
		Front
		Click ($row.FindFirst('Descendants', (Condition $A::AutomationIdProperty 'EntityItemButton')))
		# окно выбора принадлежит другому процессу: берём его от элемента с фокусом
		$list = $null
		$until = (Get-Date).AddSeconds(10)
		while (-not $list -and (Get-Date) -lt $until) {
			Start-Sleep -Milliseconds 500
			# поднимаемся от него до первого элемента, внутри которого есть список программ
			$e = $A::FocusedElement
			for ($depth = 0; $e -and -not $list -and $depth -lt 5; $depth++) {
				$list = $e.FindFirst('Descendants', (Condition $A::AutomationIdProperty 'OpenWith_GroupedAppList'))
				$dialog = $e
				$e = [Windows.Automation.TreeWalker]::RawViewWalker.GetParent($e)
			}
		}
		if (-not $list) { throw 'окно выбора не открылось' }
		$items = @($list.FindAll('Descendants', (Condition $A::ControlTypeProperty ([Windows.Automation.ControlType]::ListItem))))
		$item = $items | Where-Object { $_.Current.Name -eq $name } | Select-Object -First 1
		if (-not $item) { $item = $items | Where-Object { $_.Current.Name -like "$name*" } | Select-Object -First 1 }
		Click $item
		Click ($dialog.FindFirst('Descendants', (Condition $A::AutomationIdProperty 'OpenWith_SingleButton')))
	}
	Start-Sleep -Seconds 2
} finally {
	Get-Process SystemSettings -ErrorAction SilentlyContinue | Stop-Process -Force
	Get-Process OpenWith -ErrorAction SilentlyContinue | Where-Object { $chooserBefore -notcontains $_.Id } | Stop-Process -Force
}
'@

function Set-DefaultApp($kind, [string]$name) {
	$type = $kind[3]
	$handlers = Get-Handlers $type
	if ((Get-DefaultName $type $handlers) -eq $name) { return }
	$app = $handlers | Where-Object { $_.name -eq $name } | Select-Object -First 1
	if (-not $app) { Unsupported "на компьютере нет программы «$name» для этого типа" }
	if ($kind[4] -lt 0 -and [Environment]::OSVersion.Version.Build -lt 22000) { Unsupported 'на Windows 10 этот тип меняется только на самом компьютере' }
	$pack = { param($text) [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($text)) }
	$code = $ChooseDefault.Replace('{name}', (& $pack $app.name)).Replace('{type}', (& $pack $type)).Replace('{registered}', (& $pack $app.registered)).Replace('{scope}', $app.scope).Replace('{index}', "$($kind[4])")
	# сценарий не влезает в командную строку задачи, поэтому сжимается
	$memory = New-Object IO.MemoryStream
	$zip = New-Object IO.Compression.GZipStream($memory, [IO.Compression.CompressionMode]::Compress)
	$bytes = [Text.Encoding]::UTF8.GetBytes($code)
	$zip.Write($bytes, 0, $bytes.Length); $zip.Close()
	$start = "`$m=New-Object IO.MemoryStream(,[Convert]::FromBase64String('$([Convert]::ToBase64String($memory.ToArray()))'));iex (New-Object IO.StreamReader((New-Object IO.Compression.GZipStream(`$m,[IO.Compression.CompressionMode]::Decompress)),[Text.Encoding]::UTF8)).ReadToEnd()"
	$task = "VeyonRemoteSettings-$([guid]::NewGuid().ToString('N'))"
	try {
		$action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -WindowStyle Hidden -Command `"$start`""
		$principal = New-ScheduledTaskPrincipal -UserId (Get-ActiveUser).Name -LogonType Interactive
		Register-ScheduledTask -TaskName $task -Action $action -Principal $principal -Force | Out-Null
		Start-ScheduledTask -TaskName $task
		$timer = [Diagnostics.Stopwatch]::StartNew()
		do { Start-Sleep -Milliseconds 500 } while ((Get-ScheduledTask -TaskName $task).State -eq 'Running' -and $timer.Elapsed.TotalSeconds -lt 60)
	} finally {
		Unregister-ScheduledTask -TaskName $task -Confirm:$false -ErrorAction SilentlyContinue
	}
	if ((Get-ChosenProgId $type) -ne $app.progId -and (Get-DefaultName $type $handlers) -ne $name) {
		throw 'Windows не приняла выбор: экран заблокирован, за компьютером мешали или «Параметры» закрыты ограничением'
	}
}

foreach ($kind in $DefaultKinds) {
	Add-Setting defaults $kind[0] $kind[1] $kind[2] 'choice' @{
		kind = $kind
		check = { $null = Get-ActiveUser }
		options = {
			param($s)
			$handlers = Get-Handlers $s.kind[3]
			$map = [ordered]@{}
			$current = Get-DefaultName $s.kind[3] $handlers
			# текущее значение видно в списке, даже если это не программа («не выбрано»)
			if ($handlers.name -notcontains $current) { $map[$current] = $current }
			foreach ($h in $handlers) { $map[$h.name] = $h.name }
			New-Options $map
		}
		get = { param($s) Get-DefaultName $s.kind[3] (Get-Handlers $s.kind[3]) }
		set = { param($s, $v) Set-DefaultApp $s.kind "$v" }
	}
}
Add-Setting defaults 'Выбор приложений' 'def.open' 'Открыть окно выбора на экране ученика' 'action' @{
	check = { $null = Get-ActiveUser }
	set = {
		param($s, $v)
		# из службы окно пользователю не показать — разовая задача от его имени
		$task = "VeyonRemoteSettings-$([guid]::NewGuid().ToString('N'))"
		try {
			$action = New-ScheduledTaskAction -Execute 'explorer.exe' -Argument 'ms-settings:defaultapps'
			$principal = New-ScheduledTaskPrincipal -UserId (Get-ActiveUser).Name -LogonType Interactive
			Register-ScheduledTask -TaskName $task -Action $action -Principal $principal -Force | Out-Null
			Start-ScheduledTask -TaskName $task
			Start-Sleep -Seconds 2
		} finally {
			Unregister-ScheduledTask -TaskName $task -Confirm:$false -ErrorAction SilentlyContinue
		}
	}
}

# --- система ----------------------------------------------------------------------------------------------

Add-Setting system 'Компьютер' 'sys.name' 'Имя компьютера' 'text' @{
	reboot = $true
	get = { (Get-Reg 'HKLM:\SYSTEM\CurrentControlSet\Control\ComputerName\ComputerName' 'ComputerName') }
	set = {
		param($s, $v)
		if ($v -notmatch '^(?!\d+$)[A-Za-z0-9][A-Za-z0-9-]{0,14}$') { throw "имя «$v» не подходит: латиница, цифры и дефис, до 15 знаков" }
		if ((Get-CimInstance Win32_ComputerSystem).PartOfDomain) { Unsupported 'компьютер в домене — переименовывайте средствами домена' }
		Rename-Computer -NewName $v -Force | Out-Null
	}
}
Add-Info system 'Компьютер' 'sys.workgroup' 'Рабочая группа или домен' { $c = Get-CimInstance Win32_ComputerSystem; if ($c.PartOfDomain) { "домен $($c.Domain)" } else { $c.Workgroup } }
Add-Info system 'Компьютер' 'sys.os' 'Windows' { "$((Get-Os).Caption) ($((Get-Reg 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' 'EditionID'))), $((Get-Os).Version), $((Get-Os).OSArchitecture)" }
Add-Info system 'Оборудование' 'sys.cpu' 'Процессор' { (Get-CimInstance Win32_Processor | Select-Object -First 1).Name.Trim() }
Add-Info system 'Оборудование' 'sys.ram' 'Оперативная память' { '{0:N0} ГБ' -f ((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB) }
Add-Info system 'Оборудование' 'sys.gpu' 'Видеокарта' { (Get-CimInstance Win32_VideoController).Name -join ', ' }
Add-Info system 'Оборудование' 'sys.board' 'Материнская плата' { $b = Get-CimInstance Win32_BaseBoard; "$($b.Manufacturer) $($b.Product)" }
Add-Info system 'Оборудование' 'sys.bios' 'BIOS' { $b = Get-CimInstance Win32_BIOS; "$($b.SMBIOSBIOSVersion) от $('{0:dd.MM.yyyy}' -f $b.ReleaseDate)" }
Add-Info system 'Экран' 'sys.screen' 'Разрешение экрана' { (Get-CimInstance Win32_VideoController | Where-Object CurrentHorizontalResolution | ForEach-Object { "$($_.CurrentHorizontalResolution)×$($_.CurrentVerticalResolution)" }) -join ', ' }
Add-Info system 'Экран' 'sys.scale' 'Масштаб интерфейса' { $dpi = Get-UserReg 'Control Panel\Desktop\WindowMetrics' 'AppliedDPI' 96; "$([int]($dpi * 100 / 96)) %" }
$Settings['sys.scale'].user = $true
Add-Info system 'Дата и язык' 'sys.time' 'Дата и время на компьютере' { Get-Date -Format 'dd.MM.yyyy HH:mm' }
Add-Setting system 'Дата и язык' 'sys.timezone' 'Часовой пояс' 'choice' @{
	options = { @(Get-TimeZone -ListAvailable | ForEach-Object { @{ value = $_.Id; label = $_.DisplayName } }) }
	get = { (Get-TimeZone).Id }
	set = { param($s, $v) Set-TimeZone -Id $v }
}
Add-Info system 'Дата и язык' 'sys.ntp' 'Сервер времени' { Get-Reg 'HKLM:\SYSTEM\CurrentControlSet\Services\W32Time\Parameters' 'NtpServer' 'не задан' }
Add-Setting system 'Дата и язык' 'sys.timesync' 'Синхронизировать время сейчас' 'action' @{
	set = { Start-Service W32Time; $o = & w32tm.exe /resync /force 2>&1; if ($LASTEXITCODE -ne 0) { throw "$o".Trim() } }
}
Add-Info system 'Дата и язык' 'sys.language' 'Язык системы' { [Globalization.CultureInfo]::new([Convert]::ToInt32((Get-Reg 'HKLM:\SYSTEM\CurrentControlSet\Control\Nls\Language' 'InstallLanguage' '0409'), 16)).DisplayName }
Add-Info system 'Дата и язык' 'sys.region' 'Региональный формат' { Get-UserReg 'Control Panel\International' 'LocaleName' 'нет данных' }
$Settings['sys.region'].user = $true
Add-UserSwitch system 'Уведомления' 'sys.toasts' 'Уведомления приложений' 'SOFTWARE\Microsoft\Windows\CurrentVersion\PushNotifications' 'ToastEnabled' 1 0 1

# --- программы --------------------------------------------------------------------------------------------

function Get-Installed {
	Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction SilentlyContinue |
		Where-Object { $_.DisplayName -and $_.SystemComponent -ne 1 -and -not $_.ParentKeyName }
}

Add-Table programs 'apps' 'Установленные программы' @('Программа', 'Версия', 'Издатель', 'Тихое удаление') {
	Get-Installed | Sort-Object DisplayName | ForEach-Object {
		$quiet = $_.QuietUninstallString -or $_.PSChildName -match '^\{[0-9A-F-]{36}\}$' -and $_.WindowsInstaller -eq 1
		@{ key = $_.PSChildName; cells = @($_.DisplayName, "$($_.DisplayVersion)", "$($_.Publisher)", $(if ($quiet) { 'есть' } else { 'нет' })) }
	}
} @{
	'Удалить' = {
		param($key)
		$app = Get-Installed | Where-Object PSChildName -eq $key | Select-Object -First 1
		if (-not $app) { throw 'программы уже нет' }
		if ($app.DisplayName -match 'Veyon') { throw 'Veyon из панели не удаляется: пропадёт связь с компьютером' }
		if ($app.WindowsInstaller -eq 1 -and $key -match '^\{[0-9A-F-]{36}\}$') {
			$process = Start-Process msiexec.exe -ArgumentList "/x $key /qn /norestart" -PassThru
		} elseif ($app.QuietUninstallString) {
			$process = Start-Process cmd.exe -ArgumentList "/c `"$($app.QuietUninstallString)`"" -PassThru -WindowStyle Hidden
		} else { Unsupported 'у программы нет тихого удаления' }
		$null = $process.Handle
		if (-not $process.WaitForExit(600000)) { throw 'удаление не закончилось за 10 минут' }
		if ($process.ExitCode -notin 0, 3010) { throw "код $($process.ExitCode)" }
	}
}

$Approved = 'Microsoft\Windows\CurrentVersion\Explorer\StartupApproved'
function Get-Startup {
	foreach ($place in @(@('HKLM:\SOFTWARE', 'Run', 'все'), @('HKLM:\SOFTWARE', 'Run32', 'все'), @('USER', 'Run', 'пользователь'))) {
		$root = if ($place[0] -eq 'USER') { try { "Registry::HKEY_USERS\$((Get-ActiveUser).Sid)\SOFTWARE" } catch { continue } } else { $place[0] }
		$run = if ($place[1] -eq 'Run32') { "$root\WOW6432Node\Microsoft\Windows\CurrentVersion\Run" } else { "$root\Microsoft\Windows\CurrentVersion\Run" }
		if (-not (Test-Path $run)) { continue }
		foreach ($name in (Get-Item $run).Property) {
			$flag = Get-Reg "$root\$Approved\$($place[1])" $name
			[pscustomobject]@{ Name = $name; Command = Get-Reg $run $name; Where = $place[2]; Approved = "$root\$Approved\$($place[1])"
				Enabled = (-not $flag) -or ($flag[0] -band 1) -eq 0 }
		}
	}
}

function Set-Startup($key, [bool]$enabled) {
	$item = Get-Startup | Where-Object { "$($_.Where)|$($_.Name)" -eq $key } | Select-Object -First 1
	if (-not $item) { throw 'записи автозагрузки уже нет' }
	if ($item.Name -match 'Veyon') { throw 'автозагрузку Veyon менять нельзя' }
	if (-not $enabled -and $item.Name -match 'SecurityHealth|Defender|Windows Security') { throw 'защиту Windows из автозагрузки не выключаем' }
	$value = New-Object byte[] 12
	$value[0] = if ($enabled) { 2 } else { 3 }
	Set-Reg $item.Approved $item.Name $value 'Binary'
}

Add-Table programs 'startup' 'Автозагрузка' @('Название', 'Состояние', 'Для кого', 'Команда') {
	Get-Startup | ForEach-Object { @{ key = "$($_.Where)|$($_.Name)"; cells = @($_.Name, $(if ($_.Enabled) { 'включена' } else { 'выключена' }), $_.Where, "$($_.Command)") } }
} @{ 'Включить' = { param($key) Set-Startup $key $true }; 'Выключить' = { param($key) Set-Startup $key $false } }

Add-Table programs 'features' 'Компоненты Windows (включённые)' @('Компонент') {
	Get-CimInstance Win32_OptionalFeature -Filter 'InstallState=1' | Sort-Object Name | ForEach-Object { @{ key = $_.Name; cells = @($(if ($_.Caption) { $_.Caption } else { $_.Name })) } }
}

# --- сеть -------------------------------------------------------------------------------------------------

Add-Table network 'adapters' 'Сетевые адаптеры' @('Адаптер', 'Состояние', 'Скорость', 'MAC', 'IP / маска', 'Шлюз', 'DNS', 'DHCP', 'Профиль') {
	Get-NetAdapter -Physical | ForEach-Object {
		$ip = Get-NetIPAddress -InterfaceIndex $_.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue | Select-Object -First 1
		$config = Get-NetIPConfiguration -InterfaceIndex $_.ifIndex -ErrorAction SilentlyContinue
		$dns = (Get-DnsClientServerAddress -InterfaceIndex $_.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue).ServerAddresses -join ', '
		$dhcp = (Get-NetIPInterface -InterfaceIndex $_.ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue).Dhcp
		@{ key = $_.Name; cells = @("$($_.Name) ($($_.InterfaceDescription))", "$($_.Status)", "$($_.LinkSpeed)", "$($_.MacAddress)",
			$(if ($ip) { "$($ip.IPAddress)/$($ip.PrefixLength)" } else { '' }), "$($config.IPv4DefaultGateway.NextHop)", $dns, "$dhcp",
			"$((Get-NetConnectionProfile -InterfaceIndex $_.ifIndex -ErrorAction SilentlyContinue).NetworkCategory)") }
	}
}
$Inet = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Internet Settings'
Add-UserSwitch network 'Прокси' 'net.proxy' 'Использовать прокси-сервер' $Inet 'ProxyEnable' 1 0 0
Add-Setting network 'Прокси' 'net.proxyServer' 'Адрес прокси (адрес:порт)' 'text' @{
	user = $true
	get = { Get-UserReg $Inet 'ProxyServer' '' }
	set = { param($s, $v) if ($v -and $v -notmatch '^[\w.-]+:\d{1,5}$') { throw 'нужен вид адрес:порт' }; Set-UserReg $Inet 'ProxyServer' $v }
}
Add-Setting network 'Пробуждение по сети' 'net.wol' 'Wake-on-LAN (magic packet)' 'bool' @{
	get = {
		$p = Get-NetAdapter -Physical | Where-Object Status -eq 'Up' | Get-NetAdapterPowerManagement -ErrorAction SilentlyContinue | Select-Object -First 1
		if (-not $p -or "$($p.WakeOnMagicPacket)" -eq 'Unsupported') { Unsupported 'драйвер сетевой карты не поддерживает' }
		"$($p.WakeOnMagicPacket)" -eq 'Enabled'
	}
	set = {
		param($s, $v)
		Get-NetAdapter -Physical | Where-Object Status -eq 'Up' | Set-NetAdapterPowerManagement -WakeOnMagicPacket $(if ($v) { 'Enabled' } else { 'Disabled' }) -NoRestart
	}
}
Add-Info network 'Диагностика' 'net.diag' 'Проверка связи' {
	$config = Get-NetIPConfiguration | Where-Object IPv4DefaultGateway | Select-Object -First 1
	if (-not $config) { return 'нет шлюза' }
	$gateway = $config.IPv4DefaultGateway.NextHop
	$names = try { $null = [Net.Dns]::GetHostAddresses('www.msftconnecttest.com'); 'DNS отвечает' } catch { 'DNS не отвечает' }
	"шлюз $gateway $(if (Test-Connection $gateway -Count 1 -Quiet) { 'отвечает' } else { 'не отвечает' }); $names"
}

# --- учётные записи ---------------------------------------------------------------------------------------

function Set-Account($key, [bool]$enabled) {
	$account = Get-LocalUser -SID $key
	if (-not $enabled) {
		$admins = @(Get-LocalUser | Where-Object { $_.Enabled -and (Get-AdminSids) -contains $_.SID.Value })
		if ($admins.Count -le 1 -and $admins.SID.Value -contains $key) { throw 'это последняя включённая учётная запись администратора' }
		Disable-LocalUser -SID $account.SID
	} else { Enable-LocalUser -SID $account.SID }
}

# удаляется только сама запись: папка профиля и файлы пользователя остаются
function Remove-Account($key) {
	$account = Get-LocalUser -SID $key
	if ($account.SID.Value -match '-(500|501|503|504)$') { throw 'встроенную учётную запись удалять нельзя' }
	if ($account.Name -match '^(veyon|vlab)') { throw 'учётную запись службы Veyon удалять нельзя' }
	$active = try { (Get-ActiveUser).Sid } catch { $null }
	if ($active -and $active -eq $account.SID.Value) { throw 'под этой записью сейчас работают: сначала завершите сеанс' }
	$admins = @(Get-LocalUser | Where-Object { $_.Enabled -and (Get-AdminSids) -contains $_.SID.Value })
	if ($admins.SID.Value -contains $key -and $admins.Count -le 1) { throw 'это последняя включённая учётная запись администратора' }
	Remove-LocalUser -SID $account.SID
}

# --- уборка после пары: выход из браузеров. Файлы учеников не трогаются ----------------------------------

function Get-ProfileFolders {
	@(Get-ChildItem 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList' |
		Where-Object { $_.PSChildName -match '^S-1-(5-21|12-1)-' } | ForEach-Object { "$($_.GetValue('ProfileImagePath'))" })
}

function Close-Browsers {
	Get-Process chrome, msedge, firefox, browser, opera -ErrorAction SilentlyContinue | Stop-Process -Force
	Start-Sleep -Seconds 1
}

# программы пользователя: всё, что запущено в сеансах с рабочим столом и лежит не в папке Windows.
# Veyon, антивирусы и утилиты драйверов не трогаются
$SystemTools = @('notepad', 'mspaint', 'wordpad', 'write', 'cmd', 'powershell', 'pwsh', 'taskmgr', 'regedit', 'mmc', 'calc', 'magnify', 'snippingtool', 'charmap')
$KeepFolders = '\\(Veyon|Windows Defender|Kaspersky Lab|ESET|DrWeb|Dr\.Web|Avast Software|NVIDIA Corporation|AMD|Intel|Realtek)\\'
$script:closeFolders = $true

function Get-SessionProcesses {
	$sessions = @(Get-Process explorer -ErrorAction SilentlyContinue | ForEach-Object { $_.SessionId } | Sort-Object -Unique)
	Get-Process | Where-Object { $sessions -contains $_.SessionId }
}

# свой процесс ($PID) исключён: сценарий сам powershell и работает в сеансе ученика
function Get-UserPrograms {
	Get-SessionProcesses | Where-Object {
		$_.Id -ne $PID -and $_.Path -and $_.Name -notlike 'veyon*' -and $_.Path -notmatch $KeepFolders -and
		($SystemTools -contains $_.Name -or -not $_.Path.StartsWith("$env:SystemRoot\", [StringComparison]::OrdinalIgnoreCase))
	}
}

# сначала по-хорошему, из сеанса пользователя; там же закрываются окна проводника
function Close-Windows([int[]]$ids) {
	$user = try { Get-ActiveUser } catch { return }
	$code = if ($script:closeFolders) { '(New-Object -ComObject Shell.Application).Windows() | ForEach-Object { $_.Quit() }' } else { '' }
	if ($ids) { $code += "`nGet-Process -Id $($ids -join ',') -ErrorAction SilentlyContinue | ForEach-Object { `$null = `$_.CloseMainWindow() }" }
	try { Invoke-InSession $user.Name $code } catch {}
}

function Close-Programs {
	Close-Windows @(Get-UserPrograms | ForEach-Object { $_.Id })
	Start-Sleep -Seconds 3
	# что не закрылось само (спрашивает о сохранении, сидит в трее), завершается
	Get-UserPrograms | Stop-Process -Force -ErrorAction SilentlyContinue
	Start-Sleep -Milliseconds 700
	# msedgewebview2 — часть самой Windows (виджеты, поиск) и тут же запускается снова: это не программа ученика
	$left = @(Get-UserPrograms | Where-Object Name -ne 'msedgewebview2' | ForEach-Object { $_.Name } | Sort-Object -Unique)
	if ($left) { throw "не закрылись: $($left -join ', ')" }
}

# удаляются только перечисленные файлы самих браузеров
function Clear-Browsers([string[]]$chromium, [string[]]$firefox) {
	Close-Browsers
	$failed = 0
	foreach ($home_ in Get-ProfileFolders) {
		$folders = @()
		foreach ($root in 'AppData\Local\Google\Chrome\User Data', 'AppData\Local\Microsoft\Edge\User Data',
				'AppData\Local\Yandex\YandexBrowser\User Data', 'AppData\Roaming\Opera Software\Opera Stable',
				'AppData\Roaming\Opera Software\Opera GX Stable') {
			$path = Join-Path $home_ $root
			if (-not (Test-Path -LiteralPath $path)) { continue }
			$inner = @(Get-ChildItem -LiteralPath $path -Directory -Force -ErrorAction SilentlyContinue |
				Where-Object { $_.Name -eq 'Default' -or $_.Name -like 'Profile *' } | ForEach-Object { $_.FullName })
			foreach ($folder in @($path) + $inner) { $folders += @{ path = $folder; names = $chromium } }
		}
		$mozilla = Join-Path $home_ 'AppData\Roaming\Mozilla\Firefox\Profiles'
		if (Test-Path -LiteralPath $mozilla) {
			Get-ChildItem -LiteralPath $mozilla -Directory -Force | ForEach-Object { $folders += @{ path = $_.FullName; names = $firefox } }
		}
		foreach ($folder in $folders) {
			foreach ($name in $folder.names) {
				$file = Join-Path $folder.path $name
				if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { continue }
				try { Remove-Item -LiteralPath $file -Force } catch { $failed++ }
			}
		}
	}
	if ($failed) { throw "не удалось очистить файлов браузеров: $failed (браузер открыт снова?)" }
}

# раздел cleanup в панели не показывается: эти действия запускает кнопка «Навести порядок»
Add-Setting cleanup 'Порядок' 'clean.programs' 'Закрыть все программы и окна' 'action' @{
	danger = $true
	set = { Close-Programs }
}
Add-Setting cleanup 'Порядок' 'clean.signout' 'Выйти из аккаунтов и сайтов в браузерах' 'action' @{
	danger = $true
	set = { Clear-Browsers @('Network\Cookies', 'Network\Cookies-journal', 'Cookies', 'Cookies-journal', 'Web Data', 'Web Data-journal') `
		@('cookies.sqlite', 'cookies.sqlite-wal', 'signedInUser.json') }
}
Add-Setting cleanup 'Порядок' 'clean.passwords' 'Удалить сохранённые в браузерах пароли' 'action' @{
	danger = $true
	set = { Clear-Browsers @('Login Data', 'Login Data-journal', 'Login Data For Account', 'Login Data For Account-journal', 'Ya Passman Data') `
		@('logins.json', 'logins-backup.json') }
}

# --- пароль учётной записи --------------------------------------------------------------------------------
# Соединение Veyon само не шифруется, поэтому пароль приходит зашифрованным ключом этого компьютера.
# Ключ лежит в хранилище компьютера (доступ только системе и администраторам) до первой смены.

function Open-PasswordKey {
	$p = New-Object Security.Cryptography.CspParameters 24
	$p.KeyContainerName = 'VeyonPanelPassword'
	$p.Flags = [Security.Cryptography.CspProviderFlags]::UseMachineKeyStore
	New-Object Security.Cryptography.RSACryptoServiceProvider 2048, $p
}

# старый пароль не нужен: служба Veyon работает от имени системы
function Set-AccountPassword($request) {
	$rsa = Open-PasswordKey
	try { $plain = [Text.Encoding]::UTF8.GetString($rsa.Decrypt([Convert]::FromBase64String("$($request.data)"), $true)) }
	finally { $rsa.PersistKeyInCsp = $false; $rsa.Clear() }
	if (-not $plain) { throw 'пустой пароль' }
	$account = Get-LocalUser | Where-Object { $_.Name -eq "$($request.account)" }
	if (-not $account) { throw "учётной записи «$($request.account)» на компьютере нет" }
	$secure = New-Object Security.SecureString
	foreach ($c in $plain.ToCharArray()) { $secure.AppendChar($c) }
	Set-LocalUser -SID $account.SID -Password $secure
	Enable-LocalUser -SID $account.SID
	Set-LocalUser -SID $account.SID -UserMayChangePassword (-not $request.forbid)
}

Add-Table accounts 'users' 'Локальные пользователи' @('Имя', 'Состояние', 'Администратор', 'Последний вход', 'Тип') {
	$admins = Get-AdminSids
	Get-LocalUser | ForEach-Object {
		@{ key = $_.SID.Value; cells = @($_.Name, $(if ($_.Enabled) { 'включена' } else { 'отключена' }), $(if ($admins -contains $_.SID.Value) { 'да' } else { '' }),
			"$(if ($_.LastLogon) { '{0:dd.MM.yyyy HH:mm}' -f $_.LastLogon })", $(if ("$($_.PrincipalSource)" -eq 'Local') { 'локальная' } else { "$($_.PrincipalSource)" })) }
	}
} @{ 'Включить' = { param($key) Set-Account $key $true }; 'Отключить' = { param($key) Set-Account $key $false }; 'Удалить' = { param($key) Remove-Account $key } }
Add-Table accounts 'groups' 'Локальные группы' @('Группа', 'Участники') {
	Get-LocalGroup | ForEach-Object {
		$members = try { (Get-LocalGroupMember -SID $_.SID).Name -join ', ' } catch { 'не читается' }
		if ($members) { @{ key = $_.SID.Value; cells = @($_.Name, $members) } }
	}
}
Add-Table accounts 'sessions' 'Сеансы' @('Сеанс') {
	@(& query.exe user 2>&1) | Select-Object -Skip 1 | ForEach-Object { @{ key = "$_"; cells = @(("$_".Trim() -replace '\s{2,}', ' · ')) } }
}

# --- устройства -------------------------------------------------------------------------------------------

Add-Table devices 'problems' 'Устройства с ошибками драйвера' @('Устройство', 'Состояние') {
	Get-PnpDevice -PresentOnly | Where-Object Status -ne 'OK' | ForEach-Object { @{ key = $_.InstanceId; cells = @("$($_.FriendlyName)", "$($_.Status)") } }
}
Add-Table devices 'usb' 'USB-устройства' @('Устройство', 'Состояние') {
	Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'USB*' | ForEach-Object { @{ key = $_.InstanceId; cells = @("$($_.FriendlyName)", "$($_.Status)") } }
}
Add-Table devices 'monitors' 'Мониторы и звук' @('Устройство', 'Класс') {
	Get-PnpDevice -PresentOnly -Class Monitor, AudioEndpoint -ErrorAction SilentlyContinue | ForEach-Object { @{ key = $_.InstanceId; cells = @("$($_.FriendlyName)", "$($_.Class)") } }
}
Add-Table devices 'printers' 'Принтеры' @('Принтер', 'Порт', 'Драйвер') {
	Get-Printer | ForEach-Object { @{ key = $_.Name; cells = @($_.Name, "$($_.PortName)", "$($_.DriverName)") } }
} @{
	'По умолчанию' = {
		param($key)
		if (-not (Get-Printer -Name $key)) { throw 'принтера уже нет' }
		Set-UserReg 'SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows' 'LegacyDefaultPrinterMode' 1 'DWord' 'user'
		Set-UserReg 'SOFTWARE\Microsoft\Windows NT\CurrentVersion\Windows' 'Device' "$key,winspool,Ne00:" 'String' 'user'
	}
	'Удалить' = { param($key) Remove-Printer -Name $key }
}

# --- безопасность (только просмотр: защита из панели не отключается) --------------------------------------

Add-Table security 'firewall' 'Брандмауэр' @('Профиль', 'Состояние', 'Входящие по умолчанию') {
	Get-NetFirewallProfile | ForEach-Object { @{ key = $_.Name; cells = @("$($_.Name)", $(if ("$($_.Enabled)" -eq 'True') { 'включён' } else { 'выключен' }), "$($_.DefaultInboundAction)") } }
}
Add-Table security 'rules' 'Разрешающие входящие правила (включённые)' @('Правило', 'Профиль', 'Группа') {
	Get-NetFirewallRule -Enabled True -Direction Inbound -Action Allow | Sort-Object DisplayName | ForEach-Object { @{ key = $_.Name; cells = @($_.DisplayName, "$($_.Profile)", "$($_.DisplayGroup)") } }
}
Add-Info security 'Антивирус' 'sec.defender' 'Microsoft Defender' {
	$m = try { Get-MpComputerStatus } catch { Unsupported 'Defender недоступен' }
	"защита $(if ($m.RealTimeProtectionEnabled) { 'включена' } else { 'выключена' }), $(if ($m.AntivirusSignatureLastUpdated) { 'базы от {0:dd.MM.yyyy}' -f $m.AntivirusSignatureLastUpdated } else { 'баз нет' }), защита от изменений $(if ($m.IsTamperProtected) { 'включена' } else { 'выключена' })"
}
Add-Info security 'Антивирус' 'sec.antivirus' 'Зарегистрированные антивирусы' {
	$names = (Get-CimInstance -Namespace root\SecurityCenter2 -ClassName AntiVirusProduct -ErrorAction SilentlyContinue).displayName -join ', '
	if ($names) { $names } else { 'нет' }
}
Add-Info security 'Политики' 'sec.uac' 'Контроль учётных записей (UAC)' { if ((Get-Reg 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System' 'EnableLUA' 1) -eq 1) { 'включён' } else { 'выключен' } }
Add-Info security 'Политики' 'sec.password' 'Политика паролей' { (@(& net.exe accounts 2>&1) | ForEach-Object { "$_".Trim() -replace '\s{2,}', ' ' } | Where-Object { $_ -match ':' }) -join "`n" }

# --- обновления -------------------------------------------------------------------------------------------

Add-Info updates 'Состояние' 'upd.reboot' 'Требуется перезагрузка' { if (Test-RebootPending) { 'да' } else { 'нет' } }
Add-Info updates 'Состояние' 'upd.wsus' 'Источник обновлений' { $w = Get-Reg 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate' 'WUServer'; if ($w) { "WSUS: $w (управляется политикой)" } else { 'Центр обновления Windows' } }
$ActiveHours = 'HKLM:\SOFTWARE\Microsoft\WindowsUpdate\UX\Settings'
foreach ($hour in @(@('upd.from', 'Активные часы: с', 'ActiveHoursStart', 8), @('upd.to', 'Активные часы: до', 'ActiveHoursEnd', 17))) {
	Add-Setting updates 'Активные часы' $hour[0] $hour[1] 'number' @{
		min = 0; max = 23; unit = 'час'; name = $hour[2]; default = $hour[3]
		get = { param($s) [int](Get-Reg $ActiveHours $s.name $s.default) }
		set = { param($s, $v) Set-Reg $ActiveHours $s.name ([int]$v) 'DWord' }
	}
}
function Test-UpdateService {
	if ((Get-Service wuauserv).StartType -eq 'Disabled') { Unsupported 'служба обновления Windows отключена на этом компьютере' }
}
Add-Setting updates 'Действия' 'upd.start' 'Найти, загрузить и установить обновления' 'action' @{
	danger = $true
	set = { Test-UpdateService; foreach ($step in 'StartScan', 'StartDownload', 'StartInstall') { Start-Process UsoClient.exe -ArgumentList $step -Wait -WindowStyle Hidden } }
}
Add-Setting updates 'Действия' 'upd.restart' 'Перезагрузить через (минут)' 'action' @{
	input = $true; danger = $true
	set = { param($s, $v) if ($v -notmatch '^\d{1,3}$') { throw 'нужно число минут' }; & shutdown.exe /r /t $([int]$v * 60) /c 'Перезагрузка по команде преподавателя' 2>&1 | Out-Null; if ($LASTEXITCODE) { throw "shutdown: код $LASTEXITCODE" } }
}
Add-Table updates 'hotfixes' 'Установленные обновления' @('Номер', 'Тип', 'Установлено') {
	Get-HotFix | Sort-Object InstalledOn -Descending | ForEach-Object { @{ key = $_.HotFixID; cells = @($_.HotFixID, "$($_.Description)", "$(if ($_.InstalledOn) { '{0:dd.MM.yyyy}' -f $_.InstalledOn })") } }
}
Add-Table updates 'pending' 'Доступные обновления' @('Обновление', 'Размер') {
	Test-UpdateService
	$search = (New-Object -ComObject Microsoft.Update.Session).CreateUpdateSearcher().Search('IsInstalled=0 and IsHidden=0')
	foreach ($u in $search.Updates) { @{ key = $u.Identity.UpdateID; cells = @($u.Title, ('{0:N0} МБ' -f ($u.MaxDownloadSize / 1MB))) } }
}

# --- ограничения (для всех, кроме администраторов) --------------------------------------------------------

$Policies = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Policies'
function Add-Restriction([string]$id, [string]$title, [object[]]$values) {
	Add-Setting restrictions 'Для учеников (администраторов не касается)' $id $title 'bool' @{
		students = $true; values = $values
		get = {
			param($s)
			$roots = @(Get-Hives 'students')
			$first = $s.values[0]
			@($roots | Where-Object { (Get-Reg "$_\$($first[0])" $first[1]) -ne 1 }).Count -eq 0
		}
		set = {
			param($s, $v)
			foreach ($root in Get-Hives 'students') {
				foreach ($value in $s.values) {
					if ($v) { Set-Reg "$root\$($value[0])" $value[1] 1 'DWord' } else { Remove-Reg "$root\$($value[0])" $value[1] }
				}
			}
			$script:desktopChanged = $true
		}
	}
}
Add-Restriction 'lim.wallpaper' 'Запретить менять обои' @(, @("$Policies\ActiveDesktop", 'NoChangingWallPaper'))
Add-Restriction 'lim.personal' 'Запретить персонализацию (темы, заставка, цвета)' @(@("$Policies\System", 'NoDispAppearancePage'), @("$Policies\Explorer", 'NoThemesTab'), @("$Policies\System", 'NoDispScrSavPage'))
Add-Restriction 'lim.panel' 'Закрыть «Параметры» и панель управления' @(, @("$Policies\Explorer", 'NoControlPanel'))
Add-Restriction 'lim.network' 'Запретить менять сетевые настройки' @(@('SOFTWARE\Policies\Microsoft\Windows\Network Connections', 'NC_LanProperties'), @('SOFTWARE\Policies\Microsoft\Windows\Network Connections', 'NC_EnableAdminProhibits'))
Add-Restriction 'lim.taskmgr' 'Запретить диспетчер задач' @(, @("$Policies\System", 'DisableTaskMgr'))
Add-Restriction 'lim.regedit' 'Запретить редактор реестра' @(, @("$Policies\System", 'DisableRegistryTools'))
Add-Restriction 'lim.cmd' 'Запретить командную строку' @(, @('SOFTWARE\Policies\Microsoft\Windows\System', 'DisableCMD'))
# PowerShell запрещается тем же списком DisallowRun, что и «Запретить запуск программ»: две настройки делят список
$ReservedRun = @('powershell.exe', 'powershell_ise.exe', 'pwsh.exe')
function Get-DisallowList {
	$root = @(Get-Hives 'students')[0]
	$list = "$root\$Policies\Explorer\DisallowRun"
	if (Test-Path $list) { @((Get-Item $list).Property | ForEach-Object { Get-Reg $list $_ }) } else { @() }
}
function Set-DisallowList([string[]]$names) {
	foreach ($root in Get-Hives 'students') {
		$base = "$root\$Policies\Explorer"
		Remove-Item "$base\DisallowRun" -Recurse -Force -ErrorAction SilentlyContinue
		if ($names.Count) {
			Set-Reg $base 'DisallowRun' 1 'DWord'
			for ($i = 0; $i -lt $names.Count; $i++) { Set-Reg "$base\DisallowRun" "$($i + 1)" $names[$i] }
		} else { Remove-Reg $base 'DisallowRun' }
	}
}
Add-Setting restrictions 'Для учеников (администраторов не касается)' 'lim.apps' 'Запретить запуск программ (имена .exe через запятую)' 'text' @{
	students = $true
	get = { (@(Get-DisallowList | Where-Object { $ReservedRun -notcontains $_ })) -join ', ' }
	set = {
		param($s, $v)
		$names = @($v -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
		if ($names | Where-Object { $_ -notmatch '^[\w .()-]+\.exe$' -or $_ -match '^(veyon|explorer|userinit|winlogon)' }) { throw 'только имена .exe; Veyon и оболочку Windows запретить нельзя' }
		if ($names | Where-Object { $ReservedRun -contains $_.ToLower() }) { throw 'PowerShell запрещается отдельной настройкой' }
		$keep = @(Get-DisallowList | Where-Object { $ReservedRun -contains $_ })
		Set-DisallowList @($names + $keep)
		$names -join ', '
	}
}
Add-Setting restrictions 'Для учеников (администраторов не касается)' 'lim.ps' 'Запретить PowerShell' 'bool' @{
	students = $true
	get = { @($ReservedRun | Where-Object { (Get-DisallowList) -contains $_ }).Count -eq $ReservedRun.Count }
	set = {
		param($s, $v)
		$others = @(Get-DisallowList | Where-Object { $ReservedRun -notcontains $_ })
		Set-DisallowList @($others + $(if ($v) { $ReservedRun } else { @() }))
	}
}
Add-Setting restrictions 'Для всего компьютера' 'lim.usbrun' 'Запретить запуск программ со съёмных носителей' 'bool' @{
	get = { (Get-Reg "$Removable\$DiskClass" 'Deny_Execute' 0) -eq 1 }
	set = { param($s, $v) Set-DenyFlag $DiskClass 'Deny_Execute' $v }
}
Add-Setting restrictions 'Для всего компьютера' 'lim.msi' 'Запретить обычным пользователям установку программ (MSI)' 'bool' @{
	get = { (Get-Reg 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\Installer' 'DisableMSI' 0) -eq 1 }
	set = {
		param($s, $v)
		$key = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\Installer'
		if ($v) { Set-Reg $key 'DisableMSI' 1 'DWord' } else { Remove-Reg $key 'DisableMSI' }
	}
}

# --- политики устройств, буфера обмена и удалённого доступа (панель, этап 3) -----------------------------
# Всё — политики в реестре компьютера: общий для всех пользователей, снимается той же настройкой.
$Removable = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\RemovableStorageDevices'
$DiskClass = '{53f56307-b6bf-11d0-94f2-00a0c91efb8b}'
$CdClass = '{53f56308-b6bf-11d0-94f2-00a0c91efb8b}'
function Set-DenyFlag([string]$class, [string]$name, [bool]$on) {
	if ($on) { Set-Reg "$Removable\$class" $name 1 'DWord' } else { Remove-Reg "$Removable\$class" $name }
}
$Storage = 'Накопители и устройства'
Add-Setting devices $Storage 'dev.usb' 'USB-накопители (мыши и клавиатуры не затрагиваются)' 'choice' @{
	options = { New-Options ([ordered]@{ allowed = 'Разрешены'; readonly = 'Только чтение'; denied = 'Запрещены' }) }
	get = {
		$read = (Get-Reg "$Removable\$DiskClass" 'Deny_Read' 0) -eq 1
		$write = (Get-Reg "$Removable\$DiskClass" 'Deny_Write' 0) -eq 1
		if ((Get-Reg 'HKLM:\SYSTEM\CurrentControlSet\Services\USBSTOR' 'Start' 3) -eq 4 -or ($read -and $write)) { 'denied' } elseif ($write) { 'readonly' } else { 'allowed' }
	}
	set = {
		param($s, $v)
		# прежний способ (служба USBSTOR выключена) заменён политикой: возвращаем службу, если её отключали
		if ((Get-Reg 'HKLM:\SYSTEM\CurrentControlSet\Services\USBSTOR' 'Start' 3) -eq 4) { Set-Reg 'HKLM:\SYSTEM\CurrentControlSet\Services\USBSTOR' 'Start' 3 'DWord' }
		Set-DenyFlag $DiskClass 'Deny_Write' ($v -ne 'allowed')
		Set-DenyFlag $DiskClass 'Deny_Read' ($v -eq 'denied')
	}
}
Add-Setting devices $Storage 'dev.cd' 'Запретить CD и DVD' 'bool' @{
	get = { (Get-Reg "$Removable\$CdClass" 'Deny_Read' 0) -eq 1 }
	set = { param($s, $v) Set-DenyFlag $CdClass 'Deny_Read' $v; Set-DenyFlag $CdClass 'Deny_Write' $v }
}
Add-Setting devices $Storage 'dev.camera' 'Запретить веб-камеру' 'bool' @{
	get = { (Get-Reg 'HKLM:\SOFTWARE\Policies\Microsoft\Camera' 'AllowCamera' 1) -eq 0 }
	set = {
		param($s, $v)
		if ($v) { Set-Reg 'HKLM:\SOFTWARE\Policies\Microsoft\Camera' 'AllowCamera' 0 'DWord' } else { Remove-Reg 'HKLM:\SOFTWARE\Policies\Microsoft\Camera' 'AllowCamera' }
	}
}
Add-Setting devices $Storage 'dev.mic' 'Запретить микрофон для приложений' 'bool' @{
	get = { (Get-Reg 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\AppPrivacy' 'LetAppsAccessMicrophone' 0) -eq 2 }
	set = {
		param($s, $v)
		$key = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\AppPrivacy'
		if ($v) { Set-Reg $key 'LetAppsAccessMicrophone' 2 'DWord' } else { Remove-Reg $key 'LetAppsAccessMicrophone' }
	}
}
Add-Setting devices $Storage 'dev.bluetooth' 'Выключить Bluetooth (служба; Bluetooth-мышь и клавиатура перестанут работать)' 'bool' @{
	danger = $true
	get = {
		$key = 'HKLM:\SYSTEM\CurrentControlSet\Services\bthserv'
		if (-not (Test-Path $key)) { Unsupported 'на компьютере нет службы Bluetooth' }
		(Get-Reg $key 'Start' 3) -eq 4
	}
	set = {
		param($s, $v)
		$key = 'HKLM:\SYSTEM\CurrentControlSet\Services\bthserv'
		if (-not (Test-Path $key)) { Unsupported 'на компьютере нет службы Bluetooth' }
		if ($v) { Set-Reg $key 'Start' 4 'DWord'; Stop-Service bthserv -Force -ErrorAction SilentlyContinue }
		else { Set-Reg $key 'Start' 3 'DWord' }
	}
}

$Policy = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\System'
Add-Setting system 'Буфер обмена' 'sys.clip.history' 'Запретить историю буфера обмена' 'bool' @{
	get = { (Get-Reg $Policy 'AllowClipboardHistory' 1) -eq 0 }
	set = { param($s, $v) if ($v) { Set-Reg $Policy 'AllowClipboardHistory' 0 'DWord' } else { Remove-Reg $Policy 'AllowClipboardHistory' } }
}
Add-Setting system 'Буфер обмена' 'sys.clip.cloud' 'Запретить синхронизацию буфера обмена между устройствами' 'bool' @{
	get = { (Get-Reg $Policy 'AllowCrossDeviceClipboard' 1) -eq 0 }
	set = { param($s, $v) if ($v) { Set-Reg $Policy 'AllowCrossDeviceClipboard' 0 'DWord' } else { Remove-Reg $Policy 'AllowCrossDeviceClipboard' } }
}

$Terminal = 'HKLM:\SYSTEM\CurrentControlSet\Control\Terminal Server'
function Test-RdpSupported { if ((Get-Reg 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' 'EditionID') -match '^Core') { Unsupported 'в Windows Home удалённый рабочий стол не поддерживается' } }
Add-Setting system 'Удалённый рабочий стол' 'sys.rdp' 'Разрешить удалённый рабочий стол (RDP)' 'bool' @{
	danger = $true
	get = { Test-RdpSupported; (Get-Reg $Terminal 'fDenyTSConnections' 1) -eq 0 }
	set = {
		param($s, $v)
		Test-RdpSupported
		Set-Reg $Terminal 'fDenyTSConnections' $(if ($v) { 0 } else { 1 }) 'DWord'
		# правила брандмауэра включаются и выключаются вместе: сам брандмауэр остаётся включённым
		$null = Get-NetFirewallRule -Group '@FirewallAPI.dll,-28752' -ErrorAction SilentlyContinue | ForEach-Object { if ($v) { Enable-NetFirewallRule -InputObject $_ } else { Disable-NetFirewallRule -InputObject $_ } }
		if ($v) { Set-Reg "$Terminal\WinStations\RDP-Tcp" 'UserAuthentication' 1 'DWord' }
	}
}
Add-Setting system 'Удалённый рабочий стол' 'sys.rdp.nla' 'Требовать проверку подлинности до подключения (NLA)' 'bool' @{
	get = { Test-RdpSupported; (Get-Reg "$Terminal\WinStations\RDP-Tcp" 'UserAuthentication' 1) -eq 1 }
	set = { param($s, $v) Test-RdpSupported; Set-Reg "$Terminal\WinStations\RDP-Tcp" 'UserAuthentication' $(if ($v) { 1 } else { 0 }) 'DWord' }
}

# мышь: параметры пользователя, вступают после следующего входа
$Mouse = 'Control Panel\Mouse'
Add-Setting system 'Мышь (вступит после следующего входа)' 'sys.mouse.swap' 'Поменять кнопки мыши местами' 'bool' @{
	user = $true
	get = { (Get-UserReg $Mouse 'SwapMouseButtons' '0') -eq '1' }
	set = { param($s, $v) Set-UserReg $Mouse 'SwapMouseButtons' $(if ($v) { '1' } else { '0' }) 'String' }
}
Add-Setting system 'Мышь (вступит после следующего входа)' 'sys.mouse.speed' 'Скорость указателя' 'number' @{
	user = $true; min = 1; max = 20; unit = 'из 20 (по умолчанию 10)'
	get = { [int](Get-UserReg $Mouse 'MouseSensitivity' '10') }
	set = { param($s, $v) Set-UserReg $Mouse 'MouseSensitivity' "$([int]$v)" 'String' }
}

Add-Info network 'Wi-Fi' 'net.wifi' 'Подключение Wi-Fi' {
	$out = @(& netsh.exe wlan show interfaces 2>$null)
	if ($LASTEXITCODE -ne 0 -or -not $out) { return 'нет адаптера Wi-Fi' }
	$ssid = ($out | Where-Object { $_ -match '^\s*SSID\s*:' } | Select-Object -First 1) -replace '^\s*SSID\s*:\s*', ''
	$signal = ($out | Where-Object { $_ -match '^\s*(Signal|Сигнал)\s*:' } | Select-Object -First 1) -replace '^[^:]*:\s*', ''
	if ($ssid) { "сеть $($ssid.Trim())$(if ($signal) { ", сигнал $($signal.Trim())" })" } else { 'не подключён' }
}

# --- установка и обновление программ: только winget из своего источника, хеш установщика проверяет сам winget ----

function Get-Winget {
	$found = @(Get-ChildItem "$env:ProgramFiles\WindowsApps\Microsoft.DesktopAppInstaller_*__8wekyb3d8bbwe\winget.exe" -ErrorAction SilentlyContinue | Sort-Object FullName -Descending)
	if (-not $found) { Unsupported 'на компьютере нет winget (приложение «Установщик приложений»)' }
	$found[0].FullName
}
function Invoke-Winget([string[]]$arguments) {
	$exe = Get-Winget
	$log = Join-Path $env:TEMP "veyon-winget-$([guid]::NewGuid().ToString('N')).log"
	try {
		$p = Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput $log
		if (-not $p.WaitForExit(900000)) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; throw 'установка не завершилась за 15 минут' }
		# 0x8A15002B — «нечего обновлять», это не ошибка
		if ($p.ExitCode -ne 0 -and $p.ExitCode -ne -1978335189) { throw ('winget завершился с кодом 0x{0:X8}' -f $p.ExitCode) }
	} finally { Remove-Item $log -Force -ErrorAction SilentlyContinue }
}
function Test-PackageId([string]$id) {
	if ($id -notmatch '^[A-Za-z0-9][A-Za-z0-9._+-]{1,99}$' -or $id -notmatch '\.') { throw 'идентификатор в виде Издатель.Программа, например Google.Chrome' }
}
$Winget = 'Установка и обновление'
Add-Setting programs $Winget 'prog.install' 'Установить программу (идентификатор winget, например 7zip.7zip)' 'action' @{
	input = $true
	set = { param($s, $v) Test-PackageId $v; Invoke-Winget @('install', '--id', $v, '--exact', '--source', 'winget', '--silent', '--accept-package-agreements', '--accept-source-agreements') }
}
Add-Setting programs $Winget 'prog.upgrade' 'Обновить программу (идентификатор winget)' 'action' @{
	input = $true
	set = { param($s, $v) Test-PackageId $v; Invoke-Winget @('upgrade', '--id', $v, '--exact', '--source', 'winget', '--silent', '--accept-package-agreements', '--accept-source-agreements') }
}
Add-Setting programs $Winget 'prog.upgradeAll' 'Обновить все программы, для которых есть обновление' 'action' @{
	set = { Invoke-Winget @('upgrade', '--all', '--source', 'winget', '--silent', '--accept-package-agreements', '--accept-source-agreements') }
}

# --- хранилище --------------------------------------------------------------------------------------------

function Get-TempFolders {
	"$env:SystemRoot\Temp"
	Get-ChildItem "$env:SystemDrive\Users" -Directory | ForEach-Object { Join-Path $_.FullName 'AppData\Local\Temp' } | Where-Object { Test-Path -LiteralPath $_ }
}
# старше суток: свежие файлы могут быть заняты идущими программами
function Get-OldTemp {
	Get-TempFolders | ForEach-Object { Get-ChildItem -LiteralPath $_ -Recurse -File -Force -ErrorAction SilentlyContinue } |
		Where-Object LastWriteTime -lt (Get-Date).AddDays(-1)
}

Add-Table storage 'disks' 'Диски' @('Диск', 'Всего', 'Свободно', 'Занято', 'Предупреждение') {
	Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=3' | ForEach-Object {
		@{ key = $_.DeviceID; cells = @($_.DeviceID, ('{0:N0} ГБ' -f ($_.Size / 1GB)), ('{0:N0} ГБ' -f ($_.FreeSpace / 1GB)), ('{0:P0}' -f (1 - $_.FreeSpace / $_.Size)),
			$(if ($_.FreeSpace / $_.Size -lt 0.1 -or $_.FreeSpace -lt 10GB) { 'мало места' } else { '' })) }
	}
}
Add-Table storage 'health' 'Накопители' @('Накопитель', 'Тип', 'Состояние') {
	Get-PhysicalDisk | ForEach-Object { @{ key = $_.UniqueId; cells = @($_.FriendlyName, "$($_.MediaType)", "$($_.HealthStatus)") } }
}
Add-Info storage 'Временные файлы' 'disk.tempSize' 'Можно освободить (временные файлы старше суток)' {
	$sum = (Get-OldTemp | Measure-Object Length -Sum).Sum
	'{0:N0} МБ' -f ($sum / 1MB)
}
Add-Setting storage 'Временные файлы' 'disk.cleanTemp' 'Удалить временные файлы старше суток' 'action' @{
	danger = $true
	set = { Get-OldTemp | Remove-Item -Force -ErrorAction SilentlyContinue }
}
Add-Setting storage 'Временные файлы' 'disk.cleanBin' 'Очистить корзину' 'action' @{
	danger = $true
	set = {
		Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=3' | ForEach-Object {
			Get-ChildItem -LiteralPath "$($_.DeviceID)\`$Recycle.Bin" -Force -ErrorAction SilentlyContinue |
				ForEach-Object { Get-ChildItem -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue } |
				Where-Object Name -ne 'desktop.ini' | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
		}
	}
}

# --- службы -----------------------------------------------------------------------------------------------

$Protected = 'VeyonService', 'RpcSs', 'RpcEptMapper', 'DcomLaunch', 'LSM', 'SamSs', 'WinRM', 'Schedule', 'EventLog', 'PlugPlay', 'Power', 'Winmgmt',
	'mpssvc', 'BFE', 'Dnscache', 'Dhcp', 'NlaSvc', 'nsi', 'LanmanWorkstation', 'CryptSvc', 'ProfSvc', 'UserManager', 'WinDefend', 'gpsvc', 'netprofm'
function Set-ServiceState($key, [string]$action) {
	$service = Get-Service -Name $key
	if (($Protected -contains $service.Name -or $service.Name -like 'Veyon*') -and $action -notin 'start', 'auto') { throw "служба $($service.Name) защищена: без неё нарушится работа Windows или связь с Veyon" }
	switch ($action) {
		'start' { Start-Service -Name $service.Name }
		'stop' { Stop-Service -Name $service.Name -Force }
		'restart' { Restart-Service -Name $service.Name -Force }
		'auto' { Set-Service -Name $service.Name -StartupType Automatic }
		'manual' { Set-Service -Name $service.Name -StartupType Manual }
		'disabled' { Set-Service -Name $service.Name -StartupType Disabled }
	}
}
Add-Table services 'services' 'Службы Windows' @('Служба', 'Название', 'Состояние', 'Запуск', 'Описание') {
	Get-CimInstance Win32_Service | Sort-Object DisplayName | ForEach-Object {
		@{ key = $_.Name; cells = @($_.Name, $_.DisplayName, $(if ($_.State -eq 'Running') { 'работает' } elseif ($_.State -eq 'Stopped') { 'остановлена' } else { $_.State }),
			$(switch ($_.StartMode) { 'Auto' { 'автоматически' } 'Manual' { 'вручную' } 'Disabled' { 'отключена' } default { $_ } }), "$($_.Description)") }
	}
} @{
	'Запустить' = { param($key) Set-ServiceState $key 'start' }
	'Остановить' = { param($key) Set-ServiceState $key 'stop' }
	'Перезапустить' = { param($key) Set-ServiceState $key 'restart' }
	'Авто' = { param($key) Set-ServiceState $key 'auto' }
	'Вручную' = { param($key) Set-ServiceState $key 'manual' }
	'Отключить' = { param($key) Set-ServiceState $key 'disabled' }
}

# --- разделы администратора (панель, этап 5) --------------------------------------------------------------
# Защиту Windows эти настройки только включают или усиливают: выключить Defender, брандмауэр, UAC и обновления нельзя.

$SystemPolicy = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System'
Add-Setting security 'Вход и блокировка' 'sec.idle' 'Блокировать экран при простое через (минут)' 'number' @{
	min = 0; max = 1440; unit = 'мин (0 — никогда)'
	get = { [int]((Get-Reg $SystemPolicy 'InactivityTimeoutSecs' 0) / 60) }
	set = { param($s, $v) if ([int]$v -eq 0) { Remove-Reg $SystemPolicy 'InactivityTimeoutSecs' } else { Set-Reg $SystemPolicy 'InactivityTimeoutSecs' ([int]$v * 60) 'DWord' } }
}
Add-Setting security 'Вход и блокировка' 'acc.lastuser' 'Не показывать имя последнего вошедшего пользователя' 'bool' @{
	get = { (Get-Reg $SystemPolicy 'DontDisplayLastUserName' 0) -eq 1 }
	set = { param($s, $v) if ($v) { Set-Reg $SystemPolicy 'DontDisplayLastUserName' 1 'DWord' } else { Remove-Reg $SystemPolicy 'DontDisplayLastUserName' } }
}
Add-Setting security 'Контроль учётных записей (UAC)' 'sec.uac.level' 'Уровень уведомлений UAC (полностью выключить нельзя)' 'choice' @{
	danger = $true
	options = { New-Options ([ordered]@{ always = 'Всегда уведомлять'; default = 'По умолчанию'; nodim = 'Без затемнения экрана'; custom = 'Другое (не менять)' }) }
	get = {
		if ((Get-Reg $SystemPolicy 'EnableLUA' 1) -ne 1) { return 'custom' }
		$level = Get-Reg $SystemPolicy 'ConsentPromptBehaviorAdmin' 5
		$secure = Get-Reg $SystemPolicy 'PromptOnSecureDesktop' 1
		if ($level -eq 2 -and $secure -eq 1) { 'always' } elseif ($level -eq 5 -and $secure -eq 1) { 'default' } elseif ($level -eq 5 -and $secure -eq 0) { 'nodim' } else { 'custom' }
	}
	set = {
		param($s, $v)
		if ($v -eq 'custom') { throw 'выберите один из стандартных уровней' }
		# прежние нестандартные значения вернуть будет нечем
		if ((& $s.get) -eq 'custom') { Unsupported 'уровень UAC на этом компьютере настроен вручную: панель его не меняет' }
		Set-Reg $SystemPolicy 'EnableLUA' 1 'DWord'
		Set-Reg $SystemPolicy 'ConsentPromptBehaviorAdmin' $(if ($v -eq 'always') { 2 } else { 5 }) 'DWord'
		Set-Reg $SystemPolicy 'PromptOnSecureDesktop' $(if ($v -eq 'nodim') { 0 } else { 1 }) 'DWord'
	}
}
Add-Setting security 'SmartScreen' 'sec.smartscreen' 'Принудительно включить SmartScreen (политикой)' 'bool' @{
	get = { (Get-Reg 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\System' 'EnableSmartScreen' 0) -eq 1 }
	set = {
		param($s, $v)
		$key = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\System'
		if ($v) { Set-Reg $key 'EnableSmartScreen' 1 'DWord'; Set-Reg $key 'ShellSmartScreenLevel' 'Warn' 'String' }
		else { Remove-Reg $key 'EnableSmartScreen'; Remove-Reg $key 'ShellSmartScreenLevel' }
	}
}
function Get-MpCmd {
	$found = @(Get-ChildItem "$env:ProgramData\Microsoft\Windows Defender\Platform\*\MpCmdRun.exe" -ErrorAction SilentlyContinue | Sort-Object FullName -Descending)
	if ($found) { return $found[0].FullName }
	$old = "$env:ProgramFiles\Windows Defender\MpCmdRun.exe"
	if (Test-Path $old) { return $old }
	Unsupported 'Microsoft Defender не найден (стоит другой антивирус?)'
}
Add-Setting security 'Microsoft Defender' 'sec.scan' 'Запустить быструю проверку' 'action' @{
	# проверка идёт в фоне: ответ приходит, когда она запущена, а не когда закончилась
	set = { Start-Process -FilePath (Get-MpCmd) -ArgumentList @('-Scan', '-ScanType', '1') -WindowStyle Hidden }
}
Add-Setting security 'Microsoft Defender' 'sec.signatures' 'Обновить базы Defender' 'action' @{
	set = { Start-Process -FilePath (Get-MpCmd) -ArgumentList @('-SignatureUpdate') -WindowStyle Hidden }
}

# политика паролей: net accounts выводит строки в одном порядке на любом языке
function Get-AccountPolicy([int]$index) {
	$lines = @(& net.exe accounts 2>&1 | Where-Object { "$_" -match ':' })
	$text = ("$($lines[$index])" -split ':')[-1].Trim()
	if ($text -match '^\d+$') { [int]$text } else { 0 }
}
Add-Setting accounts 'Политика паролей' 'acc.pw.minlen' 'Минимальная длина пароля' 'number' @{
	min = 0; max = 14; unit = 'символов'
	get = { Get-AccountPolicy 3 }
	set = { param($s, $v) $o = & net.exe accounts "/minpwlen:$([int]$v)" 2>&1; if ($LASTEXITCODE -ne 0) { throw "$o".Trim() } }
}
Add-Setting accounts 'Политика паролей' 'acc.lock.threshold' 'Блокировать вход после неудачных попыток' 'number' @{
	min = 0; max = 999; unit = 'попыток (0 — никогда)'
	get = { Get-AccountPolicy 5 }
	set = { param($s, $v) $o = & net.exe accounts "/lockoutthreshold:$([int]$v)" 2>&1; if ($LASTEXITCODE -ne 0) { throw "$o".Trim() } }
}
# новая запись создаётся отключённой и без пароля: пароль задаётся отдельной кнопкой (шифруется ключом компьютера)
Add-Setting accounts 'Создать' 'acc.create' 'Создать учётную запись (имя; пароль задайте ниже, до этого запись отключена)' 'action' @{
	input = $true
	set = {
		param($s, $v)
		if ($v -notmatch '^[\w.-]{1,20}$') { throw 'имя: до 20 букв, цифр, точки, дефиса и подчёркивания' }
		if ($v -match '^(veyon|vlab)') { throw 'такое имя занято под службу Veyon' }
		if (Get-LocalUser | Where-Object { $_.Name -eq $v }) { throw "запись «$v» уже есть" }
		$user = New-LocalUser -Name $v -NoPassword -Description 'создана панелью Veyon'
		Disable-LocalUser -SID $user.SID
		Add-LocalGroupMember -SID 'S-1-5-32-545' -Member $user
	}
}

# обновления: расписание через политику, автоматическое обновление выключить нельзя
$WuPolicy = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate\AU'
Add-Setting updates 'Расписание' 'upd.mode' 'Как устанавливать обновления' 'choice' @{
	options = { New-Options ([ordered]@{ default = 'Как настроено в Windows'; notify = 'Скачивать и спрашивать'; schedule = 'Скачивать и ставить по расписанию' }) }
	get = {
		if ((Get-Reg $WuPolicy 'NoAutoUpdate' 0) -eq 1) { Unsupported 'автообновление выключено политикой, панель это не меняет' }
		switch (Get-Reg $WuPolicy 'AUOptions' 0) { 3 { 'notify' } 4 { 'schedule' } default { 'default' } }
	}
	set = {
		param($s, $v)
		if ((Get-Reg $WuPolicy 'NoAutoUpdate' 0) -eq 1) { Unsupported 'автообновление выключено политикой, панель это не меняет' }
		if ($v -eq 'default') { Remove-Reg $WuPolicy 'AUOptions' }
		else { Set-Reg $WuPolicy 'NoAutoUpdate' 0 'DWord'; Set-Reg $WuPolicy 'AUOptions' $(if ($v -eq 'notify') { 3 } else { 4 }) 'DWord' }
	}
}
Add-Setting updates 'Расписание' 'upd.day' 'День установки по расписанию' 'choice' @{
	options = { New-Options ([ordered]@{ '0' = 'Каждый день'; '1' = 'Воскресенье'; '2' = 'Понедельник'; '3' = 'Вторник'; '4' = 'Среда'; '5' = 'Четверг'; '6' = 'Пятница'; '7' = 'Суббота' }) }
	get = { "$(Get-Reg $WuPolicy 'ScheduledInstallDay' 0)" }
	set = { param($s, $v) Set-Reg $WuPolicy 'ScheduledInstallDay' ([int]$v) 'DWord' }
}
Add-Setting updates 'Расписание' 'upd.time' 'Час установки по расписанию' 'number' @{
	min = 0; max = 23; unit = 'час'
	get = { [int](Get-Reg $WuPolicy 'ScheduledInstallTime' 3) }
	set = { param($s, $v) Set-Reg $WuPolicy 'ScheduledInstallTime' ([int]$v) 'DWord' }
}
Add-Setting updates 'Действия' 'upd.cancelRestart' 'Отменить назначенную перезагрузку' 'action' @{
	set = { $o = & shutdown.exe /a 2>&1; if ($LASTEXITCODE -ne 0) { throw 'назначенной перезагрузки нет' } }
}

# хранилище: кэш браузеров (не личные файлы) и еженедельная автоочистка временных файлов
function Get-BrowserCaches {
	$patterns = @('AppData\Local\Google\Chrome\User Data\*\Cache', 'AppData\Local\Google\Chrome\User Data\*\Code Cache', 'AppData\Local\Google\Chrome\User Data\*\GPUCache',
		'AppData\Local\Microsoft\Edge\User Data\*\Cache', 'AppData\Local\Microsoft\Edge\User Data\*\Code Cache', 'AppData\Local\Microsoft\Edge\User Data\*\GPUCache',
		'AppData\Local\Yandex\YandexBrowser\User Data\*\Cache', 'AppData\Local\Yandex\YandexBrowser\User Data\*\Code Cache',
		'AppData\Local\Mozilla\Firefox\Profiles\*\cache2')
	foreach ($folder in Get-ProfileFolders) { foreach ($pattern in $patterns) { Get-ChildItem -Path (Join-Path $folder $pattern) -Directory -ErrorAction SilentlyContinue } }
}
Add-Info storage 'Кэш браузеров' 'disk.cacheSize' 'Кэш браузеров (Chrome, Edge, Яндекс, Firefox)' {
	$sum = (Get-BrowserCaches | ForEach-Object { Get-ChildItem -LiteralPath $_.FullName -Recurse -File -Force -ErrorAction SilentlyContinue } | Measure-Object Length -Sum).Sum
	'{0:N0} МБ' -f ($sum / 1MB)
}
Add-Setting storage 'Кэш браузеров' 'disk.cleanCache' 'Очистить кэш браузеров (пароли, закладки и вход остаются)' 'action' @{
	danger = $true
	set = { Get-BrowserCaches | ForEach-Object { Get-ChildItem -LiteralPath $_.FullName -Recurse -File -Force -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue } }
}
$AutoClean = 'VeyonPanelAutoClean'
Add-Setting storage 'Автоочистка' 'disk.auto' 'Каждое воскресенье в 3:00 удалять временные файлы старше суток' 'bool' @{
	get = { $null -ne (Get-ScheduledTask -TaskName $AutoClean -ErrorAction SilentlyContinue) }
	set = {
		param($s, $v)
		if ($v) {
			# в задачу зашит постоянный текст, из ввода в него ничего не попадает
			$code = 'Get-ChildItem -LiteralPath "$env:SystemRoot\Temp" -Recurse -File -Force -ErrorAction SilentlyContinue | Where-Object LastWriteTime -lt (Get-Date).AddDays(-1) | Remove-Item -Force -ErrorAction SilentlyContinue'
			$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($code))
			$action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -WindowStyle Hidden -EncodedCommand $encoded"
			$trigger = New-ScheduledTaskTrigger -Weekly -DaysOfWeek Sunday -At 3am
			$principal = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
			Register-ScheduledTask -TaskName $AutoClean -Action $action -Trigger $trigger -Principal $principal -Force | Out-Null
		} else { Unregister-ScheduledTask -TaskName $AutoClean -Confirm:$false -ErrorAction SilentlyContinue }
	}
}

# --- установка из временной общей папки преподавателя ------------------------------------------------------
# Папка открывается на ПК преподавателя только на время установки; пароль к ней приходит зашифрованным ключом этого ПК.
# Запускается только файл .exe или .msi из этой папки; проверяется подпись или хеш, параметры — по ограниченному набору символов.

function Unprotect-Secret([string]$data) {
	$rsa = Open-PasswordKey
	try { [Text.Encoding]::UTF8.GetString($rsa.Decrypt([Convert]::FromBase64String($data), $true)) }
	finally { $rsa.PersistKeyInCsp = $false; $rsa.Clear() }
}

# установка «с окнами»: процесс от SYSTEM, но на экране вошедшего пользователя (сеанс консоли) - окна установщика видны,
# «Далее» нажимает ученик или преподаватель через «Управление»; запроса UAC нет. Возвращает код выхода установщика
function Invoke-InUserSession([string]$app, [string]$commandLine, [int]$timeoutMs) {
	if (-not ([Management.Automation.PSTypeName]'VeyonCcuUserSession').Type) {
		Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class VeyonCcuUserSession {
	[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
	struct STARTUPINFO { public int cb; public string lpReserved; public string lpDesktop; public string lpTitle; public int dwX, dwY, dwXSize, dwYSize,
		dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags; public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError; }
	[StructLayout(LayoutKind.Sequential)]
	struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }
	[DllImport("kernel32.dll")] static extern uint WTSGetActiveConsoleSessionId();
	[DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
	[DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
	[DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
	[DllImport("kernel32.dll")] static extern bool GetExitCodeProcess(IntPtr h, out uint code);
	[DllImport("kernel32.dll")] static extern bool TerminateProcess(IntPtr h, uint code);
	[DllImport("wtsapi32.dll", SetLastError = true)] static extern bool WTSQueryUserToken(uint session, out IntPtr token);
	[DllImport("advapi32.dll", SetLastError = true)] static extern bool OpenProcessToken(IntPtr p, uint access, out IntPtr t);
	[DllImport("advapi32.dll", SetLastError = true)] static extern bool DuplicateTokenEx(IntPtr t, uint access, IntPtr attrs, int level, int type, out IntPtr dup);
	[DllImport("advapi32.dll", SetLastError = true)] static extern bool SetTokenInformation(IntPtr t, int cls, ref uint info, int len);
	[DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
	static extern bool CreateProcessAsUser(IntPtr t, string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags, IntPtr env, string dir,
		ref STARTUPINFO si, out PROCESS_INFORMATION pi);
	// -1 и текст ошибки: никто не вошёл или Windows не дала запустить; -2: не закончилась за отведённое время (процесс завершён)
	public static int Run(string app, string commandLine, string dir, int timeoutMs, out string error) {
		error = "";
		uint session = WTSGetActiveConsoleSessionId();
		IntPtr user;
		if (session == 0xFFFFFFFF || !WTSQueryUserToken(session, out user)) { error = "на ПК никто не вошёл: окна установки некому показать"; return -1; }
		CloseHandle(user);
		IntPtr own, token;
		if (!OpenProcessToken(GetCurrentProcess(), 0x000F01FF, out own)) { error = "нет доступа к токену службы: " + Marshal.GetLastWin32Error(); return -1; }
		bool dup = DuplicateTokenEx(own, 0x02000000, IntPtr.Zero, 2, 1, out token);
		CloseHandle(own);
		if (!dup) { error = "токен не скопирован: " + Marshal.GetLastWin32Error(); return -1; }
		try {
			if (!SetTokenInformation(token, 12, ref session, 4)) { error = "сеанс пользователя не назначен: " + Marshal.GetLastWin32Error(); return -1; }
			var si = new STARTUPINFO(); si.cb = Marshal.SizeOf(typeof(STARTUPINFO)); si.lpDesktop = "winsta0\\default";
			PROCESS_INFORMATION pi;
			if (!CreateProcessAsUser(token, app, new StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, false, 0x00000010, IntPtr.Zero, dir, ref si, out pi)) {
				error = "установщик не запустился на экране пользователя: " + Marshal.GetLastWin32Error(); return -1; }
			CloseHandle(pi.hThread);
			try {
				if (WaitForSingleObject(pi.hProcess, (uint)timeoutMs) != 0) { TerminateProcess(pi.hProcess, 1); return -2; }
				uint code; GetExitCodeProcess(pi.hProcess, out code); return (int)code;
			} finally { CloseHandle(pi.hProcess); }
		} finally { CloseHandle(token); }
	}
}
'@
	}
	$failure = ''
	$code = [VeyonCcuUserSession]::Run($app, $commandLine, $env:SystemRoot, $timeoutMs, [ref]$failure)
	if ($code -eq -1) { throw $failure }
	if ($code -eq -2) { throw 'установка не завершилась за 55 минут: окно установки на ПК закрыто' }
	$code
}

function Install-FromShare($request) {
	$servers = @($request.servers | ForEach-Object { "$_" })
	if (-not $servers.Count -or ($servers | Where-Object { $_ -notmatch '^[\w.-]{1,63}$' })) { throw 'неверный адрес компьютера преподавателя' }
	$share = "$($request.share)"; $user = "$($request.user)"; $file = "$($request.file)"
	if ($share -notmatch '^[\w.$-]{1,40}$' -or $user -notmatch '^[\w.-]{1,40}$') { throw 'неверные параметры доступа к папке' }
	if ($file -notmatch '^[\w .()+-]{1,100}\.(exe|msi)$') { throw 'можно запускать только файл .exe или .msi из папки, без вложенных путей' }
	$arguments = @($request.args | ForEach-Object { "$_" })
	if ($arguments.Count -gt 12 -or ($arguments | Where-Object { $_ -notmatch '^[\w .:/=,\\+@()-]{0,200}$' })) { throw 'в параметрах установки есть недопустимые символы' }
	$hash = "$($request.sha256)".ToLower()
	if ($hash -and $hash -notmatch '^[0-9a-f]{64}$') { throw 'неверный хеш установщика' }

	# какой из адресов преподавателя доступен с этого ПК
	$server = $servers | Where-Object { try { $c = New-Object Net.Sockets.TcpClient; $r = $c.BeginConnect($_, 445, $null, $null); $ok = $r.AsyncWaitHandle.WaitOne(3000) -and $c.Connected; $c.Close(); $ok } catch { $false } } | Select-Object -First 1
	if (-not $server) { throw 'ПК преподавателя недоступен по сети (порт 445): папка закрыта или не включён ПК' }

	$plain = Unprotect-Secret "$($request.data)"
	$remote = "\\$server\$share"
	$secure = New-Object Security.SecureString
	foreach ($c in $plain.ToCharArray()) { $secure.AppendChar($c) }
	$plain = $null
	$credential = New-Object Management.Automation.PSCredential("$server\$user", $secure)
	$connected = $false
	try {
		New-SmbMapping -RemotePath $remote -UserName $credential.UserName -Password $credential.GetNetworkCredential().Password | Out-Null
		$connected = $true
		$path = Join-Path $remote $file
		$item = Get-Item -LiteralPath $path -ErrorAction Stop
		# подпись или хеш: хеш больших файлов не считается (файл не читается дважды по сети)
		$trusted = $false
		if ($hash -and $item.Length -le 500MB) {
			if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLower() -ne $hash) { throw 'хеш установщика не совпал: файл изменён' }
			$trusted = $true
		}
		if (-not $trusted) {
			$signature = Get-AuthenticodeSignature -LiteralPath $path
			if ($signature.Status -ne 'Valid') { throw "у установщика нет действительной цифровой подписи ($($signature.Status)), а хеш для файла такого размера не проверяется" }
		}
		# «Обновить Veyon»: установщик сам останавливает службу Veyon, в которой выполняется эта операция, поэтому ждать его здесь
		# нельзя. Он запускается отдельной задачей от SYSTEM, не зависящей от службы; подключение к папке остаётся до конца
		# задачи (его убирает сама задача), ответ уходит сразу.
		if ($request.detach -eq $true) {
			if ($item.Extension -ne '.exe') { throw 'обновление запускается только из файла .exe' }
			$quoted = ($arguments | ForEach-Object { "'$_'" }) -join ' '
			$name = 'VeyonCCU-update-' + [guid]::NewGuid().ToString('N').Substring(0, 8)
			$script = "& '$path' $quoted; Remove-SmbMapping -RemotePath '$remote' -Force -UpdateProfile -ErrorAction SilentlyContinue; " +
				"Unregister-ScheduledTask -TaskName '$name' -Confirm:`$false -ErrorAction SilentlyContinue"
			$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($script))
			$action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -NonInteractive -WindowStyle Hidden -EncodedCommand $encoded"
			$principal = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
			$settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit (New-TimeSpan -Minutes 60) -AllowStartIfOnBatteries
			Register-ScheduledTask -TaskName $name -Action $action -Principal $principal -Settings $settings -Force | Out-Null
			Start-ScheduledTask -TaskName $name
			$connected = $false
			return @{ ok = $true; started = $true; reboot = $false }
		}
		if ($item.Extension -eq '.msi') { $exe = Join-Path $env:SystemRoot 'System32\msiexec.exe'; $list = @('/i', "`"$path`"") + $arguments }
		else { $exe = $path; $list = $arguments }
		if ($request.visible -eq $true) {
			# с окнами на экране ученика; ответ - когда установщик закроется (кнопкой «Готово» или «Отмена»)
			$line = (@("`"$exe`"") + ($list | ForEach-Object { if ("$_" -match '\s' -and "$_" -notmatch '^".*"$') { "`"$_`"" } else { "$_" } })) -join ' '
			$code = Invoke-InUserSession $exe $line (55 * 60 * 1000)
			if ($code -notin 0, 3010, 1641) { throw ('установщик закрыт с кодом {0} (если нажали «Отмена» — программа не установлена)' -f $code) }
			return @{ ok = $true; reboot = ($code -in 3010, 1641) }
		}
		# рабочая папка — сама папка установщика (рядом конфигурация Office); если Windows не принимает сетевой путь, запуск из системной папки
		try { $p = Start-Process -FilePath $exe -ArgumentList $list -WorkingDirectory $remote -WindowStyle Hidden -PassThru }
		catch { $p = Start-Process -FilePath $exe -ArgumentList $list -WorkingDirectory $env:SystemRoot -WindowStyle Hidden -PassThru }
		if (-not $p.WaitForExit(55 * 60 * 1000)) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; throw 'установка не завершилась за 55 минут' }
		# 3010 и 1641 — «установлено, нужна перезагрузка»; сама перезагрузка не запускается
		if ($p.ExitCode -notin 0, 3010, 1641) { throw ('установщик завершился с кодом {0}' -f $p.ExitCode) }
		@{ ok = $true; reboot = ($p.ExitCode -in 3010, 1641) }
	} finally {
		if ($connected) { Remove-SmbMapping -RemotePath $remote -Force -UpdateProfile -ErrorAction SilentlyContinue }
	}
}

# --- выполнение -------------------------------------------------------------------------------------------

function Get-Status($failure) {
	$e = $failure.Exception
	if ($e -is [Unsupported]) { return 'unsupported' }
	if ($e -is [UnauthorizedAccessException] -or $e -is [Security.SecurityException]) { return 'denied' }
	'error'
}

function Read-Setting($s) {
	if ($s.check) { & $s.check }
	if ($s.type -eq 'action') { return $null }
	& $s.get $s
}

function Test-Value($s, $value) {
	switch ($s.type) {
		'bool' { if ($value -isnot [bool]) { throw 'ожидалось да или нет' } }
		'number' { if ("$value" -notmatch '^\d+$' -or [int]$value -lt $s.min -or [int]$value -gt $s.max) { throw "число от $($s.min) до $($s.max)" } }
		'color' { if ("$value" -notmatch '^#[0-9A-Fa-f]{6}$') { throw 'цвет в виде #RRGGBB' } }
		'choice' { if (@((& $s.options $s) | ForEach-Object { $_.value }) -notcontains "$value") { Unsupported "на компьютере нет варианта «$value»" } }
		'text' { if ("$value".Length -gt 200 -or "$value" -match '[\x00-\x1f]') { throw 'слишком длинный текст или управляющие символы' } }
		'action' { if ($s.input -and ("$value".Length -eq 0 -or "$value".Length -gt 60 -or "$value" -match '[\x00-\x1f"]')) { throw 'нужно значение' } }
		'info' { throw 'это значение только для чтения' }
	}
}

# Если пишется сразу нескольким пользователям, прежнее значение запоминается у каждого своё:
# иначе возврат записал бы всем то, что было у одного.
function Get-SharedScope($s) {
	if ($s.students) { 'students' } elseif ($s.user -and $script:scope -eq 'all') { 'all' }
}

function Read-PerUser($s, [string]$hives) {
	$values = @{}
	foreach ($root in Get-Hives $hives) {
		$script:only = $root
		try { $values[($root -split '\\')[-1]] = Read-Setting $s } finally { $script:only = $null }
	}
	$values
}

# возвращает пользователей, которым значение записать не удалось
function Write-PerUser($s, [string]$hives, $values) {
	foreach ($root in Get-Hives $hives) {
		$key = ($root -split '\\')[-1]
		$item = $values.PSObject.Properties[$key]
		if (-not $item) { continue }
		$script:only = $root
		try {
			Test-Value $s $item.Value
			$null = & $s.set $s $item.Value
			if ("$(Read-Setting $s)" -ne "$($item.Value)") { $key }
		} catch { $key } finally { $script:only = $null }
	}
}

# что вообще есть в панели, без чтения значений: по этому списку окно показывает функции сразу
function Get-Catalog {
	$settings = foreach ($s in $Settings.Values) {
		$item = @{ category = $s.category; id = $s.id; group = $s.group; title = $s.title; type = $s.type }
		foreach ($key in 'danger', 'reboot') { if ($null -ne $s[$key]) { $item[$key] = $s[$key] } }
		$item
	}
	$tables = foreach ($t in $Tables.Values) { @{ category = $t.category; id = $t.id; title = $t.title; columns = $t.columns } }
	@{ settings = @($settings); tables = @($tables) }
}

# долгое (поиск обновлений, подсчёт файлов, проверка связи) читается только по кнопке: запрос с only
$Heavy = @('pending', 'rules', 'disk.tempSize', 'disk.cacheSize', 'net.diag')

function Invoke-Query($category, $only) {
	$settings = foreach ($s in $Settings.Values) {
		if ($s.category -ne $category -or ($only -and @($only) -notcontains $s.id)) { continue }
		$item = @{ id = $s.id; group = $s.group; title = $s.title; type = $s.type; status = 'ok' }
		foreach ($key in 'min', 'max', 'unit', 'input', 'danger', 'reboot', 'user') { if ($null -ne $s[$key]) { $item[$key] = $s[$key] } }
		if (-not $only -and $Heavy -contains $s.id) { $item.status = 'deferred'; $item; continue }
		try {
			$item.value = Read-Setting $s
			if ($s.options) { $item.options = @(& $s.options $s) }
		} catch {
			$item.status = Get-Status $_
			$item.message = "$($_.Exception.Message)"
		}
		$item
	}
	$tables = foreach ($t in $Tables.Values) {
		if ($t.category -ne $category -or ($only -and @($only) -notcontains $t.id)) { continue }
		$item = @{ id = $t.id; title = $t.title; columns = $t.columns; actions = @($t.actions.Keys | Sort-Object); status = 'ok' }
		if (-not $only -and $Heavy -contains $t.id) { $item.status = 'deferred'; $item.rows = @(); $item; continue }
		try { $item.rows = @(& $t.rows) } catch { $item.status = Get-Status $_; $item.message = "$($_.Exception.Message)"; $item.rows = @() }
		$item
	}
	@{ settings = @($settings); tables = @($tables); partial = [bool]$only }
}

function Invoke-Apply($changes) {
	$results = foreach ($change in $changes) {
		$result = @{ id = "$($change.id)"; key = "$($change.key)"; ok = $false; status = 'ok' }
		try {
			if ($change.key) {
				# действие со строкой таблицы
				$table = $Tables["$($change.id)"]
				$action = if ($table) { $table.actions["$($change.value)"] }
				if (-not $action) { throw 'нет такого действия' }
				$result.title = "$($table.title): $($change.value) — $($change.key)"
				& $action "$($change.key)"
				$result.ok = $true
			} else {
				$s = $Settings["$($change.id)"]
				if (-not $s -or -not $s.set) { throw 'такую настройку изменить нельзя' }
				$result.title = $s.title
				if ($s.check) { & $s.check }
				# подготовка до проверки значения (например, создать схему питания, присланную с ПК преподавателя)
				if ($s.prepare -and -not $change.value.perUser) { & $s.prepare $s $change }
				$value = $change.value
				$each = $value.perUser		# возврат прежних значений по пользователям
				$hives = Get-SharedScope $s
				if ($each) { $hives = if ($s.students) { 'students' } elseif ($s.user) { 'all' } else { throw 'эта настройка общая для компьютера' } }
				else { Test-Value $s $value }
				if ($s.type -ne 'action') {
					try { $result.previous = if ($hives) { @{ perUser = Read-PerUser $s $hives } } else { Read-Setting $s } }
					catch { $result.previous = $null }
				}
				if ($each) {
					$failed = @(Write-PerUser $s $hives $each)
					$result.value = @{ perUser = Read-PerUser $s $hives }
					$result.ok = $failed.Count -eq 0
					if (-not $result.ok) { $result.status = 'error'; $result.message = "не вернулось у пользователей: $($failed.Count)" }
				}
				elseif ($s.type -eq 'action') { $null = & $s.set $s $value; $result.ok = $true }
				else {
					$written = & $s.set $s $value
					$result.value = Read-Setting $s
					$expected = if ($s.type -eq 'image' -or $s.type -eq 'text' -and $null -ne $written) { "$written" } elseif ($s.type -eq 'color') { "$value".ToUpper() } else { $value }
					# имя компьютера меняется только после перезагрузки
					$result.ok = if ($s.reboot) { $true } else { "$($result.value)" -eq "$expected" }
					if ($s.reboot) { $result.reboot = $true; $result.value = $value }
					if (-not $result.ok) { $result.status = 'error'; $result.message = 'после записи значение не изменилось (возможно, им управляет политика)' }
				}
			}
		} catch {
			$result.status = Get-Status $_
			$result.message = "$($_.Exception.Message)"
		}
		$result
	}
	@{ results = @($results) }
}

$script:scope = if ($Request.scope -eq 'all') { 'all' } else { 'user' }
$script:desktopChanged = $false
try {
	if ($Request.op -eq 'apply') {
		$answer = Invoke-Apply $Request.changes
		if ($script:desktopChanged) { try { Update-Desktop } catch { $answer.warning = "рабочий стол обновится после входа: $($_.Exception.Message)" } }
	} elseif ($Request.op -eq 'key') {
		# caps: что умеет этот ПК; Master не отправляет обновление Veyon («detach») тому, кто не умеет, иначе он повесил бы очередь
		$answer = @{ key = [Convert]::ToBase64String((Open-PasswordKey).ExportCspBlob($false)); caps = @('detach', 'visible') }
	} elseif ($Request.op -eq 'password') {
		Set-AccountPassword $Request
		$answer = @{ ok = $true }
	} elseif ($Request.op -eq 'install') {
		$answer = Install-FromShare $Request
	} elseif ($Request.op -eq 'catalog') {
		$answer = Get-Catalog
	} else {
		$answer = Invoke-Query "$($Request.category)" $Request.only
	}
} finally {
	Close-Hives
}
$answer.v = 1
$answer
