@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /O2 /W3 /EHsc /std:c++17 /D_CRT_SECURE_NO_WARNINGS /utf-8 /Fe:basement-chat.exe server\basement_chat.cpp ^
  /link ws2_32.lib secur32.lib crypt32.lib advapi32.lib winhttp.lib user32.lib
