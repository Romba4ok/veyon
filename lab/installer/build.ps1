# Собирает lab\dist\veyon-lab-<версия>-setup.exe из официального установщика Veyon и наших модулей.
#   .\build.ps1 -Official <veyon-4.11.6.0-win64-setup.exe> [-CppHost]
# -CppHost: версия только для показа — caspian-host.exe (C++, lab\boards\host\deploy.ps1) без CaspianScreen.exe, в Master
# вместо раздела устройств страница «Трансляция»; результат —
# отдельный файл ...-setup-cpp.exe. Обычный установщик на том же ПК возвращает прежнюю программу.
# В установщик попадают открытые ключи Veyon этого ПК.
# Перед этим собрать lab\plugin (build) и lab\master (build-master), см. lab\README.md.
param(
	[Parameter(Mandatory = $true)][string]$Official,
	[string]$Toolchain = 'D:\veyon-toolchain',
	[switch]$CppHost
)
$ErrorActionPreference = 'Stop'
$version = '4.11.6'
$here = $PSScriptRoot
$dist = Join-Path (Split-Path $here) 'dist'
$work = Join-Path $Toolchain 'build-setup'
$gcc = Join-Path $Toolchain 'qt\Tools\mingw1310_64\bin'
$env:PATH = "$gcc;$env:PATH"

# свежие сборки -> dist
$masterPlugins = 'remoteaccess', 'desktopservices', 'textmessage', 'filetransfer', 'powercontrol', 'usersessioncontrol', 'screenlock', 'demo'
New-Item -ItemType Directory -Force $dist | Out-Null
foreach ($name in 'lab', 'remotesettings', 'filebrowser') { Copy-Item "$Toolchain\build\$name.dll" $dist -Force }
foreach ($name in $masterPlugins) { Copy-Item "$Toolchain\build-master\$name.dll" $dist -Force }
Copy-Item "$Toolchain\build-master\veyon-master.exe" $dist -Force

if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
$payload = New-Item -ItemType Directory -Force "$work\payload"
New-Item -ItemType Directory -Force "$payload\student", "$payload\master\plugins" | Out-Null
Copy-Item -LiteralPath $Official -Destination "$payload\veyon-$version-setup.exe"
Copy-Item -LiteralPath "$here\setup.ps1" -Destination $payload
Set-Content -LiteralPath "$payload\version.txt" -Value $version -Encoding ascii
$service = (Get-CimInstance Win32_Service -Filter "Name='VeyonService'").PathName
$cli = if ($service) { Join-Path (Split-Path ($service -replace '^"([^"]+)".*$', '$1')) 'veyon-cli.exe' }
$keys = @(if ($cli) { @(& $cli authkeys list) -match '/public' })
if ($keys) {
	New-Item -ItemType Directory -Force "$payload\keys" | Out-Null
	foreach ($key in $keys) {
		$name = $key.Trim() -replace '/public$'
		& $cli authkeys export "$name/public" "$payload\keys\$name.pem" | Out-Null
		if ($LASTEXITCODE) { throw "открытый ключ $name не выгружен" }
	}
} else { Write-Warning 'на этом ПК нет открытого ключа Veyon: новые ПК придётся настроить вручную' }
foreach ($name in 'lab', 'remotesettings', 'filebrowser') { Copy-Item "$dist\$name.dll" "$payload\student\" }
foreach ($name in $masterPlugins) { Copy-Item "$dist\$name.dll" "$payload\master\plugins\" }
Copy-Item "$dist\veyon-master.exe" "$payload\master\"
if (Test-Path "$dist\ffmpeg.exe") { Copy-Item "$dist\ffmpeg.exe" "$payload\master\" }
else { Write-Warning 'нет dist\ffmpeg.exe: на новых ПК преподавателя не будет записи экранов' }
# CaspianScreen.exe (демонстрация на доски): Master берёт из неё код и имя ПК в окне «Android-устройства → Добавить»
if ($CppHost) { }	# вместо неё caspian-host.exe (ниже)
elseif (Test-Path "$dist\CaspianScreen.exe") { Copy-Item "$dist\CaspianScreen.exe" "$payload\master\" }
else { Write-Warning 'нет dist\CaspianScreen.exe: окно «Добавить» в Android-устройствах попросит выбрать программу вручную' }

# сервер трансляции на C++: один exe, Qt берёт из папки Veyon
if ($CppHost) {
	$native = "$Toolchain\build-host\caspian-host.exe"
	if (-not (Test-Path -LiteralPath $native)) { throw "нет $native — сначала lab\boards\host\deploy.ps1" }
	Copy-Item -LiteralPath $native -Destination "$payload\master\"
	# APK для досок: caspian-host раздаёт их по «Обновить приложение» в Master (версия - из pubspec.yaml)
	$cast = Join-Path (Split-Path $here) 'boards\release\cast'
	foreach ($apk in 'CaspianScreen.apk', 'CaspianScreen-arm64.apk') {
		if (-not (Test-Path -LiteralPath "$cast\$apk")) { throw "нет $cast\$apk — сначала собрать APK (lab\boards\CLAUDE.md)" }
		Copy-Item -LiteralPath "$cast\$apk" -Destination "$payload\master\"
	}
	$ver = (Select-String -LiteralPath (Join-Path (Split-Path $here) 'boards\app\pubspec.yaml') -Pattern '^version:\s*(\S+)').Matches[0].Groups[1].Value
	[IO.File]::WriteAllText("$payload\master\CaspianScreen.version", $ver)
}

# мастер установки для ПК без Veyon: картинки в цветах Master рисуются здесь же
$iscc = Join-Path $Toolchain 'inno\ISCC.exe'
if (-not (Test-Path -LiteralPath $iscc)) { throw "нет $iscc — поставьте Inno Setup в $Toolchain\inno" }
Add-Type -AssemblyName System.Drawing
$brand = Join-Path (Split-Path $here) 'brand'
function New-Banner([string]$path, [int]$width, [int]$height, [switch]$Small) {
	$bitmap = New-Object Drawing.Bitmap $width, $height, ([Drawing.Imaging.PixelFormat]::Format24bppRgb)
	$g = [Drawing.Graphics]::FromImage($bitmap)
	$g.SmoothingMode = 'AntiAlias'
	$g.InterpolationMode = 'HighQualityBicubic'
	$g.TextRenderingHint = 'AntiAliasGridFit'
	$g.Clear($(if ($Small) { [Drawing.Color]::White } else { [Drawing.Color]::FromArgb(201, 75, 0) }))	# MapTheme::ActionFill
	$logo = [Drawing.Image]::FromFile("$brand\logo.png")
	if ($Small) {
		$g.DrawImage($logo, 0, 0, $width, $height)
	} else {
		$unit = $width / 164.0
		$g.DrawImage($logo, [single](18 * $unit), [single](26 * $unit), [single](128 * $unit), [single](128 * $unit))
		$title = New-Object Drawing.Font 'Segoe UI', (26 * $unit), ([Drawing.FontStyle]::Bold), ([Drawing.GraphicsUnit]::Pixel)
		$note = New-Object Drawing.Font 'Segoe UI', (13 * $unit), ([Drawing.FontStyle]::Regular), ([Drawing.GraphicsUnit]::Pixel)
		$g.DrawString('Veyon', $title, [Drawing.Brushes]::White, [single](20 * $unit), [single](170 * $unit))
		$g.DrawString("Колледж`nКаспийского`nуниверситета", $note, [Drawing.Brushes]::White, [single](22 * $unit), [single](210 * $unit))
	}
	$logo.Dispose()
	$g.Dispose()
	$bitmap.Save($path, [Drawing.Imaging.ImageFormat]::Bmp)
	$bitmap.Dispose()
}
Copy-Item -LiteralPath "$brand\logo.ico" -Destination $work
Copy-Item -LiteralPath "$brand\logo.ico" -Destination $payload
New-Banner "$work\wizard-164.bmp" 164 314
New-Banner "$work\wizard-328.bmp" 328 628
New-Banner "$work\small-55.bmp" 55 55 -Small
New-Banner "$work\small-110.bmp" 110 110 -Small
Copy-Item -LiteralPath "$here\wizard.iss" -Destination $work
& $iscc /Q "/DVersion=$version" "/O$payload" "$work\wizard.iss"
if ($LASTEXITCODE) { throw 'wizard.iss не собран' }

# windres и g++ не читают пути с кириллицей — сборка идёт в папке инструментов
Copy-Item "$here\setup.cpp", "$here\setup.manifest" $work
Set-Content -LiteralPath "$work\setup.rc" -Value '1 24 "setup.manifest"', '1 ICON "logo.ico"' -Encoding ascii
Push-Location $work
try {
	& "$env:SystemRoot\System32\tar.exe" -a -cf payload.zip -C payload *
	if ($LASTEXITCODE) { throw 'zip не собран' }
	& "$gcc\windres.exe" setup.rc -o setup.res.o
	if ($LASTEXITCODE) { throw 'windres не отработал' }
	& "$gcc\g++.exe" -std=c++17 -O2 -municode -mwindows -static setup.cpp setup.res.o -o stub.exe -lshell32 -ladvapi32
	if ($LASTEXITCODE) { throw 'setup.cpp не собран' }
	$output = Join-Path $dist "veyon-lab-$version-setup$(if ($CppHost) { '-cpp' }).exe"
	$out = [IO.File]::Create($output)
	try {
		foreach ($part in 'stub.exe', 'payload.zip') {
			$in = [IO.File]::OpenRead("$work\$part")
			try { $in.CopyTo($out) } finally { $in.Dispose() }
		}
		$length = [BitConverter]::GetBytes([long](Get-Item "$work\payload.zip").Length)
		$out.Write($length, 0, 8)
	} finally { $out.Dispose() }
	Get-Item -LiteralPath $output | Format-List Name, Length, LastWriteTime
} finally { Pop-Location }
