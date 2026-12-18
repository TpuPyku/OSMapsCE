@echo off
rem Builds OSMapsCE.exe (Windows CE, ARMv4) and OSMapsPC.exe (desktop x86, for testing)
rem with Visual Studio 2005 (Smart Device support + Pocket PC 2003 SDK).
rem BearSSL libraries must be built first: build_bearssl.bat
setlocal

if "%VS8%"=="" set VS8=C:\Program Files (x86)\Microsoft Visual Studio 8
set VC=%VS8%\VC
set SDK=%VS8%\SmartDevices\SDK\PocketPC2003
set PATH=%VS8%\Common7\IDE;%VC%\bin;%PATH%
set SRC=main.cpp net.cpp cache.cpp image.cpp stamp.cpp util.cpp readfile.cpp route.cpp geocode.cpp translit.cpp resume.cpp voice.cpp say.cpp segpick.cpp lanes.cpp lang.cpp vtile.cpp bld3d.cpp spans.cpp tilt.cpp junction.cpp ring.cpp fling.cpp zoomanim.cpp trafshade.cpp layers.cpp track.cpp offline.cpp offsearch.cpp offdata.cpp vpack.cpp offmaps.cpp aspect.cpp
set OUT=..\OSMapsCE
set BR=%~dp0..\third_party\bearssl-0.6
set COMPAT=%~dp0..\third_party\compat
rem VestaCore (shared with VestaHome): a working copy of the VestaCore repo next to this repo if there is one
rem (development: its latest code), otherwise the submodule core\ (a clone from GitHub)
set CORE=%~dp0..\..\VestaCore
if not exist "%CORE%\vgps.cpp" set CORE=%~dp0..\core
if not exist "%CORE%\vgps.cpp" goto nocore
echo === VestaCore: %CORE%
set SRC=%SRC% "%CORE%\vgps.cpp" "%CORE%\vlogdir.cpp" "%CORE%\vlogfile.cpp" "%CORE%\vnight.cpp" "%CORE%\vkeys.cpp" "%CORE%\vfavs.cpp" "%CORE%\vhttp.cpp" "%CORE%\vhap.cpp" "%CORE%\vnav.cpp" "%CORE%\vroute.cpp" "%CORE%\vfont.cpp" "%CORE%\vjson.cpp" "%CORE%\vtouch.cpp" "%CORE%\vtheme.cpp" "%CORE%\vkbd.cpp"

cd /d "%~dp0"
if not exist obj\bearssl_arm.lib goto nobearssl
if not exist obj\arm mkdir obj\arm
if not exist obj\pc  mkdir obj\pc
if not exist "%OUT%" mkdir "%OUT%"

echo === icon (app.rc, same .res for both builds)
rc /fo obj\app.res app.rc
if errorlevel 1 goto fail

echo === ARM (Windows CE)
"%VC%\ce\bin\x86_arm\cl.exe" /nologo /O2 /W3 /GS- /TP /c %SRC% /Foobj\arm\ ^
  /DUNICODE /D_UNICODE /DUNDER_CE=0x420 /D_WIN32_WCE=0x420 /DWINCE /DARM /D_ARM_ /DARMV4 /DNDEBUG ^
  /I"%BR%\inc" /I"%COMPAT%" /I"%CORE%" /I"%SDK%\Include" /I"%VC%\ce\include"
if errorlevel 1 goto fail
"%VC%\ce\bin\x86_arm\link.exe" /nologo /SUBSYSTEM:WINDOWSCE,4.20 /MACHINE:ARM /OUT:"%OUT%\OSMapsCE.exe" ^
  obj\arm\*.obj obj\app.res obj\bearssl_arm.lib /LIBPATH:"%SDK%\Lib\armv4" /LIBPATH:"%VC%\ce\lib\armv4" ^
  coredll.lib corelibc.lib ws2.lib /NODEFAULTLIB:oldnames.lib /NODEFAULTLIB:advapi32.lib
if errorlevel 1 goto fail

echo === x86 (desktop test build)
"%VC%\bin\cl.exe" /nologo /O2 /W3 /MT /TP /c %SRC% /Foobj\pc\ ^
  /DUNICODE /D_UNICODE /DWIN32 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS ^
  /I"%BR%\inc" /I"%COMPAT%" /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include"
if errorlevel 1 goto fail
"%VC%\bin\link.exe" /nologo /SUBSYSTEM:WINDOWS /OUT:"%OUT%\OSMapsPC.exe" obj\pc\*.obj obj\app.res obj\bearssl_pc.lib ^
  /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" user32.lib gdi32.lib kernel32.lib ws2_32.lib advapi32.lib winmm.lib
if errorlevel 1 goto fail

echo === OK
exit /b 0
:nocore
echo === VestaCore not found: git submodule update --init (core\) or the sibling repo ..\..\VestaCore
exit /b 1
:nobearssl
echo === run build_bearssl.bat first
exit /b 1
:fail
echo === BUILD FAILED
exit /b 1
