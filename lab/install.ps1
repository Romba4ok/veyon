# Тихая установка на компьютеры из списка под учётной записью админа. Запускается кнопками плагина.
param(
	[string]$Installer,
	[string]$Arguments = '/S',
	[Parameter(Mandatory = $true)][string]$ComputersFile,
	# lab.dll: копируется в Veyon после успешной установки
	[string]$Plugin,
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
if ($Plugin) { $Plugin = (Get-Item -LiteralPath $Plugin).FullName }
# при запуске вручную — версия Veyon этого ПК: под неё lab.dll здесь и работает
if ($Plugin -and -not $PluginVersion) {
	$local = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
	if (-not $local) { throw 'Не удалось узнать версию Veyon: укажите -PluginVersion' }
	$PluginVersion = (Get-Item (Join-Path (Split-Path ($local -replace '^"([^"]+)".*$', '$1')) 'veyon-server.exe')).VersionInfo.FileVersion
}

$computers = @(Get-Content -LiteralPath $ComputersFile -Encoding UTF8 | ForEach-Object { $_.Trim() } | Where-Object { $_ -and $_ -notlike '#*' })
if (-not $computers) { throw "Впишите имена компьютеров в $ComputersFile" }

$credential = if (Test-Path -LiteralPath $CredentialFile) { Import-Clixml -LiteralPath $CredentialFile }
# после «Отмены» в окне пароля нельзя ничего запоминать: иначе пароль больше не спросят
if ($credential -isnot [pscredential]) {
	$credential = Get-Credential -Message 'Админ на ученических ПК: имя (без «.\») и пароль'
	if (-not $credential) { Write-Host 'Пароль не введён, установка отменена.'; return }
	$credential | Export-Clixml -LiteralPath $CredentialFile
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
		# своя новая папка: пользователь ПК не сможет подменить файл перед запуском от админа
		$dir = Invoke-Command -Session $session { (New-Item -ItemType Directory -Path "$env:ProgramFiles\lab-install-$([guid]::NewGuid())").FullName }
		try {
			Copy-Item -LiteralPath $file.FullName -Destination $dir -ToSession $session
			$code = Invoke-Command -Session $session -ArgumentList "$dir\$($file.Name)", $Arguments {
				param($path, $arguments)
				if ($path -like '*.msi') {
					(Start-Process msiexec.exe -ArgumentList "/i `"$path`" /qn /norestart" -Wait -PassThru).ExitCode
				} else {
					(Start-Process $path -ArgumentList $arguments -Wait -PassThru).ExitCode
				}
			}
			if ($Plugin -and $code -in 0, 3010) {
				Copy-Item -LiteralPath $Plugin -Destination $dir -ToSession $session
				Invoke-Command -Session $session -ArgumentList "$dir\$(Split-Path $Plugin -Leaf)", $PluginVersion {
					param($path, $expected)
					$ErrorActionPreference = 'Stop'
					# Veyon может стоять не в Program Files — папку берём из пути службы
					$service = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
					if (-not $service) { throw 'служба VeyonService не найдена' }
					$veyon = Split-Path ($service -replace '^"([^"]+)".*$', '$1')
					$found = (Get-Item "$veyon\veyon-server.exe").VersionInfo.FileVersion
					if ($found -ne $expected) { throw "на компьютере Veyon $found, а lab.dll собран для $expected — плагин не скопирован" }
					Stop-Service VeyonService -Force
					try { Copy-Item -LiteralPath $path -Destination "$veyon\plugins\" -Force }
					finally { Start-Service VeyonService }
				}
			}
		} finally {
			Invoke-Command -Session $session -ArgumentList $dir { param($d) Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue }
		}
		$status = switch ($code) { 0 { 'OK' } 3010 { 'OK, нужна перезагрузка' } default { "ОШИБКА, код $code" } }
	} catch {
		$status = "ОШИБКА: $($_.Exception.Message)"
	} finally {
		if ($session) { Remove-PSSession $session }
	}
	[pscustomobject]@{ Computer = $computer; Status = $status }
}

$results | Format-Table -AutoSize -Wrap
# код установщика — не про пароль; подсказываем только когда не удалось само подключение или копирование
if ($results.Status -like 'ОШИБКА:*') { Write-Host "Если неверен пароль, удалите $CredentialFile и запустите снова." }
