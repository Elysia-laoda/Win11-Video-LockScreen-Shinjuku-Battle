@echo off
REM Build the credential provider. x64 only: LogonUI on a 64-bit install is a
REM 64-bit process, so a 32-bit provider would never be loaded.
REM
REM The CRT is linked statically (/MT) on purpose. A dynamically linked CRT
REM would add a vcruntime140.dll dependency to a DLL that must load inside the
REM logon screen, where the VC redistributable is not guaranteed to be present.
setlocal enabledelayedexpansion

set "ROOT=%~dp0.."
pushd "%ROOT%"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [FAIL] vswhere.exe not found; Visual Studio tooling is required.
    popd & exit /b 1
)

set "VSDIR="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * ^
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 ^
    -property installationPath`) do set "VSDIR=%%i"

if not defined VSDIR (
    echo [FAIL] No Visual Studio with the C++ toolset was found.
    popd & exit /b 1
)
echo [info] toolchain: %VSDIR%

call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [FAIL] vcvars64.bat failed.
    popd & exit /b 1
)

if not exist "build\out" mkdir "build\out"

echo [build] LogonVideoProvider.dll
cl /nologo /std:c++17 /W4 /O2 /MT /LD /guard:cf /EHsc ^
   /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN ^
   /Fo:build\out\ /Fd:build\out\provider.pdb ^
   src\provider\provider.cpp src\provider\dllmain.cpp src\common\log.cpp ^
   /Fe:build\out\LogonVideoProvider.dll ^
   /link /DEF:src\provider\exports.def /INCREMENTAL:NO user32.lib
if errorlevel 1 (
    echo [FAIL] provider compile/link failed
    popd & exit /b 1
)

echo.
echo [build] overlay.exe
cl /nologo /std:c++17 /W4 /O2 /MT /EHsc /guard:cf ^
   /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN ^
   /Fo:build\out\ /Fd:build\out\overlay.pdb ^
   src\overlay\main.cpp src\overlay\audio.cpp src\common\log.cpp ^
   /Fe:build\out\overlay.exe ^
   /link /SUBSYSTEM:WINDOWS /INCREMENTAL:NO
if errorlevel 1 (
    echo [FAIL] overlay compile/link failed
    popd & exit /b 1
)

echo.
echo [verify] provider imports (must not reference vcruntime/msvcp)
dumpbin /nologo /dependents build\out\LogonVideoProvider.dll | findstr /i ".dll"

echo.
echo [verify] provider exports
dumpbin /nologo /exports build\out\LogonVideoProvider.dll | findstr /i "DllGetClassObject DllCanUnloadNow"

echo.
echo [verify] overlay imports
dumpbin /nologo /dependents build\out\overlay.exe | findstr /i ".dll"

popd
echo.
echo [done] build\out\LogonVideoProvider.dll  build\out\overlay.exe
endlocal
