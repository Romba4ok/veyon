# Командная строка на выбранных компьютерах: команда вводится здесь, выполняется на всех сразу.
# Идёт по WinRM под учётной записью админа (без его пароля не подключиться); запускается из «Настроек».
param(
	[Parameter(Mandatory = $true)][string]$ComputersFile,
	# admin — от имени админа; user — от имени того, кто сейчас вошёл на компьютере
	[ValidateSet('admin', 'user')][string]$As = 'admin',
	# пароль зашифрован DPAPI: прочитать может только тот же пользователь на этом же ПК
	[string]$CredentialFile = "$env:APPDATA\lab-admin.xml",
	[int]$TimeoutSeconds = 300
)
$ErrorActionPreference = 'Stop'

$computers = @(Get-Content -LiteralPath $ComputersFile -Encoding UTF8 | ForEach-Object { $_.Trim() } | Where-Object { $_ -and $_ -notlike '#*' })
if (-not $computers) { throw "Впишите имена компьютеров в $ComputersFile" }

$credential = if (Test-Path -LiteralPath $CredentialFile) { Import-Clixml -LiteralPath $CredentialFile }
if ($credential -isnot [pscredential]) {
	$credential = Get-Credential -Message 'Пароль не сохранён в «Настройках» Veyon. Админ на ученических ПК: имя (без «.\») и пароль'
	if (-not $credential) { Write-Host 'Пароль не введён.'; return }
	$credential | Export-Clixml -LiteralPath $CredentialFile
}

# по имени Windows сначала пробует IPv6-адрес fe80:: и ждёт его около минуты на каждом ПК
$trusted = @(try { (Get-Item WSMan:\localhost\Client\TrustedHosts -ErrorAction Stop).Value -split ',' } catch {}) | Where-Object { $_ }
function Get-Target([string]$name) {
	$ip = try { [Net.Dns]::GetHostAddresses($name) | Where-Object AddressFamily -eq 'InterNetwork' | Select-Object -First 1 } catch {}
	if ($ip -and @($trusted | Where-Object { "$ip" -like $_.Trim() })) { return "$ip" }
	$name
}

# выполняется на ученическом ПК
$remote = {
	param([string]$Command, [string]$As, [hashtable]$Directories, [int]$Seconds)
	$ErrorActionPreference = 'Stop'
	$user = (Get-CimInstance Win32_ComputerSystem).UserName
	if ($As -eq 'user' -and -not $user) { throw 'на компьютере никто не вошёл' }
	# вывод команд админа ученикам не виден; пользовательским нужна папка, куда они могут писать
	$root = if ($As -eq 'user') { "$env:ProgramData\VeyonLabConsole" } else { "$env:SystemRoot\Temp\VeyonLabConsole" }
	$null = New-Item -ItemType Directory -Force $root
	$base = "$root\$([guid]::NewGuid().ToString('N'))"
	$directory = $Directories["$env:COMPUTERNAME"]
	$lines = @('@echo off', 'chcp 65001 >nul')
	if ($directory) { $lines += "cd /d `"$directory`"" }
	$lines += $Command
	$lines += "cd > `"$base.dir`""
	$lines += "echo ok > `"$base.done`""
	[IO.File]::WriteAllLines("$base.cmd", [string[]]$lines, (New-Object Text.UTF8Encoding $false))
	$arguments = "/d /c `"`"$base.cmd`" > `"$base.out`" 2>&1 < nul`""
	$late = $false
	try {
		if ($As -eq 'user') {
			$task = 'VeyonLabConsole-' + (Split-Path $base -Leaf)
			$action = New-ScheduledTaskAction -Execute 'cmd.exe' -Argument $arguments
			$principal = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Limited
			$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
			$null = Register-ScheduledTask -TaskName $task -Action $action -Principal $principal -Settings $settings
			try {
				Start-ScheduledTask -TaskName $task
				$until = (Get-Date).AddSeconds($Seconds)
				$started = Get-Date
				do {
					Start-Sleep -Milliseconds 300
					# команда могла закончиться без отметки (exit): тогда задача уже не выполняется
					$running = (Get-ScheduledTask -TaskName $task).State -eq 'Running'
				} while (-not (Test-Path "$base.done") -and ($running -or ((Get-Date) - $started).TotalSeconds -lt 5) -and (Get-Date) -lt $until)
				$late = -not (Test-Path "$base.done") -and (Get-Date) -ge $until
			} finally {
				Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
				Unregister-ScheduledTask -TaskName $task -Confirm:$false
			}
		} else {
			$process = Start-Process cmd.exe -ArgumentList $arguments -PassThru -WindowStyle Hidden
			if (-not $process.WaitForExit($Seconds * 1000)) {
				$late = $true
				$null = & taskkill.exe /T /F /PID $process.Id
			}
		}
		[pscustomobject]@{
			Name      = "$env:COMPUTERNAME"
			Text      = if (Test-Path "$base.out") { [string](Get-Content -LiteralPath "$base.out" -Raw -Encoding UTF8) } else { '' }
			Directory = if (Test-Path "$base.dir") { "$(Get-Content -LiteralPath "$base.dir" -Encoding UTF8 -TotalCount 1)".Trim() } else { $directory }
			Late      = $late
		}
	} finally {
		Remove-Item "$base.cmd", "$base.out", "$base.dir", "$base.done" -Force -ErrorAction SilentlyContinue
	}
}

$who = if ($As -eq 'admin') { 'АДМИНИСТРАТОР' } else { 'вошедший пользователь' }
$Host.UI.RawUI.WindowTitle = "Командная строка — $who — компьютеров: $($computers.Count)"
Write-Host "Компьютеры: $($computers -join ', ')"
Write-Host "Команды выполняются сразу на всех, от имени: $who."
Write-Host 'Это обычные команды cmd. Команды, которые ждут ответа, ответа не получат. «выход» — закрыть.'

$sessions = @{}   # имя из списка → сеанс
$directories = @{}
try {
	while ($true) {
		Write-Host ''
		$line = Read-Host $(if ($As -eq 'admin') { 'админ' } else { 'пользователь' })
		if (-not $line) { continue }
		if ($line.Trim() -in 'exit', 'выход') { break }

		foreach ($computer in $computers) {
			if ($sessions[$computer] -and $sessions[$computer].State -eq 'Opened') { continue }
			try { $sessions[$computer] = New-PSSession -ComputerName (Get-Target $computer) -Credential $credential }
			catch { $sessions.Remove($computer); Write-Host "--- $computer`n$($_.Exception.Message)" -ForegroundColor Red }
		}
		if (-not $sessions.Count) { continue }

		# на всех одновременно: тридцать компьютеров не должны ждать друг друга
		$failed = $null
		$answers = @(Invoke-Command -Session @($sessions.Values) -ScriptBlock $remote -ArgumentList $line, $As, $directories, $TimeoutSeconds `
			-ErrorAction SilentlyContinue -ErrorVariable failed)
		foreach ($answer in $answers | Sort-Object Name) {
			Write-Host "--- $($answer.Name)" -ForegroundColor Yellow
			if ($answer.Text) { Write-Host $answer.Text.TrimEnd() }
			if ($answer.Late) { Write-Host "не уложилась в $TimeoutSeconds с и остановлена" -ForegroundColor Red }
			$directories[$answer.Name] = $answer.Directory
		}
		foreach ($problem in $failed) {
			Write-Host "--- $($problem.OriginInfo.PSComputerName)`n$($problem.Exception.Message)" -ForegroundColor Red
		}
	}
} finally {
	if ($sessions.Count) { Remove-PSSession -Session @($sessions.Values) -ErrorAction SilentlyContinue }
}
