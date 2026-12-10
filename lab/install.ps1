# Тихая установка на компьютеры из списка под учётной записью админа. Запускается кнопками плагина.
param(
	[string]$Installer,
	[string]$Arguments = '/S',
	[Parameter(Mandatory = $true)][string]$ComputersFile,
	# lab.dll: копируется в Veyon после успешной установки
	[string]$Plugin,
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

$computers = @(Get-Content -LiteralPath $ComputersFile -Encoding UTF8 | ForEach-Object { $_.Trim() } | Where-Object { $_ -and $_ -notlike '#*' })
if (-not $computers) { throw "Впишите имена компьютеров в $ComputersFile" }

if (-not (Test-Path -LiteralPath $CredentialFile)) {
	Get-Credential -Message 'Админ на ученических ПК (.\имя и пароль)' | Export-Clixml -LiteralPath $CredentialFile
}
$credential = Import-Clixml -LiteralPath $CredentialFile

$results = foreach ($computer in $computers) {
	Write-Host "$computer ..."
	$session = $null
	try {
		$session = New-PSSession -ComputerName $computer -Credential $credential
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
				Invoke-Command -Session $session -ArgumentList "$dir\$(Split-Path $Plugin -Leaf)" {
					param($path)
					$ErrorActionPreference = 'Stop'
					# Veyon может стоять не в Program Files — папку берём из пути службы
					$service = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
					if (-not $service) { throw 'служба VeyonService не найдена' }
					$veyon = Split-Path ($service -replace '^"([^"]+)".*$', '$1')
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
if ($results.Status -like 'ОШИБКА*') { Write-Host "Если неверен пароль, удалите $CredentialFile и запустите снова." }
