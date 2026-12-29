@echo off
REM 3DConsoleBridge Build Script
REM Requires: CMake and Git in PATH, Visual Studio with C++
REM Usage: build.bat [-clean]

setlocal enabledelayedexpansion

echo Building 3DConsoleBridge...
echo.

if "%1"=="-clean" (
    echo Performing clean build...
    if exist build (
        echo Removing previous build directory...
        rmdir /s /q build
    )
    echo.
)

where cmake >nul 2>nul
if !errorlevel! neq 0 (
    echo Error: CMake is not installed or not in PATH
    echo Please install CMake from https://cmake.org
    exit /b 1
)

if not exist build (
    mkdir build
)

cd build
set CONFIG_OK=0

if exist CMakeCache.txt del /f /q CMakeCache.txt >nul 2>nul
if exist CMakeFiles rmdir /s /q CMakeFiles >nul 2>nul
cmake .. -G "Visual Studio 18 2026" -A x64
if !errorlevel! equ 0 (
    set CONFIG_OK=1
) else (
    echo Visual Studio 18 2026 generator not usable, trying Visual Studio 17 2022...
    if exist CMakeCache.txt del /f /q CMakeCache.txt >nul 2>nul
    if exist CMakeFiles rmdir /s /q CMakeFiles >nul 2>nul
    cmake .. -G "Visual Studio 17 2022" -A x64
    if !errorlevel! equ 0 (
        set CONFIG_OK=1
    ) else (
        echo Visual Studio 17 2022 generator not usable, trying default generator...
        if exist CMakeCache.txt del /f /q CMakeCache.txt >nul 2>nul
        if exist CMakeFiles rmdir /s /q CMakeFiles >nul 2>nul
        cmake ..
        if !errorlevel! equ 0 (
            set CONFIG_OK=1
        )
    )
)

if !CONFIG_OK! neq 1 (
    echo CMake configuration failed with all attempted generators.
    cd ..
    exit /b 1
)

cmake --build . --config Release
if !errorlevel! neq 0 (
    echo Build failed.
    cd ..
    exit /b 1
)

cd ..
echo.
echo Build complete. Executable: build\Release\3DConsoleBridge.exe
