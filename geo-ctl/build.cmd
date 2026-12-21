@echo off
rem Build GeoBoard.dll (x64), for a 64-bit PowerPoint.
rem Needs the MSVC build tools (cl, midl, rc). Run this from a regular command
rem prompt; it calls vcvars64.bat itself when cl is not already on the PATH.
setlocal enabledelayedexpansion
cd /d "%~dp0"

where cl >nul 2>nul
if not errorlevel 1 goto :have_tools

set "VS="
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath 2^>nul`) do set "VS=%%i"
if not defined VS if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools"
if not defined VS if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VS=C:\Program Files\Microsoft Visual Studio\2022\Community"
if not defined VS if exist "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" set "VS=C:\Program Files\Microsoft Visual Studio\2022\Professional"
if not defined VS if exist "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat" set "VS=C:\Program Files\Microsoft Visual Studio\2022\Enterprise"
if not defined VS (
    echo The MSVC build tools were not found. Install Visual Studio Build Tools
    echo with the C++ workload, or run build.cmd from a Developer Command Prompt.
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

:have_tools
midl /nologo /tlb GeoBoard.tlb geo_ctl.idl || exit /b 1
rc /nologo /fo geo_ctl.res geo_ctl.rc || exit /b 1
cl /nologo /LD /EHsc /O2 /D_CRT_SECURE_NO_WARNINGS geo_ctl.cpp geo_ctl.res ^
    /link /DEF:geo_ctl.def /out:GeoBoard.dll ole32.lib oleaut32.lib uuid.lib user32.lib gdi32.lib advapi32.lib || exit /b 1
del /q geo_ctl.obj geo_ctl.exp geo_ctl.lib 2>nul
echo Built %~dp0GeoBoard.dll
