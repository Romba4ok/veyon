# Тихая установка на компьютеры из списка под учётной записью админа. Запускается кнопками плагина.
param(
	[string]$Installer,
	[string]$Arguments = '/S',
	# Inno Setup: пройти установку здесь и повторить те же ответы на остальных
	[switch]$Record,
	[Parameter(Mandatory = $true)][string]$ComputersFile,
	# модули (lab.dll;remotesettings.dll): копируются в Veyon после успешной установки официального установщика
	[string]$Plugin,
	# «Обновить Veyon»: только там, где Veyon стоит, и приложение преподавателя не добавляется
	[switch]$UpdateVeyon,
	# версия Veyon, под которую собран lab.dll; на любой другой он роняет службу
	[string]$PluginVersion,
	# пароль зашифрован DPAPI: прочитать может только тот же пользователь на этом же ПК
	[string]$CredentialFile = "$env:APPDATA\lab-admin.xml"
)
$ErrorActionPreference = 'Stop'

if (-not $Installer) {
	Add-Type -AssemblyName System.Windows.Forms
	$dialog = New-Object System.Windows.Forms.OpenFileDialog -Property @{ Filter = 'Установщики (*.exe;*.msi)|*.exe;*.msi' }
	if ($dialog.ShowDialog() -ne 'OK') { return }
	$Installer = $dialog.FileName
}
$file = Get-Item -LiteralPath $Installer
$plugins = @($Plugin -split ';' | Where-Object { $_ } | ForEach-Object { (Get-Item -LiteralPath $_).FullName })
# при запуске вручную — версия Veyon этого ПК: под неё lab.dll здесь и работает
if ($plugins -and -not $PluginVersion) {
	$local = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
	if (-not $local) { throw 'Не удалось узнать версию Veyon: укажите -PluginVersion' }
	$PluginVersion = (Get-Item (Join-Path (Split-Path ($local -replace '^"([^"]+)".*$', '$1')) 'veyon-server.exe')).VersionInfo.FileVersion
}

$computers = @(Get-Content -LiteralPath $ComputersFile -Encoding UTF8 | ForEach-Object { $_.Trim() } | Where-Object { $_ -and $_ -notlike '#*' })
if (-not $computers) { throw "Впишите имена компьютеров в $ComputersFile" }

$credential = if (Test-Path -LiteralPath $CredentialFile) { Import-Clixml -LiteralPath $CredentialFile }
# после «Отмены» в окне пароля нельзя ничего запоминать: иначе пароль больше не спросят
if ($credential -isnot [pscredential]) {
	$credential = Get-Credential -Message 'Пароль не сохранён в «Настройках» Veyon. Админ на ученических ПК: имя (без «.\») и пароль'
	if (-not $credential) { Write-Host 'Пароль не введён, установка отменена.'; return }
	$credential | Export-Clixml -LiteralPath $CredentialFile
}

if ($Record) {
	$answers = Join-Path $env:TEMP "lab-answers-$([guid]::NewGuid()).inf"
	Write-Host 'Пройдите установку в открывшемся окне — те же ответы повторятся на выбранных компьютерах.'
	$setup = Start-Process -FilePath $file.FullName -ArgumentList "/SAVEINF=`"$answers`"" -PassThru
	$null = $setup.Handle   # без этого PowerShell 5.1 не отдаёт код выхода
	# именно WaitForExit: -Wait ждал бы и программу, запущенную из последнего окна установки
	$setup.WaitForExit()
	if ($setup.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $answers)) {
		Write-Host "Установка на этом компьютере не завершена (код $($setup.ExitCode)), на остальные ничего не отправлено."
		return
	}
	$appDir = ((Get-Content -LiteralPath $answers) -match '^Dir=' | Select-Object -First 1) -replace '^Dir='
}

# по имени Windows сначала пробует IPv6-адрес fe80:: и ждёт его около минуты на каждом ПК.
# Берём IPv4, если он тоже разрешён в TrustedHosts; иначе подключаемся по имени, как раньше
$trusted = @(try { (Get-Item WSMan:\localhost\Client\TrustedHosts -ErrorAction Stop).Value -split ',' } catch {}) | Where-Object { $_ }
function Get-Target([string]$name) {
	$ip = try { [Net.Dns]::GetHostAddresses($name) | Where-Object AddressFamily -eq 'InterNetwork' | Select-Object -First 1 } catch {}
	if ($ip -and @($trusted | Where-Object { "$ip" -like $_.Trim() })) { return "$ip" }
	$name
}

$results = foreach ($computer in $computers) {
	Write-Host "$computer ..."
	$session = $null
	try {
		$session = New-PSSession -ComputerName (Get-Target $computer) -Credential $credential
		$veyon = if ($UpdateVeyon) {
			Invoke-Command -Session $session {
				$service = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
				$folder = if ($service) { Split-Path ($service -replace '^"([^"]+)".*$', '$1') }
				[pscustomobject]@{ Installed = [bool]$service; Master = [bool]$service -and (Test-Path -LiteralPath "$folder\veyon-master.exe") }
			}
		}
		if ($UpdateVeyon -and -not $veyon.Installed) {
			$status = 'Пропущено: Veyon не установлен'
		} else {
		# своя новая папка: пользователь ПК не сможет подменить файл перед запуском от админа
		$dir = Invoke-Command -Session $session { (New-Item -ItemType Directory -Path "$env:ProgramFiles\lab-install-$([guid]::NewGuid())").FullName }
		try {
			Copy-Item -LiteralPath $file.FullName -Destination $dir -ToSession $session
			$run = $Arguments
			# официальному установщику Veyon: приложение преподавателя — только там, где уже есть
			if ($UpdateVeyon -and $file.Name -notlike 'veyon-lab-*') {
				$run = ($run -replace '(?i)\s*/NoMaster\b').Trim()
				if (-not $veyon.Master) { $run += ' /NoMaster' }
			}
			if ($Record) {
				Copy-Item -LiteralPath $answers -Destination "$dir\answers.inf" -ToSession $session
				$run = "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOADINF=`"$dir\answers.inf`""
			}
			$code = Invoke-Command -Session $session -ArgumentList "$dir\$($file.Name)", $run, $appDir {
				param($path, $arguments, $appDir)
				# Inno в тихом режиме отменяет установку поверх, если старый файл «только для чтения»
				if ($appDir -like "$env:ProgramFiles*\?*" -and (Test-Path -LiteralPath $appDir)) {
					Get-ChildItem -LiteralPath $appDir -Recurse -File | Where-Object IsReadOnly | ForEach-Object { $_.IsReadOnly = $false }
				}
				if ($path -like '*.msi') {
					(Start-Process msiexec.exe -ArgumentList "/i `"$path`" /qn /norestart" -Wait -PassThru).ExitCode
				} else {
					(Start-Process $path -ArgumentList $arguments -Wait -PassThru).ExitCode
				}
			}
			if ($plugins -and $code -in 0, 3010) {
				foreach ($item in $plugins) { Copy-Item -LiteralPath $item -Destination $dir -ToSession $session }
				Invoke-Command -Session $session -ArgumentList $dir, @($plugins | ForEach-Object { Split-Path $_ -Leaf }), $PluginVersion {
					param($folder, $names, $expected)
					$ErrorActionPreference = 'Stop'
					# Veyon может стоять не в Program Files — папку берём из пути службы
					$service = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
					if (-not $service) { throw 'служба VeyonService не найдена' }
					$veyon = Split-Path ($service -replace '^"([^"]+)".*$', '$1')
					$found = (Get-Item "$veyon\veyon-server.exe").VersionInfo.FileVersion
					if ($found -ne $expected) { throw "на компьютере Veyon $found, а lab.dll собран для $expected — плагин не скопирован" }
					Stop-Service VeyonService -Force
					try { foreach ($name in $names) { Copy-Item -LiteralPath "$folder\$name" -Destination "$veyon\plugins\" -Force } }
					finally { Start-Service VeyonService }
				}
			}
		} finally {
			Invoke-Command -Session $session -ArgumentList $dir { param($d) Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
		}
		$status = switch ($code) { 0 { 'OK' } 3010 { 'OK, нужна перезагрузка' } default { "ОШИБКА, код $code" } }
		if ($UpdateVeyon -and $file.Name -like 'veyon-lab-*' -and $code -eq 3) { $status = 'ОШИБКА: на ПК открыт Veyon Master — закройте и повторите' }
		if ($UpdateVeyon -and $status -eq 'OK') { $status = if ($veyon.Master) { 'OK, с приложением преподавателя' } else { 'OK, без приложения преподавателя (его там не было)' } }
		}
	} catch {
		$status = "ОШИБКА: $($_.Exception.Message)"
	} finally {
		if ($session) { Remove-PSSession $session }
	}
	[pscustomobject]@{ Computer = $computer; Status = $status }
}

if ($Record) { Remove-Item -LiteralPath $answers -ErrorAction SilentlyContinue }
$results | Format-Table -AutoSize -Wrap
if ($results.Status -contains 'ОШИБКА, код 5') {
	Write-Host 'Код 5 у установщиков Inno Setup — установка прервана на самом ПК. Часто программа там уже стоит: удалите старую или пройдите установку здесь.'
}
# код установщика — не про пароль; подсказываем только когда не удалось само подключение или копирование
if ($results.Status -like 'ОШИБКА:*') { Write-Host 'Если неверен пароль, сохраните его заново: «Настройки» → «Установка программ».' }
