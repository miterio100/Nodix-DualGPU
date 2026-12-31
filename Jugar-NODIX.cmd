@echo off
setlocal
cd /d "%~dp0"
if not exist "native\OptiScaler.ini" exit /b 2
call :profile Play
if /i "%~1"=="diagnostico" call :profile Debug
darner.exe run game_scarlett_master.exe
exit /b %errorlevel%

:profile
for %%P in (NODIX SM LF) do for /f "tokens=2,3 delims=.= " %%K in ('findstr /R /X /C:"%~1\.%%P_[A-Z0-9_]* *= *[0-9AB]* *" "native\OptiScaler.ini"') do set "%%K=%%L"
exit /b 0
