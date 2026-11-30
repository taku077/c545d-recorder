@echo off
setlocal DisableDelayedExpansion
set "OBSERVER=%~dp0diagnostics\C545D-WeeklyObserver.ps1"
if not exist "%OBSERVER%" exit /b 2
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "%OBSERVER%" -StopObserver
if errorlevel 1 (
  echo Observer stop was not confirmed. Do not replace running files.
  exit /b 1
)
echo Observer stopped. The recorder was not stopped.
endlocal
exit /b 0
