$ErrorActionPreference = 'Stop'
# Помощник на ПК преподавателя (запускается с правами администратора, один раз на установку):
# открывает папку с установщиком только на чтение под временной учётной записью, ждёт сигнала (файл stop) или
# выхода Master и всё закрывает: общую папку, правило брандмауэра, учётную запись, права на папку.
$stateFile = Join-Path $P.stateDir 'state.json'
$resultFile = Join-Path $P.stateDir 'result.json'
$stopFile = Join-Path $P.stateDir 'stop'

function Close-Everything {
	if (-not (Test-Path $stateFile)) { return }
	$state = Get-Content -Raw -LiteralPath $stateFile | ConvertFrom-Json
	# файл состояния лежит в профиле обычного пользователя: перед удалением проверяются имена, которые создаёт только этот помощник
	if ($state.user -and $state.user -notmatch '^veyonshare[0-9a-f]{4}$') { $state.user = $null }
	if ($state.share -and $state.share -cne 'VeyonCCUInstall$') { $state.share = $null }
	if ($state.rule -and $state.rule -cne 'Veyon CCU: установка по сети (временно)') { $state.rule = $null }
	if ($state.share) { Remove-SmbShare -Name $state.share -Force -ErrorAction SilentlyContinue }
	if ($state.rule) { Remove-NetFirewallRule -DisplayName $state.rule -ErrorAction SilentlyContinue }
	if ($state.acl -and $state.folder -and $state.user) { & icacls.exe $state.folder /remove:g $state.user 2>&1 | Out-Null }
	if ($state.user) { Remove-LocalUser -Name $state.user -ErrorAction SilentlyContinue }
	Remove-Item -LiteralPath $stateFile, $resultFile -Force -ErrorAction SilentlyContinue
}
function Save-State($state) { $state | ConvertTo-Json -Compress | Set-Content -LiteralPath $stateFile -Encoding UTF8 }

if ($P.mode -eq 'cleanup') { Close-Everything; return }

$state = [ordered]@{ share = $null; rule = $null; user = $null; folder = $null; acl = $false }
try {
	Close-Everything	# остатки прошлого раза
	$folder = (Resolve-Path -LiteralPath $P.folder -ErrorAction Stop).ProviderPath.TrimEnd('\')
	if (-not (Test-Path -LiteralPath $folder -PathType Container)) { throw 'папка не найдена' }
	$forbidden = @($env:SystemRoot, $env:ProgramFiles, ${env:ProgramFiles(x86)}, $env:USERPROFILE, $env:ProgramData, "$env:SystemDrive\Users") | Where-Object { $_ } | ForEach-Object { $_.TrimEnd('\') }
	$isRoot = [IO.Path]::GetPathRoot($folder).TrimEnd('\') -eq $folder
	$isSystem = ($forbidden | Where-Object { $folder -ieq $_ }) -or ($folder -ilike "$($env:SystemRoot.TrimEnd('\'))\*")
	if ($isRoot -or $isSystem) { throw 'эту папку открывать нельзя: нужна обычная папка с установщиком, не диск и не системная папка' }

	$user = 'veyonshare' + (-join ((48..57) + (97..102) | Get-Random -Count 4 | ForEach-Object { [char]$_ }))
	$bytes = New-Object byte[] 24
	[Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
	$alphabet = 'ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789'
	$password = -join ($bytes | ForEach-Object { $alphabet[$_ % $alphabet.Length] })
	$secure = ConvertTo-SecureString $password -AsPlainText -Force
	$state.user = $user; Save-State $state
	New-LocalUser -Name $user -Password $secure -PasswordNeverExpires -UserMayNotChangePassword -AccountExpires (Get-Date).AddHours(8) -Description 'временная запись Veyon CCU для установки по сети' | Out-Null

	$state.folder = $folder; $state.acl = $true; Save-State $state
	& icacls.exe $folder /grant "${user}:(OI)(CI)RX" 2>&1 | Out-Null
	if ($LASTEXITCODE -ne 0) { throw 'не удалось выдать временной записи право чтения на папку' }

	$share = 'VeyonCCUInstall$'
	$state.share = $share; Save-State $state
	New-SmbShare -Name $share -Path $folder -ReadAccess $user -CachingMode None -FolderEnumerationMode AccessBased -Description 'временная папка установки Veyon CCU' | Out-Null

	$rule = 'Veyon CCU: установка по сети (временно)'
	$state.rule = $rule; Save-State $state
	New-NetFirewallRule -DisplayName $rule -Direction Inbound -Action Allow -Protocol TCP -LocalPort 445 -RemoteAddress LocalSubnet -Profile Any | Out-Null

	$addresses = @(Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue | Where-Object { $_.IPAddress -notmatch '^(127\.|169\.254\.)' } | ForEach-Object { $_.IPAddress })
	# результат читает только запустивший Master; пароль в файле до первого чтения
	# папка состояния лежит в профиле пользователя Master; файл дополнительно закрывается от остальных
	@{ user = $user; password = $password; share = $share; computer = $env:COMPUTERNAME; addresses = $addresses } | ConvertTo-Json -Compress | Set-Content -LiteralPath $resultFile -Encoding UTF8
	& icacls.exe $resultFile /inheritance:r /grant:r "*$($P.ownerSid):(R,D)" 2>&1 | Out-Null
	$password = $null

	$deadline = (Get-Date).AddHours(6)
	while (-not (Test-Path $stopFile) -and (Get-Date) -lt $deadline) {
		if ($P.parentPid -and -not (Get-Process -Id $P.parentPid -ErrorAction SilentlyContinue)) { break }
		# Windows 10/11 принимает не больше 20 подключений, а закончившие ПК держат сеанс до закрытия папки: в кабинете из
		# 24 ПК последние получали отказ. Когда сеансов много, закрываем простаивающие, у которых открыт только корень папки (идущие установки держат ещё и сам файл:
		# не трогаем)
		try {
			$mine = @(Get-SmbSession -ErrorAction Stop | Where-Object { $_.ClientUserName -like "*\$user" })
			if ($mine.Count -ge 14) {
				foreach ($session in $mine) {
					if ($session.SecondsIdle -ge 4 -and $session.NumOpens -le 1) {
						Close-SmbSession -SessionId $session.SessionId -Force -ErrorAction SilentlyContinue
					}
				}
			}
		} catch {}
		Start-Sleep -Seconds 2
	}
} catch {
	@{ error = "$($_.Exception.Message)" } | ConvertTo-Json -Compress | Set-Content -LiteralPath $resultFile -Encoding UTF8
	Start-Sleep -Seconds 2
} finally {
	Close-Everything
	Remove-Item -LiteralPath $stopFile -Force -ErrorAction SilentlyContinue
}
