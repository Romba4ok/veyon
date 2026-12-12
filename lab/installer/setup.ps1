# Выполняется из распакованной папки установщика. Правило: что стояло — то и обновляется.
# Нет Veyon Master — он не появится; есть — заменяется на нашу сборку вместе с его модулями.
param(
	[switch]$UpdateOnly,   # только там, где Veyon уже стоит
	[switch]$Master        # поставить приложение преподавателя и там, где его не было
)
$ErrorActionPreference = 'Stop'
$log = "$env:ProgramData\Veyon-lab-setup.log"
function Note([string]$text) { Add-Content -LiteralPath $log -Value "$(Get-Date -Format s) $text" -Encoding UTF8 }

function Get-VeyonDir {
	$service = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
	if ($service) { Split-Path ($service -replace '^"([^"]+)".*$', '$1') }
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

# WinRM — для «Обновить Veyon», «Установить программу» и «Командной строки». Пускает только ПК преподавателя.
function Enable-Management([string[]]$From) {
	# уже отвечает — не перезапускаем: это оборвало бы установку, идущую через него
	if ((Get-Service WinRM).Status -ne 'Running' -or -not (Get-NetTCPConnection -LocalPort 5985 -State Listen -ErrorAction SilentlyContinue)) {
		$null = Enable-PSRemoting -Force -SkipNetworkProfileCheck
	}
	Set-Service WinRM -StartupType Automatic
	# без домена админ, вошедший по сети, иначе получает урезанные права
	$null = New-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System' `
		-Name LocalAccountTokenFilterPolicy -Value 1 -PropertyType DWord -Force
	Get-NetFirewallRule -Name 'WINRM-HTTP*' | Set-NetFirewallRule -RemoteAddress $From
	Get-NetFirewallRule -Name 'WINRM-HTTP-In-TCP*' | Enable-NetFirewallRule
	Note "WinRM: включён, доступ только с $($From -join ', ')"
}

try {
	$payload = $PSScriptRoot
	$official = Get-ChildItem -LiteralPath $payload -Filter 'veyon-*-setup.exe' | Select-Object -First 1
	$expected = (Get-Content -LiteralPath "$payload\version.txt" -Raw).Trim()
	$veyon = Get-VeyonDir
	if (-not $veyon -and $UpdateOnly) { Note 'Veyon не установлен: пропущено'; exit 2 }
	$withMaster = $Master -or ($veyon -and (Test-Path -LiteralPath "$veyon\veyon-master.exe"))
	if ($withMaster -and (Get-Process veyon-master -ErrorAction SilentlyContinue)) { Note 'открыт Veyon Master'; exit 3 }

	$options = @('/S')
	if (-not $withMaster) { $options += '/NoMaster' }
	Note "установка: было $(if ($veyon) { $veyon } else { 'не установлено' }), Master: $withMaster"
	$setup = Start-Process -FilePath $official.FullName -ArgumentList $options -Wait -PassThru
	if ($setup.ExitCode -notin 0, 3010) { Note "установщик Veyon: код $($setup.ExitCode)"; exit 1 }

	$veyon = Get-VeyonDir
	if (-not $veyon) { Note 'служба VeyonService не появилась'; exit 1 }
	$found = (Get-Item "$veyon\veyon-server.exe").VersionInfo.FileVersion
	# модули собраны под одну версию: на другой они роняют службу
	if ($found -ne $expected) { Note "стоит Veyon $found, а модули для $expected"; exit 1 }

	Stop-Service VeyonService -Force
	try {
		Copy-Item -Path "$payload\student\*.dll" -Destination "$veyon\plugins\" -Force
		if ($withMaster) {
			Copy-Item -Path "$payload\master\plugins\*.dll" -Destination "$veyon\plugins\" -Force
			Copy-Item -LiteralPath "$payload\master\veyon-master.exe" -Destination "$veyon\" -Force
			if (Test-Path -LiteralPath "$payload\master\ffmpeg.exe") { Copy-Item -LiteralPath "$payload\master\ffmpeg.exe" -Destination "$veyon\" -Force }
		}
		try { Import-TeacherKey $veyon $payload } catch { Note "ключ преподавателя: $($_.Exception.Message)" }
	} finally {
		Start-Service VeyonService
	}
	# не получилось — Veyon всё равно установлен
	try { Enable-WakeOnLan } catch { Note "Wake-on-LAN: $($_.Exception.Message)" }
	$managed = $true
	try { Enable-Management @(Get-Content -LiteralPath "$payload\teacher.txt" | Where-Object { $_ }) }
	catch { $managed = $false; Note "WinRM: $($_.Exception.Message)" }
	Note "готово: Veyon $found"
	if (-not $managed) { exit 4 }
	exit $setup.ExitCode
} catch {
	Note "ошибка: $($_.Exception.Message)"
	exit 1
}
