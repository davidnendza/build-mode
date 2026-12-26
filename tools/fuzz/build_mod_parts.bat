@echo off
rem Builds and runs the mod part reader's test. VCVARS = vcvars64.bat of a Visual Studio 2019+ install.
setlocal
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
if "%VCVARS%"=="" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call "%VCVARS%" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /O1 /Zi /fsanitize=address /W4 %OLDREADER% test_mod_parts.cpp /Fd:test_mod_parts_cl.pdb /Fe:test_mod_parts.exe /link /INCREMENTAL:NO >build_mod_parts.log 2>&1 || (type build_mod_parts.log & exit /b 1)
"%~dp0test_mod_parts.exe" %*
