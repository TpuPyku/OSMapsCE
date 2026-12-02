@echo off
rem Builds and runs test_log.exe (util.cpp's log: a file per boot, its size cap; VS2005 x86) in obj\log\.
rem Exit code: the failed checks. "build": only the program (the mutator runs it).
setlocal
if "%VS8%"=="" set VS8=C:\Program Files (x86)\Microsoft Visual Studio 8
set VC=%VS8%\VC
set PATH=%VS8%\Common7\IDE;%VC%\bin;%PATH%
set CORE=%~dp0..\..\VestaCore
if not exist "%CORE%\vgps.h" set CORE=%~dp0..\core
cd /d "%~dp0"
if not exist obj\log mkdir obj\log
set OPT=/O2
if "%COVER%"=="1" set OPT=/Od /Zi
rem mutator.py: only the file it changed (MUTATOR_FILE) compiled again, linked with the other .obj
if "%1"=="build" if not "%MUTATOR_FILE%"=="" for %%f in ("%MUTATOR_FILE%") do if /i "%%~xf"==".cpp" if exist obj\log\%%~nf.obj if exist obj\log\test_log.exe goto :one
"%VC%\bin\cl.exe" /nologo %OPT% /W3 /MT /TP test_log.cpp util.cpp "%CORE%\vlogdir.cpp" "%CORE%\vlogfile.cpp" /Foobj\log\ /Fdobj\log\ /Feobj\log\test_log.exe ^
  /DUNICODE /D_UNICODE /DWIN32 /D_CRT_SECURE_NO_WARNINGS /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include" ^
  /link /DEBUG /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib advapi32.lib >obj\log\build.log || (type obj\log\build.log & exit /b 1)
if "%1"=="build" exit /b 0
obj\log\test_log.exe
exit /b %errorlevel%

:one
"%VC%\bin\cl.exe" /nologo %OPT% /W3 /MT /TP /c "%MUTATOR_FILE%" /Foobj\log\ /Fdobj\log\ /DUNICODE /D_UNICODE /DWIN32 /D_CRT_SECURE_NO_WARNINGS /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include" >obj\log\build.log || (type obj\log\build.log & exit /b 1)
"%VC%\bin\link.exe" /nologo /DEBUG /OUT:obj\log\test_log.exe obj\log\*.obj /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib advapi32.lib >>obj\log\build.log || (type obj\log\build.log & exit /b 1)
exit /b 0
