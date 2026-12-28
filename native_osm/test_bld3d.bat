@echo off
rem The buildings' boxes' tests (desktop x86): test_bld3d.exe with bld3d.cpp + tilt.cpp + ring.cpp, run. Exit code: the
rem failed checks. "test_bld3d.bat build": only the program (mutator.py's build). COVER=1: /Od /Zi (quality.bat).
setlocal
if "%VS8%"=="" set VS8=C:\Program Files (x86)\Microsoft Visual Studio 8
set VC=%VS8%\VC
set PATH=%VS8%\Common7\IDE;%VC%\bin;%PATH%
set CORE=%~dp0..\..\VestaCore
if not exist "%CORE%\vgps.h" set CORE=%~dp0..\core
cd /d "%~dp0"
if not exist obj\btest mkdir obj\btest
set OPT=/O2
if "%COVER%"=="1" set OPT=/Od /Zi
rem mutator.py: only the file it changed compiled again (as test_vtile.bat)
if "%1"=="build" if not "%MUTATOR_FILE%"=="" for %%f in ("%MUTATOR_FILE%") do if /i "%%~xf"==".cpp" if exist obj\btest\%%~nf.obj if exist obj\btest\test_bld3d.exe goto :one
"%VC%\bin\cl.exe" /nologo %OPT% /W3 /MT /TP test_bld3d.cpp bld3d.cpp spans.cpp tilt.cpp ring.cpp /Foobj\btest\ /Fdobj\btest\ ^
  /Feobj\btest\test_bld3d.exe /DUNICODE /D_UNICODE /DWIN32 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS ^
  /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include" /link /DEBUG /LIBPATH:"%VC%\lib" ^
  /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib gdi32.lib >obj\btest\build.log
if errorlevel 1 type obj\btest\build.log & exit /b 1
if "%1"=="build" exit /b 0
obj\btest\test_bld3d.exe
exit /b %errorlevel%

:one
"%VC%\bin\cl.exe" /nologo %OPT% /W3 /MT /TP /c "%MUTATOR_FILE%" /Foobj\btest\ /Fdobj\btest\ /DUNICODE /D_UNICODE /DWIN32 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include" >obj\btest\build.log || (type obj\btest\build.log & exit /b 1)
"%VC%\bin\link.exe" /nologo /DEBUG /OUT:obj\btest\test_bld3d.exe obj\btest\*.obj /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib gdi32.lib >>obj\btest\build.log || (type obj\btest\build.log & exit /b 1)
exit /b 0
