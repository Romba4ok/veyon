# Ставит сборку из lab\dist на ПК преподавателя с резервной копией. Запускать от администратора.
#   .\install-teacher.ps1                     установить
#   .\install-teacher.ps1 -Restore <папка>    вернуть файлы из резервной копии
#   .\install-teacher.ps1 -WhatIf             только показать, что будет сделано
[CmdletBinding(SupportsShouldProcess)]
param([string]$Restore)
$ErrorActionPreference = 'Stop'

$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)	# имя группы на русской Windows другое
if (-not $admin -and -not $WhatIfPreference) { throw 'Нужен PowerShell «от имени администратора».' }

$service = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
if (-not $service) { throw 'Служба VeyonService не найдена.' }
$veyon = Split-Path ($service -replace '^"([^"]+)".*$', '$1')
$version = (Get-Item (Join-Path $veyon 'veyon-server.exe')).VersionInfo.FileVersion
if (-not $Restore -and $version -ne '4.11.6') { throw "Сборка рассчитана на Veyon 4.11.6, а установлен $version." }
$dist = Join-Path (Split-Path $PSScriptRoot) 'dist'

if (Get-Process veyon-master -ErrorAction SilentlyContinue) { throw 'Сначала закройте Veyon Master.' }

# путь внутри папки Veyon -> файл сборки
$files = [ordered]@{ 'veyon-master.exe' = 'veyon-master.exe'; 'ffmpeg.exe' = 'ffmpeg.exe' }
foreach ($name in 'lab', 'remoteaccess', 'desktopservices', 'textmessage', 'filetransfer', 'powercontrol', 'usersessioncontrol') {
	$files["plugins\$name.dll"] = "$name.dll"
}

if ($Restore) {
	$source = (Get-Item -LiteralPath $Restore).FullName
} else {
	foreach ($file in $files.Values) {
		if (-not (Test-Path -LiteralPath (Join-Path $dist $file))) { throw "Нет файла сборки: $file" }
	}
	$backup = Join-Path $env:ProgramData ('Veyon-lab-backup\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
}

if (-not $PSCmdlet.ShouldProcess($veyon, $(if ($Restore) { "вернуть файлы из $source" } else { "установить сборку, копия в $backup" }))) { return }

Stop-Service VeyonService -Force
try {
	if ($Restore) {
		foreach ($relative in $files.Keys) {
			$saved = Join-Path $source $relative
			$target = Join-Path $veyon $relative
			if (Test-Path -LiteralPath $saved) { Copy-Item -LiteralPath $saved -Destination $target -Force }
			elseif (Test-Path -LiteralPath "$saved.absent") { Remove-Item -LiteralPath $target -ErrorAction SilentlyContinue }
		}
	} else {
		New-Item -ItemType Directory -Force "$backup\plugins" | Out-Null
		foreach ($relative in $files.Keys) {
			$target = Join-Path $veyon $relative
			if (Test-Path -LiteralPath $target) { Copy-Item -LiteralPath $target -Destination (Join-Path $backup $relative) }
			# отметка «файла не было», чтобы при возврате убрать добавленный
			else { New-Item -ItemType File (Join-Path $backup "$relative.absent") | Out-Null }
		}
		foreach ($relative in $files.Keys) {
			Copy-Item -LiteralPath (Join-Path $dist $files[$relative]) -Destination (Join-Path $veyon $relative) -Force
		}
		$wrong = $files.Keys | Where-Object {
			(Get-FileHash (Join-Path $veyon $_)).Hash -ne (Get-FileHash (Join-Path $dist $files[$_])).Hash
		}
		if ($wrong) { throw "Не совпали контрольные суммы: $($wrong -join ', ')" }
		Write-Host "Готово. Резервная копия: $backup"
	}
} finally {
	Start-Service VeyonService
}
Write-Host "VeyonService: $((Get-Service VeyonService).Status)"
