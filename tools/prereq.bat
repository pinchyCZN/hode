@echo off
rem prereq.bat - what building hode_sat's disc needs, and what is missing.
rem
rem     tools\prereq.bat            check
rem     tools\prereq.bat --build    and build hode_mon first
rem
rem The checks are tools\prereq.py; this only finds the Python that runs
rem it, and every other tool: Python 3.10 through the py launcher.
setlocal

where py >nul 2>nul
if errorlevel 1 goto nolauncher
py -3.10 --version >nul 2>nul
if errorlevel 1 goto nopython
py -3.10 "%~dp0prereq.py" %*
exit /b %errorlevel%

:nolauncher
echo   MISSING  Python launcher    py.exe is not on PATH
echo                                 install Python 3.10 for Windows from python.org,
echo                                 with "py launcher" ticked, then run this again
exit /b 1

:nopython
echo   MISSING  Python 3.10        py -3.10 finds none; py -0 lists those installed
echo                                 install Python 3.10 for Windows from python.org,
echo                                 then run this again
exit /b 1
