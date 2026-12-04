@echo off
rem The PC app (maps_app.py) for users without Python: app\OSMCE-PC-Downloader.zip (the folder OSMCE-PC-Downloader with the exe;
rem was OSMapsCE-Maps - renamed by the user 2026-11-24).
rem A folder, not one file: a one-file exe unpacks itself to %TEMP% at each start - what Windows Defender takes for
rem malware (the user 2026-10-28: blocked); no UPX for the same reason. The icon: make_icon.py.
rem Needs: pip install pyinstaller pmtiles osmium pillow
setlocal
cd /d "%~dp0"
python make_icon.py >nul || exit /b 1
rem the date of the build for its number (maps_app.py: app_version)
python -c "import time; open('app_build.py', 'w').write('BUILD = %%r\n' %% time.strftime('%%y%%m%%d'))" || exit /b 1
rem VestaHome's set inside (the user 2026-12-04): bundle\VestaBundle from the programs' builds by VestaHome's
rem tools\make_bundle_payload.py (the sibling repo; build them and VestaHomeInstall first); none there - the maps alone
set SETDATA=
if exist "%~dp0..\..\VestaHome\tools\make_bundle_payload.py" (
  python "%~dp0..\..\VestaHome\tools\make_bundle_payload.py" "%~dp0bundle" || exit /b 1
  set SETDATA=--add-data "%~dp0bundle;bundle"
)
python -m PyInstaller --noconfirm --onedir --windowed --noupx --icon "%~dp0app.ico" --name OSMCE-PC-Downloader ^
  --distpath app --workpath work\pyinstaller --specpath work\pyinstaller --hidden-import tkinter.filedialog ^
  %SETDATA% maps_app.py || exit /b 1
python -c "import shutil; shutil.make_archive('app/OSMCE-PC-Downloader', 'zip', 'app', 'OSMCE-PC-Downloader')" || exit /b 1
