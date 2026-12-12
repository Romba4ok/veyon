# Командная строка на выбранных компьютерах: команда вводится здесь, выполняется на всех сразу.
# Идёт по WinRM под учётной записью админа (без его пароля не подключиться); запускается из «Настроек».
param(
	[Parameter(Mandatory = $true)][string]$ComputersFile,
	# admin — от имени админа; user — от имени того, кто сейчас вошёл на компьютере
	[ValidateSet('admin', 'user')][string]$As = 'admin',
	# пароль зашифрован DPAPI: прочитать может только тот же пользователь на этом же ПК
	[string]$CredentialFile = "$env:APPDATA\lab-admin.xml",
	[int]$TimeoutSeconds = 300,
	# окно программы: команда (base64) появляется в CommandFile, ответы уходят строками «@base64(json)»
	[string]$CommandFile,
	# закрылась программа — незачем ждать команды
	[int]$ParentId
)
$ErrorActionPreference = 'Stop'
$Gui = [bool]$CommandFile
if ($Gui) { [Console]::OutputEncoding = New-Object Text.UTF8Encoding $false }

function Send-Window([hashtable]$message) {
	[Console]::Out.WriteLine('@' + [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes(($message | ConvertTo-Json -Compress))))
	[Console]::Out.Flush()
}

# один ответ компьютера — в окно программы или в консоль
function Show-Answer([string]$computer, [string]$text, [bool]$failed) {
	if ($Gui) { Send-Window @{ pc = $computer; text = $text; error = $failed }; return }
	if ($computer -ne '*') { Write-Host "--- $computer" -ForegroundColor $(if ($failed) { 'Red' } else { 'Yellow' }) }
	if ($text) { if ($failed) { Write-Host $text -ForegroundColor Red } else { Write-Host $text } }
}
trap { Show-Answer '*' $_.Exception.Message $true; break }

$computers = @(Get-Content -LiteralPath $ComputersFile -Encoding UTF8 | ForEach-Object { $_.Trim() } | Where-Object { $_ -and $_ -notlike '#*' })
if (-not $computers) { throw "Впишите имена компьютеров в $ComputersFile" }

$credential = if (Test-Path -LiteralPath $CredentialFile) { Import-Clixml -LiteralPath $CredentialFile }
if ($credential -isnot [pscredential]) {
	$credential = Get-Credential -Message 'Пароль не сохранён в «Настройках» Veyon. Админ на ученических ПК: имя (без «.\») и пароль'
	if (-not $credential) { Write-Host 'Пароль не введён.'; return }
	$credential | Export-Clixml -LiteralPath $CredentialFile
}

. "$PSScriptRoot\lab-trust.ps1"
Add-Trusted $computers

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
if (-not $Gui) { $Host.UI.RawUI.WindowTitle = "Командная строка — $who — компьютеров: $($computers.Count)" }
Show-Answer '*' "Компьютеры: $($computers -join ', ')" $false
Show-Answer '*' 'Это обычные команды cmd. Команды, которые ждут ответа, ответа не получат.' $false

$sessions = @{}   # имя из списка → сеанс
$directories = @{}
$status = "Готово к команде · компьютеров: $($computers.Count)"
try {
	while ($true) {
		if ($Gui) {
			Send-Window @{ ready = $status }
			while (-not (Test-Path -LiteralPath $CommandFile) -and (-not $ParentId -or (Get-Process -Id $ParentId -ErrorAction SilentlyContinue))) {
				Start-Sleep -Milliseconds 300
			}
			if (-not (Test-Path -LiteralPath $CommandFile)) { break }
			$line = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String((Get-Content -LiteralPath $CommandFile -Raw).Trim()))
			# в команде может оказаться пароль — на диске она не остаётся
			Remove-Item -LiteralPath $CommandFile -Force
		} else {
			Write-Host ''
			$line = Read-Host $(if ($As -eq 'admin') { 'админ' } else { 'пользователь' })
		}
		if (-not $line) { continue }
		if ($line.Trim() -in 'exit', 'выход') { break }

		foreach ($computer in $computers) {
			if ($sessions[$computer] -and $sessions[$computer].State -eq 'Opened') { continue }
			try { $sessions[$computer] = New-AdminSession $computer $credential }
			catch { $sessions.Remove($computer); Show-Answer $computer $_.Exception.Message $true }
		}
		if (-not $sessions.Count) { continue }

		# на всех одновременно: тридцать компьютеров не должны ждать друг друга
		$failed = $null
		$answers = @(Invoke-Command -Session @($sessions.Values) -ScriptBlock $remote -ArgumentList $line, $As, $directories, $TimeoutSeconds `
			-ErrorAction SilentlyContinue -ErrorVariable failed)
		foreach ($answer in $answers | Sort-Object Name) {
			Show-Answer $answer.Name "$($answer.Text)".TrimEnd() $false
			if ($answer.Late) { Show-Answer '*' "не уложилась в $TimeoutSeconds с и остановлена" $true }
			$directories[$answer.Name] = $answer.Directory
		}
		foreach ($problem in $failed) {
			Show-Answer "$($problem.OriginInfo.PSComputerName)" $problem.Exception.Message $true
		}
	}
} finally {
	if ($sessions.Count) { Remove-PSSession -Session @($sessions.Values) -ErrorAction SilentlyContinue }
}
