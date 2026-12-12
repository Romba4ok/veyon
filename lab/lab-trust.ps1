# Общее для install.ps1 и console.ps1: как подключиться по WinRM к ПК без домена.

function Get-Trusted {
	# из реестра: читается без прав администратора и без запущенной службы WinRM
	$value = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\WSMAN\Client' -ErrorAction SilentlyContinue).trusted_hosts
	@("$value" -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
}

# в сети без домена имя находится не всегда с первого раза, поэтому несколько попыток
function Get-Address([string]$name) {
	foreach ($attempt in 1..3) {
		try {
			$found = [Net.Dns]::GetHostAddresses($name) | Where-Object AddressFamily -eq 'InterNetwork' | Select-Object -First 1
			if ($found) { return "$found" }
		} catch {}
		if ($attempt -lt 3) { Start-Sleep 2 }
	}
}

# по имени Windows сначала пробует IPv6-адрес fe80:: и ждёт его около минуты на каждом ПК.
# Берём IPv4, если он тоже разрешён; иначе подключаемся по имени
function Get-Target([string]$name) {
	$ip = Get-Address $name
	if ($ip -and @(Get-Trusted | Where-Object { $ip -like $_ })) { return $ip }
	$name
}

# без домена WinRM не подключится к ПК, которого нет в списке доверенных этого компьютера
function Add-Trusted([string[]]$Computers) {
	$trusted = Get-Trusted
	$missing = @(foreach ($computer in $Computers) {
		foreach ($item in $computer, (Get-Address $computer)) {
			# имя попадает в команду с правами администратора, поэтому только буквы, цифры, точка и дефис
			if ($item -and $item -match '^[\w.-]+$' -and -not @($trusted | Where-Object { $item -like $_ })) { $item }
		}
	}) | Select-Object -Unique
	if (-not $missing) { return }
	Write-Host 'Эти компьютеры нужно один раз разрешить на вашем ПК — Windows спросит права администратора.'
	$command = "Start-Service WinRM; " +
		"`$old = (Get-Item WSMan:\localhost\Client\TrustedHosts).Value -split ','; " +
		"`$all = @(`$old) + @('$(@($missing) -join "','")') | Where-Object { `$_ } | Select-Object -Unique; " +
		"Set-Item WSMan:\localhost\Client\TrustedHosts -Value (`$all -join ',') -Force"
	$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
	try { Start-Process powershell.exe -ArgumentList '-NoProfile', '-EncodedCommand', $encoded -Verb RunAs -WindowStyle Hidden -Wait }
	catch { Write-Host "Не разрешены: $($_.Exception.Message)" }
}

# имя админа на разных ПК разное (admin, user, номер кабинета), пароль один.
# Следующее имя пробуем только после отказа во входе, а не после сбоя связи
function New-AdminSession([string]$Computer, [pscredential]$Credential) {
	$target = Get-Target $Computer
	$names = @($Credential.UserName, 'admin', 'user', ($Computer -replace '-.*$')) | Select-Object -Unique
	$first = $null
	foreach ($name in $names) {
		try {
			return New-PSSession -ComputerName $target -Credential (New-Object pscredential $name, $Credential.Password) -ErrorAction Stop
		} catch {
			if (-not $first) { $first = $_ }
			if ($_.FullyQualifiedErrorId -notmatch 'AccessDenied|LogonFailure') { throw }
		}
	}
	throw $first
}
