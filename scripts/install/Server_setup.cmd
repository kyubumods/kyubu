@echo off
rem Makes a separate folder for a Cube World dedicated server, with its own mods and settings.
rem Double-click it, or: Server_setup.cmd "D:\My Server"
rem It sits next to Server.exe in your game folder, or in the install folder of the Kyubu download.
set "KI=%~dp0kyubu\install\kyubu_install.ps1"
if exist "%KI%" (
  powershell -NoProfile -ExecutionPolicy Bypass -File "%KI%" -Action server -GameDir "%~dp0." -ServerDir "%~1"
) else (
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0kyubu_install.ps1" -Action server -ServerDir "%~1"
)
pause
