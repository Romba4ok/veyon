# Собирает lab\dist\veyon-lab-<версия>-setup.exe из официального установщика Veyon и наших модулей.
#   .\build.ps1 -Official <veyon-4.11.6.0-win64-setup.exe> [-TeacherAddress 192.168.0.14]
# В установщик попадают адрес ПК преподавателя (только с него пустит WinRM) и открытые ключи Veyon этого ПК.
# Перед этим собрать lab\plugin (build) и lab\master (build-master), см. lab\README.md.
param(
	[Parameter(Mandatory = $true)][string]$Official,
	[string]$Toolchain = 'D:\veyon-toolchain',
	# по умолчанию — адрес этого ПК
	[string[]]$TeacherAddress
)
$ErrorActionPreference = 'Stop'
$version = '4.11.6'
$here = $PSScriptRoot
$dist = Join-Path (Split-Path $here) 'dist'
$work = Join-Path $Toolchain 'build-setup'
$gcc = Join-Path $Toolchain 'qt\Tools\mingw1310_64\bin'
$env:PATH = "$gcc;$env:PATH"
if (-not $TeacherAddress) {
	$route = Get-NetRoute -DestinationPrefix '0.0.0.0/0' | Sort-Object RouteMetric | Select-Object -First 1
	$TeacherAddress = (Get-NetIPAddress -InterfaceIndex $route.InterfaceIndex -AddressFamily IPv4).IPAddress
}
foreach ($address in $TeacherAddress) { $null = [ipaddress]$address }

# свежие сборки -> dist
$masterPlugins = 'remoteaccess', 'desktopservices', 'textmessage', 'filetransfer', 'powercontrol', 'usersessioncontrol'
New-Item -ItemType Directory -Force $dist | Out-Null
foreach ($name in 'lab', 'remotesettings') { Copy-Item "$Toolchain\build\$name.dll" $dist -Force }
foreach ($name in $masterPlugins) { Copy-Item "$Toolchain\build-master\$name.dll" $dist -Force }
Copy-Item "$Toolchain\build-master\veyon-master.exe" $dist -Force

if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
$payload = New-Item -ItemType Directory -Force "$work\payload"
New-Item -ItemType Directory -Force "$payload\student", "$payload\master\plugins" | Out-Null
Copy-Item -LiteralPath $Official -Destination "$payload\veyon-$version-setup.exe"
Copy-Item -LiteralPath "$here\setup.ps1" -Destination $payload
Set-Content -LiteralPath "$payload\version.txt" -Value $version -Encoding ascii
Set-Content -LiteralPath "$payload\teacher.txt" -Value $TeacherAddress -Encoding ascii
Write-Host "WinRM на ученических ПК пустит только: $($TeacherAddress -join ', ')"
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
foreach ($name in 'lab', 'remotesettings') { Copy-Item "$dist\$name.dll" "$payload\student\" }
foreach ($name in $masterPlugins) { Copy-Item "$dist\$name.dll" "$payload\master\plugins\" }
Copy-Item "$dist\veyon-master.exe" "$payload\master\"
if (Test-Path "$dist\ffmpeg.exe") { Copy-Item "$dist\ffmpeg.exe" "$payload\master\" }
else { Write-Warning 'нет dist\ffmpeg.exe: на новых ПК преподавателя не будет записи экранов' }

# windres и g++ не читают пути с кириллицей — сборка идёт в папке инструментов
Copy-Item "$here\setup.cpp", "$here\setup.manifest" $work
Set-Content -LiteralPath "$work\setup.rc" -Value '1 24 "setup.manifest"' -Encoding ascii
Push-Location $work
try {
	& "$env:SystemRoot\System32\tar.exe" -a -cf payload.zip -C payload *
	if ($LASTEXITCODE) { throw 'zip не собран' }
	& "$gcc\windres.exe" setup.rc -o setup.res.o
	if ($LASTEXITCODE) { throw 'windres не отработал' }
	& "$gcc\g++.exe" -std=c++17 -O2 -municode -mwindows -static setup.cpp setup.res.o -o stub.exe -lshell32
	if ($LASTEXITCODE) { throw 'setup.cpp не собран' }
	$output = Join-Path $dist "veyon-lab-$version-setup.exe"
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
