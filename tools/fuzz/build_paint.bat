@echo off
rem Builds and runs the paint test twice: with address sanitizer on some of the parts, then optimized on all of them.
rem VCVARS = vcvars64.bat of a Visual Studio 2019+ install.
rem Reads your own vehicles, saves and workshop items (never writes them): all of data/vehicles and every 10th other
rem file. build_paint.bat 1 = every file, build_paint.bat 1 folder = also the files in that folder.
setlocal
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
if "%VCVARS%"=="" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call "%VCVARS%" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++17 /EHsc /O1 /Zi /fsanitize=address /W4 test_paint.cpp /Fe:test_paint_asan.exe /link /INCREMENTAL:NO >build_paint.log 2>&1 || (type build_paint.log & exit /b 1)
cl /nologo /std:c++17 /EHsc /O2 /W4 test_paint.cpp /Fe:test_paint.exe /link /INCREMENTAL:NO >>build_paint.log 2>&1 || (type build_paint.log & exit /b 1)
"%~dp0test_paint_asan.exe" %* || exit /b 1
"%~dp0test_paint.exe" %*
