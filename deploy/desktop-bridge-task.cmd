@echo off
rem Windows side of the self-healing bridge. Registered twice: at logon, and every minute as a
rem watchdog. The host address is read from the file the family already keeps for it, so it is never
rem copied into a second place.
setlocal
set "DH="
for /f "usebackq delims=" %%H in ("F:\Documents\popit-shell\runlogs\toast\debian-host.txt") do set "DH=%%H"
if "%DH%"=="" exit /b 1
wsl.exe -d Debian -u root -- /bin/sh /root/desktop-bridge-ensure.sh "%DH%"
exit /b %ERRORLEVEL%
