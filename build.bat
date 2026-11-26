@echo off
REM RocSplit (Windows edition) - build script
REM Needs: Visual Studio 2022 (Desktop development with C++) and CMake.
REM First build downloads JUCE automatically - give it a few minutes.
setlocal
cd /d "%~dp0"
cmake -B build -G "Visual Studio 17 2022" -A x64
if errorlevel 1 goto :fail
cmake --build build --config Release
if errorlevel 1 goto :fail
echo.
echo BUILD OK - RocSplit.exe is in build\RocSplit_artefacts\Release\
echo The ONNX Runtime DLLs and the model are copied next to it automatically -
echo that whole folder is the runnable bundle.
pause
exit /b 0
:fail
echo.
echo BUILD FAILED - see the errors above.
pause
exit /b 1
