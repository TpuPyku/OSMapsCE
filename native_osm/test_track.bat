@echo off
rem Builds and runs test_track.exe (the trip's track: track.cpp; VS2005 x86) in obj\. Exit code: the failed checks.
rem "build": only the program (the mutator runs it).
setlocal
if "%VS8%"=="" set VS8=C:\Program Files (x86)\Microsoft Visual Studio 8
set VC=%VS8%\VC
set PATH=%VS8%\Common7\IDE;%VC%\bin;%PATH%
set CORE=%~dp0..\..\VestaCore
if not exist "%CORE%\vgps.h" set CORE=%~dp0..\core
cd /d "%~dp0"
if not exist obj\track mkdir obj\track
set OPT=/O2
if "%COVER%"=="1" set OPT=/Od /Zi
rem mutator.py: only the file it changed (MUTATOR_FILE) compiled again, linked with the other .obj (a whole build
rem per mutant was 90 % of the run, 2026-11-29); no .obj of it (a header, a file included) - the whole build
if "%1"=="build" if not "%MUTATOR_FILE%"=="" for %%f in ("%MUTATOR_FILE%") do if /i "%%~xf"==".cpp" if exist obj\track\%%~nf.obj if exist obj\track\test_track.exe goto :one
"%VC%\bin\cl.exe" /nologo %OPT% /W3 /MT /TP test_track.cpp track.cpp junction.cpp util.cpp readfile.cpp "%CORE%\vlogdir.cpp" "%CORE%\vlogfile.cpp" /Foobj\track\ /Fdobj\track\ /Feobj\track\test_track.exe ^
  /DUNICODE /D_UNICODE /DWIN32 /D_CRT_SECURE_NO_WARNINGS /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include" ^
  /link /DEBUG /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib gdi32.lib >obj\track\build.log || (type obj\track\build.log & exit /b 1)
if "%1"=="build" exit /b 0
obj\track\test_track.exe
exit /b %errorlevel%

:one
"%VC%\bin\cl.exe" /nologo %OPT% /W3 /MT /TP /c "%MUTATOR_FILE%" /Foobj\track\ /Fdobj\track\ /DUNICODE /D_UNICODE /DWIN32 /D_CRT_SECURE_NO_WARNINGS /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include" >obj\track\build.log || (type obj\track\build.log & exit /b 1)
"%VC%\bin\link.exe" /nologo /DEBUG /OUT:obj\track\test_track.exe obj\track\*.obj /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib gdi32.lib >>obj\track\build.log || (type obj\track\build.log & exit /b 1)
exit /b 0
