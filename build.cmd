@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
rem The contour, the control sheet and the measured outline are the family's, copied here at build time
rem rather than edited: a local copy that drifts from popit-shell is family-devkits-do-not-drift.
if exist "..\..\..\popit-shell\ui\controls.css" copy /Y "..\..\..\popit-shell\ui\controls.css" web\controls.css >nul
if exist "..\..\..\popit-shell\ui\contour.js" copy /Y "..\..\..\popit-shell\ui\contour.js" web\contour.js >nul
if exist "..\..\..\popit-shell\contour.json" copy /Y "..\..\..\popit-shell\contour.json" web\contour.json >nul
cl /nologo /O2 /W3 /EHsc /std:c++17 /D_CRT_SECURE_NO_WARNINGS /utf-8 /Fe:basement-chat.exe server\basement_chat.cpp ^
  /link ws2_32.lib secur32.lib crypt32.lib advapi32.lib winhttp.lib user32.lib
rem A page is generated from its pins, never authored. --check refuses a hand-edited file by name and writes
rem one that is missing, so this build goes red if someone types the page again.
set "KIT=..\..\orchestration-devkit\target\release\devkit-example.exe"
if exist "%KIT%" (
  "%KIT%" page --pins web\install.pins.json --out web\install.html --check || exit /b 1
  "%KIT%" page --pins web\index.pins.json --out web\index.html --check || exit /b 1
  rem The door's own verification, run here so the contour admission rule is enforced by the build rather than
  rem by whoever remembers: both refusals, the fixture renderer that produces each one, the ownership check and
  rem every pinned page in the repo. `verify` is the kit's combined entry point and a superset of `selftest`.
  "%KIT%" verify || exit /b 1
  for %%F in (web\*.html) do (
    if /I not "%%~nxF"=="index.html" if /I not "%%~nxF"=="install.html" (
      echo REFUSED page-hand-authored: %%~nxF
      exit /b 1
    )
  )
)
