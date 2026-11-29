@echo off
rem Builds and runs test_image.exe (the pictures from a damaged card; VS2005 x86) in obj\image\. Exit code: the failed checks.
rem "build": only the program (the mutator runs it).
setlocal
if "%VS8%"=="" set VS8=C:\Program Files (x86)\Microsoft Visual Studio 8
set VC=%VS8%\VC
set PATH=%VS8%\Common7\IDE;%VC%\bin;%PATH%
set CORE=%~dp0..\..\VestaCore
if not exist "%CORE%\vgps.h" set CORE=%~dp0..\core
cd /d "%~dp0"
if not exist obj\image mkdir obj\image
set OPT=/O2
if "%COVER%"=="1" set OPT=/Od /Zi
rem mutator.py: only the file it changed (MUTATOR_FILE) compiled again, linked with the other .obj (a whole build
rem per mutant was 90 % of the run, 2026-11-29); no .obj of it (a header, a file included) - the whole build
if "%1"=="build" if not "%MUTATOR_FILE%"=="" for %%f in ("%MUTATOR_FILE%") do if /i "%%~xf"==".cpp" if exist obj\image\%%~nf.obj if exist obj\image\test_image.exe goto :one
"%VC%\bin\cl.exe" /nologo %OPT% /W3 /MT /TP test_image.cpp readfile.cpp /Foobj\image\ /Fdobj\image\ /Feobj\image\test_image.exe ^
  /DUNICODE /D_UNICODE /DWIN32 /D_CRT_SECURE_NO_WARNINGS /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include" ^
  /link /DEBUG /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib gdi32.lib >obj\image\build.log || (type obj\image\build.log & exit /b 1)
if "%1"=="build" exit /b 0
obj\image\test_image.exe
exit /b %errorlevel%

:one
"%VC%\bin\cl.exe" /nologo %OPT% /W3 /MT /TP /c "%MUTATOR_FILE%" /Foobj\image\ /Fdobj\image\ /DUNICODE /D_UNICODE /DWIN32 /D_CRT_SECURE_NO_WARNINGS /I"%CORE%" /I"%VC%\include" /I"%VC%\PlatformSDK\Include" >obj\image\build.log || (type obj\image\build.log & exit /b 1)
"%VC%\bin\link.exe" /nologo /DEBUG /OUT:obj\image\test_image.exe obj\image\*.obj /LIBPATH:"%VC%\lib" /LIBPATH:"%VC%\PlatformSDK\Lib" kernel32.lib user32.lib gdi32.lib >>obj\image\build.log || (type obj\image\build.log & exit /b 1)
exit /b 0
