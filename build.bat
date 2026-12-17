@echo off
setlocal EnableExtensions

rem Usage: build.bat [/clang] [/pgo] [project-root]
rem
rem Requires MSYS2 UCRT64 with:
rem   mingw-w64-ucrt-x86_64-gcc      (always)
rem   mingw-w64-ucrt-x86_64-cmake    (third-party libraries)
rem   mingw-w64-ucrt-x86_64-ninja    (third-party libraries)
rem   mingw-w64-ucrt-x86_64-pkgconf  (third-party libraries)
rem   mingw-w64-ucrt-x86_64-clang    +\ llvm-tools, only for /clang and /pgo
rem
rem   /clang  compile slicer.cpp with clang++ as well (about 4% faster
rem           slice-audio-v2).  Mixing the two compilers makes the linker
rem           print a few "duplicate section" warnings; they are harmless.
rem   /pgo    profile-guided optimisation; needs a profile tree in pgo\
rem           (run train.bat first)
rem The default is gcc only, no PGO.
rem
rem The third-party static libraries are built from the sources under
rem third_party\src into build\deps on first use; delete build\deps to rebuild
rem them.  That step takes a few minutes, the fap sources are built after it.

rem %~dp0 must be captured before shift, which also shifts %0.
set "SELF_DIR=%~dp0"
set "USE_PGO="
set "USE_CLANG="
:parse
if /i "%~1"=="/pgo" (set "USE_PGO=1" & shift & goto :parse)
if /i "%~1"=="/clang" (set "USE_CLANG=1" & shift & goto :parse)
if "%~1"=="" (set "ROOT=%SELF_DIR%") else (set "ROOT=%~f1")
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
if not defined CXX set "CXX=C:\msys64\ucrt64\bin\g++.exe"
if not defined CLANGXX set "CLANGXX=C:\msys64\ucrt64\bin\clang++.exe"
if not defined CMAKE set "CMAKE=C:\msys64\ucrt64\bin\cmake.exe"
if not defined NINJA set "NINJA=C:\msys64\ucrt64\bin\ninja.exe"
if not defined PKGCONFIG set "PKGCONFIG=C:\msys64\ucrt64\bin\pkg-config.exe"

if defined USE_PGO (
  if not defined FAP_PGO set "FAP_PGO=use"
  if defined USE_CLANG if not defined FAP_CLANG_PGO set "FAP_CLANG_PGO=use"
)
if not defined FAP_PGO set "FAP_PGO=off"
if not defined FAP_CLANG_PGO set "FAP_CLANG_PGO=off"

if defined FAP_ALL_CLANG set "USE_CLANG=1"
if /i "%FAP_CLANG_PGO%"=="generate" set "USE_CLANG=1"
if not defined USE_CLANG if not defined FAP_NO_CLANG set "FAP_NO_CLANG=1"
if defined FAP_NO_CLANG if /i "%FAP_CLANG_PGO%"=="use" set "FAP_CLANG_PGO=off"
if not defined FAP_OUT set "FAP_OUT=%ROOT%\bin\fap.exe"
set "MARCH=-march=x86-64-v3"
set "DEPS=%ROOT%\build\deps"

if not exist "%ROOT%\src\pitch.cpp" (
  echo [ERROR] not a project root: %ROOT%
  exit /b 2
)
if not exist "%CXX%" (
  echo [ERROR] g++ not found: %CXX%
  echo         install mingw-w64-ucrt-x86_64-gcc, or set CXX
  exit /b 2
)
if not defined FAP_NO_CLANG if not exist "%CLANGXX%" (
  echo [ERROR] clang++ not found: %CLANGXX%
  echo         install mingw-w64-ucrt-x86_64-clang, or build without /clang
  exit /b 2
)
for %%I in ("%CXX%") do set "PATH=%%~dpI;%PATH%"
if not defined FAP_NO_CLANG for %%I in ("%CLANGXX%") do set "PATH=%%~dpI;%PATH%"

set "PGO_DIR=%ROOT%\pgo"
set "CFLAGS=-std=c++17 -O3 -DNDEBUG -fno-rtti %MARCH% -ffunction-sections -fdata-sections -flto=auto"
set "PITCH=-ffast-math -funroll-loops"
set "CLANGFLAGS=-std=c++17 -O3 -DNDEBUG -fno-rtti %MARCH% -ffunction-sections -fdata-sections"
set "INCS=-Isrc -I"%DEPS%\include""
set "LIBS=-L"%DEPS%\lib""
set "LDDUP="
set "GCC_PGO_C="
set "GCC_PGO_L="
set "CLANG_PGO_C="
set "CLANG_PGO_L="

if /i "%FAP_PGO%"=="generate" (
  set "GCC_PGO_C=-fprofile-generate -fprofile-update=atomic"
  set "GCC_PGO_L=-fprofile-generate"
)
if /i "%FAP_PGO%"=="use" (
  set "GCC_PGO_C=-fprofile-use -fprofile-correction -Werror=missing-profile"
)
if /i "%FAP_CLANG_PGO%"=="generate" (
  set "CLANG_PGO_C=-fprofile-generate"
  set "CLANG_PGO_L=-fprofile-generate"
  set "LDDUP=-Wl,--allow-multiple-definition"
)
if /i "%FAP_CLANG_PGO%"=="use" (
  set "CLANG_PGO_C=-fprofile-instr-use=%PGO_DIR%\clang.profdata -Werror=profile-instr-missing -Werror=profile-instr-out-of-date"
  rem clang's PGO objects define a few libstdc++ inline templates strongly
  rem instead of COMDAT; the copies are identical, so let the linker keep one.
  set "LDDUP=-Wl,--allow-multiple-definition"
)

rem clang objects carry a few libstdc++ inline templates as strong
rem definitions; the copies are identical, so keep one of them.
if not defined FAP_NO_CLANG set "LDDUP=-Wl,--allow-multiple-definition"
if /i "%FAP_PGO%"=="use" if not exist "%PGO_DIR%\*.gcda" (
  echo [ERROR] no profile in %PGO_DIR%
  exit /b 3
)
if /i "%FAP_CLANG_PGO%"=="use" if not exist "%PGO_DIR%\clang.profdata" (
  echo [ERROR] no clang profile in %PGO_DIR%
  exit /b 3
)

if exist "%DEPS%\lib\libsndfile.a" goto :deps_ready
call :build_deps
if errorlevel 1 exit /b 4

:deps_ready
pushd "%ROOT%"
if not exist "build\obj" mkdir "build\obj"
for %%I in ("%FAP_OUT%") do if not exist "%%~dpI" mkdir "%%~dpI"
if /i "%FAP_PGO%"=="generate" del /q "build\obj\*.gcda" >nul 2>nul
if /i "%FAP_PGO%"=="use" copy /y "%PGO_DIR%\*.gcda" "build\obj" >nul

echo compiler: %CXX%
echo clang   : %CLANGXX%
echo pgo     : gcc=%FAP_PGO%  clang=%FAP_CLANG_PGO%
if /i "%FAP_PGO%"=="off" echo             (no PGO; run train.bat, then build.bat /pgo)
echo deps    : %DEPS%
echo output  : %FAP_OUT%
echo.

if defined FAP_ALL_CLANG goto :all_clang

set "GCC_TUS=main common log cli plot progress cmd_frequency audio dsp cmd_length cmd_loudness cmd_slice"
set "CLANG_TUS=slicer"
if defined FAP_NO_CLANG (
  set "GCC_TUS=%GCC_TUS% %CLANG_TUS%"
  set "CLANG_TUS="
)

for %%S in (%GCC_TUS%) do (
  "%CXX%" %CFLAGS% %GCC_PGO_C% %INCS% -c "src\%%S.cpp" -o "build\obj\%%S.o"
  if errorlevel 1 goto :fail
)
"%CXX%" %CFLAGS% %GCC_PGO_C% %PITCH% %INCS% -c "src\pitch.cpp" -o "build\obj\pitch.o"
if errorlevel 1 goto :fail

if not defined CLANG_TUS goto :link
for %%S in (%CLANG_TUS%) do (
  "%CLANGXX%" %CLANGFLAGS% %CLANG_PGO_C% %INCS% -c "src\%%S.cpp" -o "build\obj\%%S.o"
  if errorlevel 1 goto :fail
)
goto :link

:all_clang
for %%S in (main common log cli audio dsp slicer plot progress cmd_length cmd_frequency cmd_loudness cmd_slice) do (
  "%CLANGXX%" %CLANGFLAGS% %CLANG_PGO_C% %INCS% -c "src\%%S.cpp" -o "build\obj\%%S.o"
  if errorlevel 1 goto :fail
)
"%CLANGXX%" %CLANGFLAGS% %CLANG_PGO_C% %PITCH% %INCS% -c "src\pitch.cpp" -o "build\obj\pitch.o"
if errorlevel 1 goto :fail

:link
echo linking %FAP_OUT%
if defined FAP_ALL_CLANG goto :link_clang
"%CXX%" %CFLAGS% %GCC_PGO_L% %LDDUP% -Wl,--gc-sections -s -o "%FAP_OUT%" ^
  "build\obj\main.o" "build\obj\common.o" "build\obj\log.o" "build\obj\cli.o" ^
  "build\obj\audio.o" "build\obj\dsp.o" "build\obj\slicer.o" "build\obj\plot.o" ^
  "build\obj\progress.o" "build\obj\cmd_length.o" ^
  "build\obj\cmd_frequency.o" "build\obj\cmd_loudness.o" "build\obj\cmd_slice.o" ^
  "build\obj\pitch.o" %LIBS% ^
  -static -static-libgcc -static-libstdc++ ^
  -lsndfile -lFLAC -lvorbisenc -lvorbis -logg -lopus -lmpg123 -lmp3lame ^
  -lshlwapi -lshell32 -luser32 -lgdi32
if errorlevel 1 goto :fail
goto :done

:link_clang
"%CLANGXX%" %CLANGFLAGS% %CLANG_PGO_L% -fuse-ld=lld -Wl,--gc-sections -s -o "%FAP_OUT%" ^
  "build\obj\main.o" "build\obj\common.o" "build\obj\log.o" "build\obj\cli.o" ^
  "build\obj\audio.o" "build\obj\dsp.o" "build\obj\slicer.o" "build\obj\plot.o" ^
  "build\obj\progress.o" "build\obj\cmd_length.o" ^
  "build\obj\cmd_frequency.o" "build\obj\cmd_loudness.o" "build\obj\cmd_slice.o" ^
  "build\obj\pitch.o" %LIBS% ^
  -static -static-libgcc -static-libstdc++ ^
  -lsndfile -lFLAC -lvorbisenc -lvorbis -logg -lopus -lmpg123 -lmp3lame ^
  -lshlwapi -lshell32 -luser32 -lgdi32
if errorlevel 1 goto :fail

:done
popd
echo Build OK: %FAP_OUT%
exit /b 0

:fail
popd
echo Build FAILED.
exit /b 1

rem ---------------------------------------------------------------------------
rem Build the third-party libraries from source into %DEPS%.
rem ---------------------------------------------------------------------------
:build_deps
for %%I in ("%CMAKE%") do if not exist "%%~fI" (
  echo [ERROR] cmake not found: %CMAKE%
  echo         install mingw-w64-ucrt-x86_64-cmake, or set CMAKE
  exit /b 1
)
for %%I in ("%NINJA%") do if not exist "%%~fI" (
  echo [ERROR] ninja not found: %NINJA%
  echo         install mingw-w64-ucrt-x86_64-ninja, or set NINJA
  exit /b 1
)
for %%I in ("%PKGCONFIG%") do if not exist "%%~fI" (
  echo [ERROR] pkg-config not found: %PKGCONFIG%
  echo         install mingw-w64-ucrt-x86_64-pkgconf, or set PKGCONFIG
  exit /b 1
)
for %%I in ("%CMAKE%") do set "PATH=%%~dpI;%PATH%"
for %%I in ("%NINJA%") do set "PATH=%%~dpI;%PATH%"

rem The install tree was removed after a completed dependency build; start over,
rem otherwise the stored completion stamps would skip every install step.
if exist "%ROOT%\build\deps-build\sndfile-prefix\src\sndfile-stamp\sndfile-done" (
  rmdir /s /q "%ROOT%\build\deps-build"
)

rem pkg-config must only see the libraries built here, never a system copy.
set "PKG_CONFIG_PATH=%DEPS%\lib\pkgconfig"
set "PKG_CONFIG_LIBDIR=%DEPS%\lib\pkgconfig"

echo building third-party libraries from source ^(first run takes a few minutes^)
"%CMAKE%" -S "%ROOT%\third_party" -B "%ROOT%\build\deps-build" -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_INSTALL_PREFIX="%DEPS%" ^
  "-DFAP_MARCH=%MARCH%"
if errorlevel 1 (
  echo [ERROR] configuring third_party failed
  exit /b 1
)
"%CMAKE%" --build "%ROOT%\build\deps-build"
if errorlevel 1 (
  echo [ERROR] building third_party failed
  echo         per-library logs: build\deps-build\^<name^>-prefix\src\^<name^>-stamp
  exit /b 1
)
for %%L in (libogg libvorbis libvorbisenc libopus libFLAC libmpg123 libmp3lame libsndfile) do (
  if not exist "%DEPS%\lib\%%L.a" (
    echo [ERROR] %DEPS%\lib\%%L.a was not produced
    exit /b 1
  )
)
echo third-party libraries ready in %DEPS%
exit /b 0
