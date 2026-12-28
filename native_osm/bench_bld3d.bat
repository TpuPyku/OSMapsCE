@echo off
rem The buildings' boxes' speed (bench_bld3d.cpp): obj\bbench\bench_bld3d.exe (ARM: the device or the Device Emulator,
rem with bench_bld3d.bin beside it - writes bench_bld3d.txt) and obj\bbench\bench_bld3dPC.exe (run here).
setlocal
if "%VS8%"=="" set VS8=C:\Program Files (x86)\Microsoft Visual Studio 8
set VC=%VS8%\VC
set SDK=%VS8%\SmartDevices\SDK\PocketPC2003
set PATH=%VS8%\Common7\IDE;%VC%\bin;%PATH%
set CORE=%~dp0..\..\VestaCore
if not exist "%CORE%\vgps.h" set CORE=%~dp0..\core
cd /d "%~dp0"
if not exist obj\bbench\arm mkdir obj\bbench\arm
if not exist obj\bbench\pc mkdir obj\bbench\pc
set SRC=bench_bld3d.cpp bld3d.cpp spans.cpp vtile.cpp translit.cpp stamp.cpp tilt.cpp junction.cpp ring.cpp resume.cpp image.cpp
"%VC%\ce\bin\x86_arm\cl.exe" /nologo /O2 /W3 /GS- /TP /c %SRC% /Foobj\bbench\arm\ ^
  /DUNICODE /D_UNICODE /DUNDER_CE=0x420 /D_WIN32_WCE=0x420 /DWINCE /DARM /D_ARM_ /DARMV4 /DNDEBUG ^
  /I"%SDK%\Include" /I"%VC%\ce\include" /I"%CORE%" >obj\bbench\build.log
if errorlevel 1 type obj\bbench\build.log & exit /b 1
"%VC%\ce\bin\x86_arm\link.exe" /nologo /SUBSYSTEM:WINDOWSCE,4.20 /MACHINE:ARM /OUT:obj\bbench\bench_bld3d.exe ^
  obj\bbench\arm\*.obj /LIBPATH:"%SDK%\Lib\armv4" /LIBPATH:"%VC%\ce\lib\armv4" coredll.lib corelibc.lib ^
  /NODEFAULTLIB:oldnames.lib >>obj\bbench\build.log
if errorlevel 1 type obj\bbench\build.log & exit /b 1
"%VC%\bin\cl.exe" /nologo /O2 /W3 /MT /TP %SRC% /Foobj\bbench\pc\ /Feobj\bbench\bench_bld3dPC.exe ^
  /DUNICODE /D_UNICODE /DWIN32 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I"%CORE%" /I"%VC%\include" ^
  /I"%VC%\PlatformSDK\Include" /link /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib gdi32.lib ^
  >>obj\bbench\build.log
if errorlevel 1 type obj\bbench\build.log & exit /b 1
echo === OK
