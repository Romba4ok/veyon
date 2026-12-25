# Собирает самодостаточную папку caspian-host (exe + Qt-библиотеки рядом) для проверки или установки.
# Использование: .\deploy.ps1 [-Toolchain D:\veyon-toolchain] [-Out D:\veyon-toolchain\caspian-host-deploy]
param([string]$Toolchain = 'D:\veyon-toolchain', [string]$Out = 'D:\veyon-toolchain\caspian-host-deploy')
$ErrorActionPreference = 'Continue'  # предупреждения cmake идут в stderr и не должны рвать скрипт; ошибки ловим по коду возврата
$env:PATH = "$Toolchain\qt\6.10.3\mingw_64\bin;$Toolchain\qt\Tools\mingw1310_64\bin;$Toolchain\qt\Tools\Ninja;$env:PATH"
$cmake = "$Toolchain\qt\Tools\CMake_64\bin\cmake.exe"
& $cmake -S $PSScriptRoot -B "$Toolchain\build-host" -G Ninja -DCMAKE_PREFIX_PATH="$Toolchain\qt\6.10.3\mingw_64" -DCMAKE_BUILD_TYPE=Release | Out-Null
if ($LASTEXITCODE) { throw 'настройка cmake не удалась' }
& $cmake --build "$Toolchain\build-host"
if ($LASTEXITCODE) { throw 'сборка не удалась' }
& "$Toolchain\build-host\crypto_test.exe"
if ($LASTEXITCODE) { throw 'проверка протокола не прошла' }
Remove-Item $Out -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $Out | Out-Null
Copy-Item "$Toolchain\build-host\caspian-host.exe" $Out
windeployqt6 --no-translations --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler "$Out\caspian-host.exe" | Out-Null
# TLS и сведения о сети нужны только QtNetwork-клиентам: серверу они не нужны
Remove-Item "$Out\tls", "$Out\networkinformation" -Recurse -Force -ErrorAction SilentlyContinue
"готово: $Out"
