@echo off
rem Register GeoBoard for the current user (no administrator rights needed).
rem DllRegisterServer writes under HKCU\Software\Classes, which Office reads.
setlocal
cd /d "%~dp0"
if not exist GeoBoard.dll (
    echo GeoBoard.dll is missing; run build.cmd first.
    exit /b 1
)
regsvr32 /s GeoBoard.dll
if errorlevel 1 (
    echo Registration failed.
    exit /b 1
)
echo GeoBoard.Control registered.
