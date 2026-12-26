@echo off
rem Needs SWML_SDK_DIR (the folder with preserving_thunk.h).
cd /d %~dp0
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist out mkdir out
python -c "s=open('../../src/can_hand.inc',encoding='utf-8').read();a=s.index('uint32_t __fastcall index_detour(');open('out/cut_detour.inc','w').write(s[a:s.index('uintptr_t __fastcall slot_detour(')])" || exit /b 1
ml64 /nologo /c /Foout\thunk_caller.obj thunk_caller.asm >nul || exit /b 1
cl /nologo /std:c++20 /O2 /EHsc /W4 /I"%SWML_SDK_DIR%" /Iout /Foout\ /Feout\test_thunk.exe test_thunk.cpp out\thunk_caller.obj >out\thunk.log || (type out\thunk.log & exit /b 1)
out\test_thunk.exe
