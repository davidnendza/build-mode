@echo off
rem build_own_files.bat <a new empty folder to work in>
cd /d %~dp0
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
if not exist out mkdir out
python cut_own.py || exit /b 1
cl /nologo /std:c++20 /O1 /EHsc /W4 /Iout /Foout\ /Feout\test_own_files.exe test_own_files.cpp >out\own.log || (type out\own.log & exit /b 1)
out\test_own_files.exe %1
