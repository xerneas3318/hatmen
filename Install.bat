@echo off
rem Works from the extracted zip, and also on its own: then it fetches the installer.
if exist "%~dp0install.ps1" (
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
) else (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "[Net.ServicePointManager]::SecurityProtocol = 'Tls12'; irm https://raw.githubusercontent.com/xerneas3318/hatmen/main/install.ps1 | iex"
)
pause
