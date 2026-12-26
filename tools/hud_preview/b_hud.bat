@echo off
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /O1 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I ..\..\..\..\vendor\swml\sdk hud_preview.cpp ..\..\..\..\vendor\swml\sdk\gl_ui.cpp ..\..\..\..\vendor\swml\sdk\gl_text.cpp /Fe:hud_preview.exe opengl32.lib gdi32.lib user32.lib || exit /b 1

