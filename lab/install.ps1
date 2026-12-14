# Тихая установка на компьютеры из списка под учётной записью админа. Запускается кнопками плагина.
param(
	[string]$Installer,
	[string]$Arguments = '/S',
	# Inno Setup: пройти установку на ПК-образце и повторить те же ответы на остальных
	[switch]$Record,
	# ПК-образец: окно установщика открывается там, а преподаватель проходит его через удалённое управление
	[string]$Sample,
	[Parameter(Mandatory = $true)][string]$ComputersFile,
	# модули (lab.dll;remotesettings.dll): копируются в Veyon после успешной установки официального установщика
	[string]$Plugin,
	# «Обновить Veyon»: только там, где Veyon стоит, и приложение преподавателя не добавляется
	[switch]$UpdateVeyon,
	# версия Veyon, под которую собран lab.dll; на любой другой он роняет службу
	[string]$PluginVersion,
	# пароль зашифрован DPAPI: прочитать может только тот же пользователь на этом же ПК
	[string]$CredentialFile = "$env:APPDATA\lab-admin.xml",
	# окно программы читает отсюда ход: строки «компьютер <таб> состояние <таб> текст»
	[string]$StatusFile
)
$ErrorActionPreference = 'Stop'

function Report([string]$computer, [string]$state, [string]$text) {
	if ($StatusFile) {
		[IO.File]::AppendAllText($StatusFile, "$computer`t$state`t$($text -replace '\s+', ' ')`r`n", (New-Object Text.UTF8Encoding $false))
	}
}
trap { Report '*' 'error' $_.Exception.Message; break }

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
	if (-not $credential) { Report '*' 'error' 'Пароль не введён, установка отменена.'; Write-Host 'Пароль не введён, установка отменена.'; return }
	$credential | Export-Clixml -LiteralPath $CredentialFile
}

. "$PSScriptRoot\lab-trust.ps1"
Add-Trusted $computers

# Установщик с окном на ПК-образце: запускается в сеансе вошедшего пользователя и пишет ответы (/SAVEINF).
# На этом ПК (преподавателя) ничего не устанавливается.
function Invoke-Sample([string]$computer, [string]$answersCopy) {
	Report $computer 'run' 'Открываю окно установщика…'
	$session = New-AdminSession $computer $credential
	$dir = $null
	try {
		# своя новая папка: пользователь ПК не сможет подменить файл перед запуском от админа
		$dir = Invoke-Command -Session $session { (New-Item -ItemType Directory -Path "$env:ProgramFiles\lab-install-$([guid]::NewGuid())").FullName }
		Report $computer 'run' 'Копирую установщик на ПК-образец…'
		Copy-Item -LiteralPath $file.FullName -Destination $dir -ToSession $session
		Report $computer 'run' 'Открываю окно установщика…'
		Invoke-Command -Session $session -ArgumentList $dir, $file.Name, "$($file.VersionInfo.ProductName)".Trim() {
			param($dir, $name, $product)
			$ErrorActionPreference = 'Stop'
			# та же программа уже стоит: пометка «только чтение» (Packet Tracer ставит её на свои примеры)
			# остановила бы установку поверх вопросом про каждый такой файл
			if ($product) {
				Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction SilentlyContinue |
					Where-Object { $_.DisplayName -eq $product -and $_.InstallLocation -like "$env:ProgramFiles*\?*" -and (Test-Path -LiteralPath $_.InstallLocation) } |
					ForEach-Object { Get-ChildItem -LiteralPath $_.InstallLocation -Recurse -File | Where-Object IsReadOnly | ForEach-Object { $_.IsReadOnly = $false } }
			}
			$user = (Get-CimInstance Win32_ComputerSystem).UserName
			if (-not $user) { throw 'на ПК-образце никто не вошёл в Windows: войдите там или выберите другой' }
			$quote = { param($text) $text -replace "'", "''" }
			$start = "Start-Process -FilePath '$(& $quote "$dir\$name")' -ArgumentList '/SAVEINF=`"$(& $quote "$dir\answers.inf")`"'"
			$code = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($start))
			$action = New-ScheduledTaskAction -Execute powershell.exe -Argument "-NoProfile -WindowStyle Hidden -EncodedCommand $code"
			# с наивысшими правами: у админа установщик не спросит пароль, у обычного пользователя спросит
			$principal = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Highest
			$null = Register-ScheduledTask -TaskName lab-install -Action $action -Principal $principal -Force
			Start-ScheduledTask -TaskName lab-install
		}
		Report $computer 'run' 'Пройдите установку в окне удалённого управления. Если спросит пароль — это пароль админа того ПК'
		# установщик и его копия во временной папке держат путь к нашей папке в командной строке
		$running = { Invoke-Command -Session $session -ArgumentList $dir { param($dir) [bool](Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -and $_.CommandLine.Contains($dir) }) } }
		$limit = (Get-Date).AddMinutes(1)
		while (-not (& $running)) {
			if ((Get-Date) -gt $limit) { throw 'установщик на ПК-образце не запустился' }
			Start-Sleep 2
		}
		$limit = (Get-Date).AddMinutes(30)
		while (& $running) {
			if ((Get-Date) -gt $limit) { throw 'установку на ПК-образце не закончили за 30 минут' }
			Start-Sleep 2
		}
		if (-not (Invoke-Command -Session $session -ArgumentList $dir { param($dir) Test-Path -LiteralPath "$dir\answers.inf" })) {
			throw 'установка на ПК-образце отменена или не закончена'
		}
		Copy-Item -LiteralPath "$dir\answers.inf" -Destination $answersCopy -FromSession $session
	} finally {
		if ($dir) {
			Invoke-Command -Session $session -ArgumentList $dir {
				param($dir)
				Unregister-ScheduledTask -TaskName lab-install -Confirm:$false -ErrorAction SilentlyContinue
				Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -and $_.CommandLine.Contains($dir) -and $_.ProcessId -ne $PID } |
					ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
				Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
			}
		}
		Remove-PSSession $session
	}
}

if ($Record) {
	if (-not $Sample) { throw 'Не выбран ПК-образец' }
	$answers = Join-Path $env:TEMP "lab-answers-$([guid]::NewGuid()).inf"
	try { Invoke-Sample $Sample $answers }
	catch {
		Report $Sample 'error' "ОШИБКА: $($_.Exception.Message)"
		throw "На остальные компьютеры ничего не отправлено: $($_.Exception.Message)"
	}
	$appDir = ((Get-Content -LiteralPath $answers) -match '^Dir=' | Select-Object -First 1) -replace '^Dir='
	Report $Sample 'ok' 'OK, установлено вами (ПК-образец)'
	Write-Host "${Sample}: OK (ПК-образец)"
	$computers = @($computers | Where-Object { $_ -ne $Sample })
	if (-not $computers) { Remove-Item -LiteralPath $answers -ErrorAction SilentlyContinue; Report '*' 'end'; return }
}

# установка на один ПК; выполняется в своём потоке, поэтому всё нужное получает аргументами и выводит только итог
$install = {
	param([string]$computer, [hashtable]$settings)
	$ErrorActionPreference = 'Stop'
	$file = $settings.File
	$Arguments = $settings.Arguments
	$Record = $settings.Record
	$answers = $settings.Answers
	$appDir = $settings.AppDir
	$plugins = $settings.Plugins
	$PluginVersion = $settings.PluginVersion
	$UpdateVeyon = $settings.UpdateVeyon
	$credential = $settings.Credential
	. "$($settings.Folder)\lab-trust.ps1"

	$session = $null
	try {
		$settings.Stages[$computer] = 'Подключаюсь…'
		$session = New-AdminSession $computer $credential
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
			$settings.Stages[$computer] = 'Копирую установщик…'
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
			$settings.Stages[$computer] = 'Устанавливаю…'
			$code = Invoke-Command -Session $session -ArgumentList "$dir\$($file.Name)", $run, $appDir {
				param($path, $arguments, $appDir, $minutes = 20)
				# Inno в тихом режиме отменяет установку поверх, если старый файл «только для чтения»
				if ($appDir -like "$env:ProgramFiles*\?*" -and (Test-Path -LiteralPath $appDir)) {
					Get-ChildItem -LiteralPath $appDir -Recurse -File | Where-Object IsReadOnly | ForEach-Object { $_.IsReadOnly = $false }
				}
				$setup = if ($path -like '*.msi') {
					Start-Process msiexec.exe -ArgumentList "/i `"$path`" /qn /norestart" -PassThru
				} else {
					Start-Process $path -ArgumentList $arguments -PassThru
				}
				$null = $setup.Handle   # без этого PowerShell 5.1 не отдаёт код выхода
				# не -Wait: установщик с окном (его здесь никто не видит) ждал бы вечно
				if (-not $setup.WaitForExit([int]($minutes * 60000))) {
					taskkill.exe /T /F /PID $setup.Id | Out-Null
					return 1460
				}
				# загрузчик мог запустить сам установщик и выйти: его ждём ещё, но оставшуюся работать программу — нет
				$grace = (Get-Date).AddMinutes([Math]::Min(5, $minutes))
				while ((Get-CimInstance Win32_Process -Filter "ParentProcessId=$($setup.Id)") -and (Get-Date) -lt $grace) { Start-Sleep 2 }
				$setup.ExitCode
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
		$status = switch ($code) { 0 { 'OK' } 3010 { 'OK, нужна перезагрузка' } 1460 { 'ОШИБКА: установщик не закончил за 20 минут и остановлен. Обычно он открыл окно, которого на этом ПК не видно: проверьте ключ тихой установки' } default { "ОШИБКА, код $code" } }
		# антивирус на том ПК мог остановить установщик: это важнее кода выхода
		$threat = Invoke-Command -Session $session -ArgumentList $dir {
			param($folder)
			# Defender на ПК может не быть (сторонний антивирус, урезанная Windows): это не ошибка установки
			try {
				$found = Get-MpThreatDetection -ErrorAction Stop | Where-Object { "$($_.Resources)".Contains($folder) } | Select-Object -First 1
				if ($found) { (Get-MpThreat -ThreatID $found.ThreatID -ErrorAction Stop).ThreatName }
			} catch {}
		}
		if ($threat) { $status = "ОШИБКА: антивирус на ПК распознал установщик как вирус ($threat). Не запускайте этот файл" }
		if ($UpdateVeyon -and $file.Name -like 'veyon-lab-*' -and $code -eq 4) { $status = 'OK, но удалённое управление не настроено (C:\ProgramData\Veyon-lab-setup.log на том ПК)' }
		if ($UpdateVeyon -and $file.Name -like 'veyon-lab-*' -and $code -eq 3) { $status = 'ОШИБКА: на ПК открыт Veyon Master — закройте и повторите' }
		if ($UpdateVeyon -and $status -eq 'OK') { $status = if ($veyon.Master) { 'OK, с приложением преподавателя' } else { 'OK, без приложения преподавателя (его там не было)' } }
		}
	} catch {
		$status = "ОШИБКА: $($_.Exception.Message)"
	} finally {
		if ($session) { Remove-PSSession $session }
	}
	$status
}

# все выбранные ПК сразу, каждый в своём потоке: по одному сто компьютеров обновлялись бы часами
$settings = @{
	File = $file; Arguments = $Arguments; Record = [bool]$Record; Answers = $answers; AppDir = $appDir
	Plugins = $plugins; PluginVersion = $PluginVersion; UpdateVeyon = [bool]$UpdateVeyon
	Credential = $credential; Folder = $PSScriptRoot
	# этапы пишут потоки, а в файл их переносит только этот
	Stages = [hashtable]::Synchronized(@{})
}
$shown = @{}
$pool = [runspacefactory]::CreateRunspacePool(1, $computers.Count)
$pool.Open()
$jobs = @(foreach ($computer in $computers) {
	$shell = [powershell]::Create()
	$shell.RunspacePool = $pool
	$null = $shell.AddScript($install.ToString()).AddArgument($computer).AddArgument($settings)
	[pscustomobject]@{ Computer = $computer; Status = $null; Shell = $shell; Handle = $shell.BeginInvoke() }
})
Write-Host "Компьютеров: $($jobs.Count), все сразу. Результаты появляются по мере готовности."
$started = Get-Date
$done = 0
while ($done -lt $jobs.Count) {
	Start-Sleep -Milliseconds 500
	foreach ($job in $jobs | Where-Object { $null -eq $_.Status }) {
		$stage = $settings.Stages[$job.Computer]
		if ($stage -and $shown[$job.Computer] -ne $stage) { $shown[$job.Computer] = $stage; Report $job.Computer 'run' $stage }
	}
	foreach ($job in @($jobs | Where-Object { $null -eq $_.Status -and $_.Handle.IsCompleted })) {
		try { $job.Status = "$($job.Shell.EndInvoke($job.Handle) | Select-Object -Last 1)" }
		catch { $job.Status = "ОШИБКА: $($_.Exception.Message)" }
		$job.Shell.Dispose()
		$done++
		$state = if ($job.Status -like 'OK*') { 'ok' } elseif ($job.Status -like 'Пропущено*') { 'skip' } else { 'error' }
		Report $job.Computer $state $job.Status
		Write-Host "[$done из $($jobs.Count)] $($job.Computer): $($job.Status)"
	}
}
$pool.Close()
Report '*' 'end'
Write-Host "Заняло: $([math]::Round(((Get-Date) - $started).TotalMinutes, 1)) мин."
$results = $jobs | Select-Object Computer, Status

if ($Record) { Remove-Item -LiteralPath $answers -ErrorAction SilentlyContinue }
$results | Format-Table -AutoSize -Wrap
if ($results.Status -contains 'ОШИБКА, код 5') {
	Write-Host 'Код 5 у установщиков Inno Setup — установка прервана на самом ПК. Часто программа там уже стоит: удалите старую или пройдите установку на ПК-образце.'
}
# код установщика — не про пароль; подсказываем только когда не удалось само подключение или копирование
if ($results.Status -like 'ОШИБКА:*') { Write-Host 'Если неверен пароль, сохраните его заново: «Настройки» → «Установка программ».' }
