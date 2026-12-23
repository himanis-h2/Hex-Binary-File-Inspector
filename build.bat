@echo off
rem Build script for Hex & Binary File Inspector (MinGW, static runtime).
setlocal
cd /d "%~dp0"

if not exist build mkdir build

echo [1/3] windres: compiling app.rc (icon + dialog template)...
windres app.rc build\app_res.o
if errorlevel 1 (
    echo windres FAILED
    exit /b 1
)

echo [2/3] g++: compiling + linking (static MinGW runtime)...
g++ -std=c++17 -O2 -Wall -Wextra -DUNICODE -D_UNICODE ^
    main.cpp buffer.cpp view.cpp build\app_res.o ^
    -o hexbin.exe -mwindows ^
    -static -static-libgcc -static-libstdc++ ^
    -lcomctl32 -lcomdlg32 -lshell32
if errorlevel 1 (
    echo g++ build FAILED
    exit /b 1
)

echo [3/3] Build OK: hexbin.exe
dir hexbin.exe