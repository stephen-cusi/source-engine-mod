@echo off
setlocal DisableDelayedExpansion
set "STEAM_SIGNIN_SCRIPT=%~dp0tools\steam_signin\steam_signin.py"
set "STEAM_SIGNIN_GAME=%~dp0garrysmod"
if not exist "%STEAM_SIGNIN_GAME%\gameinfo.txt" set "STEAM_SIGNIN_GAME=%~dp0hl2sb"
if defined HL2SB_STEAM_MOD_HL2SB set "STEAM_SIGNIN_GAME=%~dp0hl2sb"
set "STEAM_SIGNIN_PYTHON="
set "STEAM_SIGNIN_PYTHON_ARG="

if not exist "%STEAM_SIGNIN_SCRIPT%" (
    echo Steam sign-in tool is missing from tools\steam_signin.
    goto failed
)
if not exist "%STEAM_SIGNIN_GAME%\gameinfo.txt" (
    echo Put Steam Login.cmd next to the garrysmod or hl2sb directory.
    goto failed
)

if defined LOCALAPPDATA (
    for /d %%D in ("%LOCALAPPDATA%\Programs\Python\Python*") do if exist "%%~fD\python.exe" set "STEAM_SIGNIN_PYTHON=%%~fD\python.exe"
)
if defined STEAM_SIGNIN_PYTHON goto run
where py.exe >nul 2>&1
if not errorlevel 1 (
    set "STEAM_SIGNIN_PYTHON=py.exe"
    set "STEAM_SIGNIN_PYTHON_ARG=-3"
    goto run
)
where python.exe >nul 2>&1
if not errorlevel 1 (
    set "STEAM_SIGNIN_PYTHON=python.exe"
    goto run
)
echo Python 3.9 or later is required. Install it from https://www.python.org/downloads/.
goto failed

:run
"%STEAM_SIGNIN_PYTHON%" %STEAM_SIGNIN_PYTHON_ARG% -I -X utf8 "%STEAM_SIGNIN_SCRIPT%" --game-dir "%STEAM_SIGNIN_GAME%"
set "STEAM_SIGNIN_RESULT=%ERRORLEVEL%"
if not "%STEAM_SIGNIN_RESULT%"=="0" echo Steam sign-in failed or was cancelled. See the message above.
goto finish

:failed
set "STEAM_SIGNIN_RESULT=1"

:finish
if defined HL2SB_STEAM_GAME_PID if "%STEAM_SIGNIN_RESULT%"=="0" exit /b 0
echo(
pause
exit /b %STEAM_SIGNIN_RESULT%
