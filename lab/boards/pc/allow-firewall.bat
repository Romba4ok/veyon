@echo off
rem Opens the ports ScreenCast needs for ALL network profiles (Domain/Private/Public).
rem Run as Administrator: right click - "Run as administrator".
net session >nul 2>&1
if errorlevel 1 (
  echo Run this file as Administrator ^(right click - Run as administrator^).
  pause
  exit /b 1
)
netsh advfirewall firewall delete rule name="ScreenCast TCP" >nul 2>&1
netsh advfirewall firewall delete rule name="ScreenCast UDP" >nul 2>&1
netsh advfirewall firewall delete rule name="CaspianScreen TCP" >nul 2>&1
netsh advfirewall firewall delete rule name="CaspianScreen UDP" >nul 2>&1
netsh advfirewall firewall delete rule name="CaspianAdmin UDP" >nul 2>&1
netsh advfirewall firewall add rule name="CaspianScreen TCP" dir=in action=allow protocol=TCP localport=8765-8784 profile=any
netsh advfirewall firewall add rule name="CaspianScreen UDP" dir=in action=allow protocol=UDP localport=41234 profile=any
rem CaspianAdmin: boards announce themselves to the admin PC
netsh advfirewall firewall add rule name="CaspianAdmin UDP" dir=in action=allow protocol=UDP localport=41235 profile=any
echo.
echo Done. Ports TCP 8765-8784 and UDP 41234, 41235 are open for incoming connections.
pause
