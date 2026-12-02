@echo off
setlocal
set "PYTHONUTF8=1"
set "PYTHONIOENCODING=utf-8"
set "VSLANG=1033"
set "WAFLOCK=.lock-waf_woa"
pushd "%~dp0" || exit /b 1
if /i "%~1"=="configure" (
	python waf -T release --build-games=hl2sb %* --woa --out=build-woa --prefix=build-woa/install
) else (
	python waf %*
)
set "WAF_EXIT=%ERRORLEVEL%"
popd
exit /b %WAF_EXIT%
