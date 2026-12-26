@echo off
rem Builds and runs the face picking test with address sanitizer. VCVARS = vcvars64.bat of a Visual Studio 2019+ install.
setlocal
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
if "%VCVARS%"=="" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call "%VCVARS%" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++17 /EHsc /O1 /Zi /fsanitize=address /W4 test_faces.cpp /Fd:test_faces_cl.pdb /Fe:test_faces.exe /link /INCREMENTAL:NO >build_faces.log 2>&1 || (type build_faces.log & exit /b 1)
"%~dp0test_faces.exe"
