@echo off
rem ===========================================================================
rem  Builds the Krita 3D fork on Windows, following Krita's official route:
rem  LLVM-MinGW compiler + Krita's prebuilt dependencies + Ninja.
rem  (Visual Studio / MSVC is not supported by Krita.)
rem
rem  Folder layout (keep the path short and without spaces):
rem      C:\krita-dev\            <- work folder, created by you
rem      C:\krita-dev\krita\      <- this repository
rem
rem  Install first: Git, CMake 3.31.x (not 4.x), Python 3.13 (python.org).
rem  This script downloads the LLVM-MinGW compiler and Ninja by itself.
rem
rem  Run it from a normal Command Prompt (not PowerShell, not Visual Studio):
rem      C:\krita-dev\krita\build-tools\windows\build-krita-3d.cmd
rem  Running it again only rebuilds what changed.
rem ===========================================================================
setlocal EnableExtensions

set "LLVM_MINGW_VERSION=20251118"
set "LLVM_MINGW_NAME=llvm-mingw-%LLVM_MINGW_VERSION%-ucrt-x86_64"
set "NINJA_VERSION=1.12.1"
set "ASSIMP_TAG=v5.4.3"
if not defined JOBS set "JOBS=%NUMBER_OF_PROCESSORS%"
rem Optional overrides (used by the GitHub Actions build):
rem   BOOTSTRAP_PYTHON  python 3.13 executable to create the venv with (default: py -3.13)
rem   BUILD_TYPE        CMake build type (default: RelWithDebInfo)
rem   CCACHE_EXE        path to ccache.exe to speed up rebuilds
set "PY=py -3.13"
if defined BOOTSTRAP_PYTHON set "PY=%BOOTSTRAP_PYTHON%"
if not defined BUILD_TYPE set "BUILD_TYPE=RelWithDebInfo"
set "LAUNCHER_ARGS="
if defined CCACHE_EXE set "LAUNCHER_ARGS=-DCMAKE_C_COMPILER_LAUNCHER=%CCACHE_EXE% -DCMAKE_CXX_COMPILER_LAUNCHER=%CCACHE_EXE%"

rem --- folders --------------------------------------------------------------
pushd "%~dp0..\.." || goto :fail
set "SRC=%CD%"
popd
pushd "%SRC%\.." || goto :fail
set "ROOT=%CD%"
popd
set "TOOLS=%ROOT%\tools"
set "LLVM_MINGW=%TOOLS%\%LLVM_MINGW_NAME%"
set "NINJA_DIR=%TOOLS%\ninja"
set "INSTALL=%ROOT%\_install"
set "BUILD=%ROOT%\b_krita"

echo.
echo   Source : %SRC%
echo   Work   : %ROOT%
echo.

if not "%ROOT: =%"=="%ROOT%" (
    echo ERROR: the work folder "%ROOT%" contains spaces.
    echo Move the repository to C:\krita-dev\krita and run this script again.
    goto :fail
)

rem --- 1. check the tools you install yourself -------------------------------
where git >nul 2>&1 || (echo ERROR: Git is not installed or not on PATH. Get it from https://git-scm.com/download/win & goto :fail)
where cmake >nul 2>&1 || (echo ERROR: CMake is not installed or not on PATH. Install CMake 3.31.x from https://cmake.org/download/ and tick "Add CMake to the PATH". & goto :fail)
for /f "tokens=3" %%v in ('cmake --version ^| findstr /b "cmake version"') do set "CMAKE_VERSION=%%v"
if "%CMAKE_VERSION:~0,2%"=="4." (
    echo ERROR: CMake %CMAKE_VERSION% is too new for Krita. Install CMake 3.31.x instead.
    goto :fail
)
%PY% -c "import sys; assert sys.version_info[:2] == (3, 13)" >nul 2>&1 || (echo ERROR: Python 3.13 was not found. Install it from https://www.python.org/downloads/ ^(Windows installer 64-bit^). & goto :fail)

rem --- 2. compiler and ninja (downloaded once) -------------------------------
if not exist "%TOOLS%" mkdir "%TOOLS%"
if not exist "%LLVM_MINGW%\bin\clang++.exe" (
    echo === Downloading the LLVM-MinGW compiler ^(about 180 MB^)
    curl -L --fail -o "%TOOLS%\llvm-mingw.zip" "https://github.com/mstorsjo/llvm-mingw/releases/download/%LLVM_MINGW_VERSION%/%LLVM_MINGW_NAME%.zip" || goto :fail
    tar -xf "%TOOLS%\llvm-mingw.zip" -C "%TOOLS%" || goto :fail
    del "%TOOLS%\llvm-mingw.zip"
)
if not exist "%NINJA_DIR%\ninja.exe" (
    echo === Downloading Ninja
    if not exist "%NINJA_DIR%" mkdir "%NINJA_DIR%"
    curl -L --fail -o "%TOOLS%\ninja-win.zip" "https://github.com/ninja-build/ninja/releases/download/v%NINJA_VERSION%/ninja-win.zip" || goto :fail
    tar -xf "%TOOLS%\ninja-win.zip" -C "%NINJA_DIR%" || goto :fail
    del "%TOOLS%\ninja-win.zip"
)

cd /d "%ROOT%" || goto :fail

rem --- 3. Krita's dependency tools and Python environment --------------------
if not exist "%ROOT%\krita-deps-management" (
    echo === Getting Krita's dependency tools
    git clone https://invent.kde.org/packaging/krita-deps-management.git || goto :fail
    git clone https://invent.kde.org/packaging/krita-ci-utilities.git krita-deps-management\ci-utilities || goto :fail
)
if not exist "%ROOT%\PythonEnv\Scripts\activate.bat" (
    echo === Creating the Python environment
    %PY% -m venv PythonEnv --upgrade-deps || goto :fail
    call PythonEnv\Scripts\activate.bat
    python -m pip install -r krita-deps-management\requirements.txt || goto :fail
    python -m pip install -r krita-deps-management\ci-utilities\requirements-windows.txt || goto :fail
    call PythonEnv\Scripts\deactivate.bat
)

rem --- 4. prebuilt dependencies (Qt, KDE Frameworks, ECM, ...) ---------------
if not exist "%ROOT%\env.bat" (
    echo === Downloading Krita's prebuilt dependencies ^(several GB, takes a while^)
    call PythonEnv\Scripts\activate.bat
    python krita-deps-management\tools\setup-env.py --full-krita-env -v PythonEnv -o env ^
        -p "%LLVM_MINGW%\bin" ^
        -p "%LLVM_MINGW%\x86_64-w64-mingw32\bin" ^
        -p "%NINJA_DIR%" || goto :fail
    call PythonEnv\Scripts\deactivate.bat
)
if not exist "%ROOT%\env.bat" (echo ERROR: setup-env.py did not create env.bat & goto :fail)

call "%ROOT%\env.bat" || goto :fail

rem Use LLVM-MinGW explicitly. Krita's prebuilt dependencies are built with
rem it (libc++); another MinGW on PATH (for example GCC in C:\mingw64) would
rem compile but fail to link against them.
set "PATH=%LLVM_MINGW%\bin;%NINJA_DIR%;%PATH%"
set "COMPILER_ARGS=-DCMAKE_C_COMPILER=%LLVM_MINGW:\=/%/bin/clang.exe -DCMAKE_CXX_COMPILER=%LLVM_MINGW:\=/%/bin/clang++.exe -DCMAKE_RC_COMPILER=%LLVM_MINGW:\=/%/bin/x86_64-w64-mingw32-windres.exe"

rem --- 5. Assimp (3D model import), not part of Krita's prebuilt deps -------
if not exist "%INSTALL%\lib\cmake\assimp-5.4\assimpConfig.cmake" (
    echo === Building Assimp %ASSIMP_TAG%
    if not exist "%ROOT%\assimp" git clone --depth 1 --branch %ASSIMP_TAG% https://github.com/assimp/assimp.git "%ROOT%\assimp" || goto :fail
    cmake -S "%ROOT%\assimp" -B "%ROOT%\b_assimp" -G Ninja ^
        -DCMAKE_BUILD_TYPE=Release ^
        -DCMAKE_INSTALL_PREFIX="%INSTALL%" ^
        -DBUILD_SHARED_LIBS=ON ^
        -DASSIMP_BUILD_TESTS=OFF ^
        -DASSIMP_BUILD_ASSIMP_TOOLS=OFF ^
        -DASSIMP_NO_EXPORT=ON ^
        -DASSIMP_WARNINGS_AS_ERRORS=OFF ^
        -DASSIMP_INSTALL_PDB=OFF ^
        -DASSIMP_BUILD_ZLIB=ON %COMPILER_ARGS% %LAUNCHER_ARGS% || goto :fail
    ninja -C "%ROOT%\b_assimp" -j %JOBS% install || goto :fail
)

rem --- 6. configure and build Krita ------------------------------------------
rem A build folder configured earlier with another compiler cannot be reused.
if exist "%BUILD%\CMakeCache.txt" (
    findstr /i /c:"%LLVM_MINGW:\=/%/bin/clang++.exe" "%BUILD%\CMakeCache.txt" >nul || (
        echo === Build folder was set up with another compiler, starting it fresh
        rmdir /s /q "%BUILD%"
    )
)
if not exist "%BUILD%\build.ninja" (
    echo === Configuring Krita
    cmake -S "%SRC%" -B "%BUILD%" -G Ninja ^
        -DCMAKE_BUILD_TYPE=%BUILD_TYPE% ^
        -DCMAKE_INSTALL_PREFIX="%INSTALL%" ^
        -DCMAKE_PREFIX_PATH="%INSTALL%" %COMPILER_ARGS% %LAUNCHER_ARGS% ^
        -DBUILD_TESTING=OFF ^
        -DKRITA_ENABLE_PCH=OFF ^
        -DHIDE_SAFE_ASSERTS=ON || goto :fail
)
findstr /c:"kritaviewport3d" "%BUILD%\build.ninja" >nul || (
    echo ERROR: Assimp was not found, so the 3D Viewport would not be built.
    echo Delete the folder %BUILD% and run this script again.
    goto :fail
)

echo === Building Krita ^(the first build takes 1-3 hours^)
ninja -C "%BUILD%" -j %JOBS% install || goto :fail

rem --- 7. launcher -----------------------------------------------------------
(
    echo @echo off
    echo cd /d "%ROOT%"
    echo call env.bat
    echo start "" "%INSTALL%\bin\krita.exe" %%*
) > "%ROOT%\run-krita-3d.cmd"

echo.
echo ===========================================================================
echo  Done. Start Krita with:  %ROOT%\run-krita-3d.cmd
echo  In Krita: Settings ^> Dockers ^> 3D Viewport
echo ===========================================================================
exit /b 0

:fail
echo.
echo *** The build stopped because of the error above. ***
exit /b 1
