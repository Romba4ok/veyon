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
	} finally {
		Start-Service VeyonService
	}
	# не получилось — Veyon всё равно установлен
	try { Enable-WakeOnLan } catch { Note "Wake-on-LAN: $($_.Exception.Message)" }
	Note "готово: Veyon $found"
	exit $setup.ExitCode
} catch {
	Note "ошибка: $($_.Exception.Message)"
	exit 1
}
