@echo off
:: auroraOS Environment Setup
:: Precedence for each tool directory:
::   1. Existing environment variable (respected, never overwritten)
::   2. Legacy default J:\CODE\... path, only if that directory actually exists
::   3. Auto-detected via `where <tool>` on the current PATH

call :resolve_dir MY_CMAKE_PATH "J:\CODE\CMAKE\bin" cmake.exe
call :resolve_dir MY_MINGW_PATH "J:\CODE\MINGW64\bin" mingw32-make.exe
call :resolve_dir MY_QEMU_PATH "J:\CODE\QEMU" qemu-system-arm.exe
call :resolve_dir MY_ARM_PATH  "J:\CODE\arm-gnu-toolchain\bin" arm-none-eabi-gcc.exe

set "PATH=%MY_ARM_PATH%;%MY_CMAKE_PATH%;%MY_MINGW_PATH%;%MY_QEMU_PATH%;%PATH%"

echo ====================================================
echo  auroraOS Local Dev Environment Activated
echo  CMake:       %MY_CMAKE_PATH%
echo  MinGW64:     %MY_MINGW_PATH%
echo  QEMU:        %MY_QEMU_PATH%
echo  ARM Tool:    %MY_ARM_PATH%
echo ====================================================
echo.

cmd /k
exit /b 0

:: Usage: call :resolve_dir VAR_NAME "legacy_dir" tool_exe
:resolve_dir
if defined %~1 exit /b 0
if exist "%~2" (
    set "%~1=%~2"
    exit /b 0
)
for /f "delims=" %%i in ('where %~3 2^>nul') do (
    if not defined %~1 (
        for %%j in ("%%i") do set "%~1=%%~dpj"
    )
)
exit /b 0
