# Выполняется из распакованной папки установщика. Правило: что стояло — то и обновляется.
# Нет Veyon Master — он не появится; есть — заменяется на нашу сборку вместе с его модулями.
param(
	[switch]$UpdateOnly,   # только там, где Veyon уже стоит
	[switch]$Master,       # поставить приложение преподавателя и там, где его не было
	[string]$Dir           # папка из мастера установки; действует только там, где Veyon ещё нет
)
$ErrorActionPreference = 'Stop'
$log = "$env:ProgramData\Veyon-lab-setup.log"
function Note([string]$text) { Add-Content -LiteralPath $log -Value "$(Get-Date -Format s) $text" -Encoding UTF8 }

function Get-VeyonDir {
	$service = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
	if ($service) { Split-Path ($service -replace '^"([^"]+)".*$', '$1') }
}

# Официальный установщик в тихом режиме молча пропускает занятые файлы: получается смесь старой и новой
# версии, и сервер не запускается. Поэтому до него останавливаем всё, что запущено из папки Veyon.
function Stop-Veyon([string]$veyon) {
	Stop-Service VeyonService -Force
	foreach ($i in 1..20) {
		$busy = @(Get-Process | Where-Object { $_.Path -like "$veyon\*" })
		if (-not $busy) { return }
		$busy | Stop-Process -Force -ErrorAction SilentlyContinue
		Start-Sleep -Milliseconds 500
	}
	throw "не остановились: $(($busy.ProcessName | Sort-Object -Unique) -join ', ')"
}

# С выключенным брандмауэром порт WinRM открыт всей сети, поэтому включаем его. Сначала разрешаем сам Veyon,
# иначе после включения до ПК не достучаться
function Enable-Firewall([string]$veyon) {
	foreach ($program in 'veyon-server', 'veyon-worker') {
		$name = "Veyon-lab-$program"
		if (-not (Get-NetFirewallRule -Name $name -ErrorAction SilentlyContinue)) {
			$null = New-NetFirewallRule -Name $name -DisplayName $name -Direction Inbound -Action Allow -Program "$veyon\$program.exe"
		}
	}
	# «Общедоступная сеть» остаётся выключенной намеренно (Disable-PublicFirewall), её не включаем
	$off = @(Get-NetFirewallProfile | Where-Object { "$($_.Enabled)" -ne 'True' -and $_.Name -ne 'Public' })
	if (-not $off) { return }
	Set-NetFirewallProfile -Name $off.Name -Enabled True
	Note "брандмауэр Windows включён: был выключен ($($off.Name -join ', '))"
}

# Wake-on-LAN, чтобы выключенный ПК будился кнопкой «Включить». В BIOS его включают отдельно.
function Enable-WakeOnLan {
	$wired = @(Get-NetAdapter -Physical | Where-Object MediaType -eq '802.3')
	if (-not $wired.Count) { Note 'Wake-on-LAN: проводного адаптера нет'; return }
	foreach ($adapter in $wired) {
		try {
			# без перезапуска адаптера: связь во время удалённой установки не рвётся
			Set-NetAdapterPowerManagement -Name $adapter.Name -WakeOnMagicPacket Enabled -NoRestart
			# S5WakeOnLan — пробуждение из выключенного состояния у части карт
			foreach ($keyword in '*WakeOnMagicPacket', 'S5WakeOnLan') {
				if (Get-NetAdapterAdvancedProperty -Name $adapter.Name -RegistryKeyword $keyword -ErrorAction SilentlyContinue) {
					Set-NetAdapterAdvancedProperty -Name $adapter.Name -RegistryKeyword $keyword -RegistryValue 1 -NoRestart
				}
			}
			$null = & powercfg.exe /deviceenablewake $adapter.InterfaceDescription
			Note "Wake-on-LAN: включён на «$($adapter.Name)»"
		} catch { Note "Wake-on-LAN: не включён на «$($adapter.Name)»: $($_.Exception.Message)" }
	}
	# при быстром запуске выключенный ПК на многих платах по сети не просыпается
	Set-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Power' -Name HiberbootEnabled -Value 0 -Type DWord
}

# ключ преподавателя — только на ПК, где нет ни одного открытого ключа: чужую настройку не меняем
function Import-TeacherKey([string]$veyon, [string]$payload) {
	$keys = @(Get-ChildItem -Path "$payload\keys\*.pem" -ErrorAction SilentlyContinue)
	if (-not $keys) { return }
	$cli = "$veyon\veyon-cli.exe"
	if (@(& $cli authkeys list) -match '/public') { Note 'ключ: свой уже есть, не меняю'; return }
	foreach ($key in $keys) {
		$null = & $cli authkeys import "$($key.BaseName)/public" $key.FullName
		if ($LASTEXITCODE) { throw "не импортирован ключ $($key.BaseName)" }
	}
	# 1 — вход по ключу, как на ПК преподавателя
	$null = & $cli config set Authentication/Method 1
	if ($LASTEXITCODE) { throw 'не включён вход по ключу' }
	Note "ключ преподавателя добавлен: $($keys.BaseName -join ', ')"
}

# Копию закрытого ключа кладут рядом с рабочим файлом, и тогда её читает любой пользователь ПК, а с ней можно
# управлять всеми компьютерами. Такие файлы оставляем только администраторам и системе. Рабочий файл «key» там, где
# есть Master, не трогаем: его права настраивают под преподавателя.
function Protect-PrivateKey([bool]$withMaster, [string]$folder = "$env:ProgramData\Veyon\keys\private") {
	$admins = 'S-1-5-32-544', 'S-1-5-18'
	foreach ($file in Get-ChildItem -LiteralPath $folder -Recurse -File -ErrorAction SilentlyContinue) {
		$open = (Get-Acl -LiteralPath $file.FullName).GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier]) |
			Where-Object { "$($_.AccessControlType)" -eq 'Allow' -and $_.IdentityReference.Value -notin $admins }
		if (-not $open) { continue }
		if ($withMaster -and $file.Name -eq 'key') { Note "внимание: закрытый ключ читают не только администраторы: $($file.FullName)"; continue }
		$acl = New-Object Security.AccessControl.FileSecurity
		$acl.SetAccessRuleProtection($true, $false)
		foreach ($sid in $admins) {
			$acl.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule(
				(New-Object Security.Principal.SecurityIdentifier $sid), 'FullControl', 'Allow')))
		}
		# владелец может вернуть себе доступ, поэтому владельцем становятся администраторы
		$acl.SetOwner((New-Object Security.Principal.SecurityIdentifier $admins[0]))
		Set-Acl -LiteralPath $file.FullName -AclObject $acl
		Note "закрытый ключ оставлен только администраторам: $($file.FullName)"
	}
}

# Ключ преподавателя обычно читают только администраторы, и тогда Master, открытый с ярлыка без повышения, пишет
# «Невозможно выполнить аутентификацию». Ставим ярлыкам «Запуск от имени администратора». Права на ключ не меняем;
# где его читает и группа преподавателей, ярлыки не трогаем: лишний запрос пароля им не нужен.
function Set-MasterElevation {
	$keys = @(Get-ChildItem -Path "$env:ProgramData\Veyon\keys\private\*\key" -ErrorAction SilentlyContinue)
	if (-not $keys) { return }
	$others = $keys | ForEach-Object { (Get-Acl -LiteralPath $_.FullName).GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier]) } |
		Where-Object { "$($_.AccessControlType)" -eq 'Allow' -and $_.IdentityReference.Value -notin 'S-1-5-32-544', 'S-1-5-18' }
	if ($others) { return }
	$folders = @("$env:ProgramData\Microsoft\Windows\Start Menu", "$env:PUBLIC\Desktop") + @(
		foreach ($userProfile in Get-ChildItem -LiteralPath "$env:SystemDrive\Users" -Directory) {
			foreach ($folder in 'Desktop', 'AppData\Roaming\Microsoft\Windows\Start Menu',
								'AppData\Roaming\Microsoft\Internet Explorer\Quick Launch\User Pinned\TaskBar') {
				"$($userProfile.FullName)\$folder"
			}
		})
	$shell = New-Object -ComObject WScript.Shell
	foreach ($link in Get-ChildItem -Path ($folders | Where-Object { Test-Path -LiteralPath $_ }) -Filter *.lnk -Recurse -ErrorAction SilentlyContinue) {
		if ($shell.CreateShortcut($link.FullName).TargetPath -notlike '*\veyon-master.exe') { continue }
		$bytes = [IO.File]::ReadAllBytes($link.FullName)
		# бит RunAsUser в заголовке ярлыка
		if ($bytes[0x15] -band 0x20) { continue }
		$bytes[0x15] = $bytes[0x15] -bor 0x20
		[IO.File]::WriteAllBytes($link.FullName, $bytes)
		Note "ярлык запускает Master от имени администратора: $($link.FullName)"
	}
}

# У Configurator значок внутри официального exe, поэтому логотип задаётся ярлыкам. Ярлыкам Master тоже: для кнопки на
# панели задач Windows берёт значок ярлыка и долго держит в кэше прежний значок того же exe.
function Set-ShortcutIcons([string]$veyon) {
	$shell = New-Object -ComObject WScript.Shell
	$folders = "$env:ProgramData\Microsoft\Windows\Start Menu", "$env:PUBLIC\Desktop"
	foreach ($link in Get-ChildItem -Path $folders -Filter *.lnk -Recurse -ErrorAction SilentlyContinue) {
		$shortcut = $shell.CreateShortcut($link.FullName)
		if ($shortcut.TargetPath -notmatch '\\veyon-(master|configurator)\.exe$') { continue }
		$shortcut.IconLocation = "$veyon\logo.ico,0"
		$shortcut.Save()
	}
}

# Брандмауэр Windows для профиля «Общедоступная сеть» выключается: ПК колледжа часто получают этот профиль после
# обновления или смены сети, и тогда Veyon (11100), показ экрана и установка из папки не доходят до ПК. Частная сеть и
# домен не меняются; правила Veyon-lab-WinRM остаются, но на общедоступной сети их защита не действует.
# служба Veyon поднимается после каждого сбоя (по умолчанию — только после первого: второй сбой оставлял ПК без Veyon до перезагрузки)
function Set-ServiceRecovery {
	& sc.exe failure VeyonService reset= 86400 actions= restart/5000/restart/5000/restart/10000 | Out-Null
	if ($LASTEXITCODE) { throw "sc failure: код $LASTEXITCODE" }
	& sc.exe failureflag VeyonService 1 | Out-Null
	Note 'служба Veyon: перезапуск после каждого сбоя'
}

function Disable-PublicFirewall {
	if ((Get-NetFirewallProfile -Name Public).Enabled -eq 'False') { Note 'Брандмауэр общедоступной сети уже выключен'; return }
	Set-NetFirewallProfile -Name Public -Enabled False
	Note 'Брандмауэр для общедоступной сети выключен'
}

# WinRM — для «Обновить Veyon», «Установить программу» и «Командной строки». Закрыт для всех: Veyon Master
# открывает его для своего адреса по ключу (plugin\ManagementAccess.cpp), поэтому адреса здесь не нужны.
function Enable-Management {
	# уже отвечает — не перезапускаем: это оборвало бы установку, идущую через него
	if ((Get-Service WinRM).Status -ne 'Running' -or -not (Get-NetTCPConnection -LocalPort 5985 -State Listen -ErrorAction SilentlyContinue)) {
		$null = Enable-PSRemoting -Force -SkipNetworkProfileCheck
	}
	Set-Service WinRM -StartupType Automatic
	# без домена админ, вошедший по сети, иначе получает урезанные права
	$null = New-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System' `
		-Name LocalAccountTokenFilterPolicy -Value 1 -PropertyType DWord -Force
	# тому, кто сейчас подключён (обновление идёт по сети), связь не обрываем
	$connected = (Get-NetTCPConnection -LocalPort 5985 -State Established -ErrorAction SilentlyContinue).RemoteAddress
	foreach ($address in $connected | Where-Object { $_ -match '^\d+(\.\d+){3}$' -and $_ -ne '127.0.0.1' } | Sort-Object -Unique) {
		$null = netsh advfirewall firewall show rule "name=Veyon-lab-WinRM-$address"
		if ($LASTEXITCODE) {
			$null = netsh advfirewall firewall add rule "name=Veyon-lab-WinRM-$address" dir=in action=allow protocol=TCP localport=5985 "remoteip=$address"
		}
		$key = 'HKLM:\SOFTWARE\Veyon-lab\Management'
		if (-not (Test-Path $key)) { $null = New-Item $key -Force }
		$null = New-ItemProperty -LiteralPath $key -Name $address -Force -PropertyType String `
			-Value "$([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())"
	}
	Get-NetFirewallRule -Name 'WINRM-HTTP*' | Disable-NetFirewallRule
	Note 'WinRM: включён, открывает только Veyon преподавателя'
}

# Android-доски: CaspianScreen.exe работает «службой» — без окна и значка в трее, стартует при входе любого пользователя.
# Настоящей службой Windows она быть не может: захват экрана возможен только в сеансе вошедшего. Порты открыты только для
# локальной сети. Окно трансляции открывает ярлык «Трансляция на доски» (второй запуск программы), значок второй раз не появляется.
# Схема кабинетов в Master общая для всех учётных записей ПК (master/src/SharedPlan.*): %ProgramData%\Veyon CCU.
# «Пользователи» могут менять файлы в ней: схему, нарисованную под одной записью, правят и под другой.
function Enable-SharedPlan {
	$dir = Join-Path $env:ProgramData 'Veyon CCU'
	New-Item -ItemType Directory -Force -Path $dir | Out-Null
	& icacls.exe $dir /grant '*S-1-5-32-545:(OI)(CI)M' /T /C /Q | Out-Null
}

function Enable-BoardService([string]$veyon) {
	# caspian-host.exe (C++) есть только в установщике, собранном с -CppHost; у него нет своего окна
	$native = Test-Path -LiteralPath "$veyon\caspian-host.exe"
	$exe = if ($native) { "$veyon\caspian-host.exe" } else { "$veyon\CaspianScreen.exe" }
	if (-not (Test-Path -LiteralPath $exe)) { Note 'Android: программы трансляции в установщике нет, пропущено'; return }
	# правила старых сборок и ручного allow-firewall.bat заменяются нашими
	foreach ($old in 'ScreenCast TCP', 'ScreenCast UDP', 'CaspianScreen TCP', 'CaspianScreen UDP') { $null = netsh advfirewall firewall delete rule "name=$old" }
	foreach ($rule in @(@('Veyon-lab-Android-TCP', 'TCP', '8765-8784'), @('Veyon-lab-Android-UDP', 'UDP', '41234'))) {
		Remove-NetFirewallRule -Name $rule[0] -ErrorAction SilentlyContinue
		$null = New-NetFirewallRule -Name $rule[0] -DisplayName $rule[0] -Direction Inbound -Action Allow -Protocol $rule[1] `
			-LocalPort $rule[2] -RemoteAddress LocalSubnet -Profile Any
	}
	# автозапуск прежней программы из реестра дал бы второй значок
	Remove-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Run' -Name 'CaspianScreen' -ErrorAction SilentlyContinue
	# привязки досок одни на все учётные записи этого ПК: у каждой записи своя копия программы, показ держит та, что на экране
	$shared = "$env:ProgramData\CaspianScreen"
	$null = New-Item -ItemType Directory -Force $shared
	$null = icacls $shared /grant '*S-1-5-32-545:(OI)(CI)M'
	$name = 'Veyon CCU Android'
	$action = New-ScheduledTaskAction -Execute $exe -Argument '--service' -WorkingDirectory $veyon
	# имя группы «Пользователи» зависит от языка Windows: берём по известному SID
	$users = (New-Object Security.Principal.SecurityIdentifier 'S-1-5-32-545').Translate([Security.Principal.NTAccount]).Value
	$principal = New-ScheduledTaskPrincipal -GroupId $users -RunLevel Limited
	$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable `
		-RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1) -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances Parallel # по копии на учётную запись; вторая копия в той же записи сама выходит
	$null = Register-ScheduledTask -TaskName $name -Action $action -Trigger (New-ScheduledTaskTrigger -AtLogOn) `
		-Principal $principal -Settings $settings -Description 'Veyon CCU: код сопряжения и показ экрана на Android-доски' -Force
	$folder = "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\Veyon"
	if ($native) {
		# показ включается из Master: «Android-устройства → Показать мой экран»
		Remove-Item -LiteralPath "$folder\Трансляция на доски.lnk" -ErrorAction SilentlyContinue
	} else {
		$null = New-Item -ItemType Directory -Force $folder
		$link = (New-Object -ComObject WScript.Shell).CreateShortcut("$folder\Трансляция на доски.lnk")
		$link.TargetPath = $exe
		$link.WorkingDirectory = $veyon
		$link.Description = 'Окно трансляции экрана на Android-доски'
		$link.Save()
	}
	# копия из другой папки (старая сборка, ручной запуск) заняла бы порт, и служба молча не запустилась бы
	Get-Process CaspianScreen, caspian-host -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
	Start-Sleep -Seconds 1
	Start-ScheduledTask -TaskName $name -ErrorAction SilentlyContinue
	Note 'Android: служба «Veyon CCU Android» зарегистрирована и запущена, порты 8765-8784 и 41234 открыты для локальной сети'
}

try {
	$payload = $PSScriptRoot
	$official = Get-ChildItem -LiteralPath $payload -Filter 'veyon-*-setup.exe' | Select-Object -First 1
	$expected = (Get-Content -LiteralPath "$payload\version.txt" -Raw).Trim()
	$veyon = Get-VeyonDir
	if (-not $veyon -and $UpdateOnly) { Note 'Veyon не установлен: пропущено'; exit 2 }
	$withMaster = $Master -or ($veyon -and (Test-Path -LiteralPath "$veyon\veyon-master.exe"))
	if ($withMaster -and (Get-Process veyon-master -ErrorAction SilentlyContinue)) { Note 'открыт Veyon CCU'; exit 3 }

	$options = @('/S')
	if (-not $withMaster) { $options += '/NoMaster' }
	# NSIS: /D всегда последним и без кавычек, даже с пробелами в пути
	if (-not $veyon -and $Dir) { $options += "/D=$Dir" }
	Note "установка: было $(if ($veyon) { $veyon } else { 'не установлено' }), Master: $withMaster"
	if ($veyon) { Stop-Veyon $veyon }
	$setup = Start-Process -FilePath $official.FullName -ArgumentList $options -Wait -PassThru
	if ($setup.ExitCode -notin 0, 3010) { Note "установщик Veyon: код $($setup.ExitCode)"; exit 1 }

	$veyon = Get-VeyonDir
	if (-not $veyon) { Note 'служба VeyonService не появилась'; exit 1 }
	Stop-Veyon $veyon
	# все файлы Veyon, а не один: модули собраны под одну версию, на смеси версий сервер не работает
	$old = @(Get-ChildItem "$veyon\veyon-*.dll", "$veyon\veyon-*.exe", "$veyon\plugins\*.dll" |
		Where-Object { $_.Name -notin 'lab.dll', 'remotesettings.dll', 'filebrowser.dll' -and $_.Name -ne 'veyon-master.exe' } |
		Where-Object { $_.VersionInfo.FileVersion -like '4.*' -and $_.VersionInfo.FileVersion -ne $expected })
	if ($old) { Note "остались старые файлы: $(($old.Name) -join ', ')"; Start-Service VeyonService; exit 1 }
	$found = $expected
	try {
		Copy-Item -Path "$payload\student\*.dll" -Destination "$veyon\plugins\" -Force
		if ($withMaster) {
			Copy-Item -Path "$payload\master\plugins\*.dll" -Destination "$veyon\plugins\" -Force
			# работающие CaspianScreen.exe и его ffmpeg держат файлы: копия поверх них не удалась бы (служба Android запускается заново ниже)
			Get-Process CaspianScreen, caspian-host -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
			Get-Process ffmpeg -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$veyon\*" } | Stop-Process -Force -ErrorAction SilentlyContinue
			Start-Sleep -Seconds 1
			Copy-Item -LiteralPath "$payload\master\veyon-master.exe" -Destination "$veyon\" -Force
			if (Test-Path -LiteralPath "$payload\master\ffmpeg.exe") { Copy-Item -LiteralPath "$payload\master\ffmpeg.exe" -Destination "$veyon\" -Force }
			if (Test-Path -LiteralPath "$payload\master\CaspianScreen.exe") { Copy-Item -LiteralPath "$payload\master\CaspianScreen.exe" -Destination "$veyon\" -Force }
			# Master берёт caspian-host.exe в первую очередь: обычный установщик должен его убрать
			if (Test-Path -LiteralPath "$payload\master\caspian-host.exe") {
				Copy-Item -LiteralPath "$payload\master\caspian-host.exe" -Destination "$veyon\" -Force
				# приложение для досок: раздаётся им по «Обновить приложение» в Master
				foreach ($f in 'CaspianScreen.apk', 'CaspianScreen-arm64.apk', 'CaspianScreen.version') {
					if (Test-Path -LiteralPath "$payload\master\$f") { Copy-Item -LiteralPath "$payload\master\$f" -Destination "$veyon\" -Force }
				}
				# версия только для показа: прежняя программа с лишними функциями не остаётся
				Remove-Item -LiteralPath "$veyon\CaspianScreen.exe" -Force -ErrorAction SilentlyContinue
			}
			else { Remove-Item -LiteralPath "$veyon\caspian-host.exe" -Force -ErrorAction SilentlyContinue }
		}
		Copy-Item -LiteralPath "$payload\logo.ico" -Destination "$veyon\" -Force
		try { Import-TeacherKey $veyon $payload } catch { Note "ключ преподавателя: $($_.Exception.Message)" }
	} finally {
		Start-Service VeyonService
	}
	# не получилось — Veyon всё равно установлен
	try { Protect-PrivateKey $withMaster } catch { Note "права на закрытый ключ: $($_.Exception.Message)" }
	if ($withMaster) { try { Set-ShortcutIcons $veyon } catch { Note "значки ярлыков: $($_.Exception.Message)" } }
	if ($withMaster) { try { Set-MasterElevation } catch { Note "ярлыки Master: $($_.Exception.Message)" } }
	if ($withMaster) { try { Enable-BoardService $veyon } catch { Note "Android-служба: $($_.Exception.Message)" } }
	if ($withMaster) { try { Enable-SharedPlan } catch { Note "общая схема кабинетов: $($_.Exception.Message)" } }
	try { Enable-WakeOnLan } catch { Note "Wake-on-LAN: $($_.Exception.Message)" }
	try { Disable-PublicFirewall } catch { Note "брандмауэр общедоступной сети: $($_.Exception.Message)" }
	try { Set-ServiceRecovery } catch { Note "перезапуск службы после сбоя: $($_.Exception.Message)" }
	$server = foreach ($i in 1..30) {
		if (Get-Process veyon-server -ErrorAction SilentlyContinue) { $true; break }
		Start-Sleep 1
	}
	# без вошедшего пользователя сервер не запускается — это не ошибка
	if (-not $server -and (Get-CimInstance Win32_ComputerSystem).UserName) { Note 'сервер Veyon не запустился'; exit 1 }
	$managed = $true
	try { Enable-Management }
	catch { $managed = $false; Note "WinRM: $($_.Exception.Message)" }
	# после WinRM: у того, кто обновляет по сети, к этому моменту уже есть разрешающее правило
	try { Enable-Firewall $veyon } catch { Note "брандмауэр не включён, порт WinRM открыт всей сети: $($_.Exception.Message)" }
	Note "готово: Veyon $found"
	if (-not $managed) { exit 4 }
	exit $setup.ExitCode
} catch {
	Note "ошибка: $($_.Exception.Message)"
	exit 1
}
