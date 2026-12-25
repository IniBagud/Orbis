@echo off
taskkill /F /IM OrbisWatcher.exe >nul 2>&1
taskkill /F /IM OrbisConverter.exe >nul 2>&1

if not exist build mkdir build

echo [1/2] Compiling OrbisWatcher.exe (Released)...
g++ -O2 -std=c++17 -static -mwindows src/watcher/main.cpp -o build/OrbisWatcher.exe -luser32 -lpsapi
if %errorlevel% neq 0 goto :error

echo [2/2] Compiling OrbisConverter.exe (Released)...
g++ -O2 -std=c++17 -static -mwindows src/converter/main.cpp -o build/OrbisConverter.exe -luser32 -lgdi32 -lgdiplus -lole32 -loleaut32 -luuid -lshell32
if %errorlevel% neq 0 goto :error

echo [SUCCESS] Build released Orbis siap
pause
exit /b 0

:error
echo [ERROR] Kompilasi gagal!
pause
exit /b %errorlevel%