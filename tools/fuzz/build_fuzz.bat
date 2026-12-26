@echo off
rem Builds and runs the wire-format test with address sanitizer. VCVARS = vcvars64.bat of a Visual Studio 2019+ install.
setlocal
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
if "%VCVARS%"=="" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call "%VCVARS%" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /O1 /Zi /fsanitize=address /W4 fuzz_wire.cpp /Fd:fuzz_wire_cl.pdb /Fe:fuzz_wire.exe /link /INCREMENTAL:NO >build.log 2>&1 || (type build.log & exit /b 1)
"%~dp0fuzz_wire.exe"
