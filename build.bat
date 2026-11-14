@echo off
:: build.bat [--release|--debug] [--clean]   -> build\<Config>\SpektraFilm.spa
setlocal
set "HERE=%~dp0"
set "CONFIG=Release"
set "CLEAN=0"
:args
if "%~1"=="" goto done
if /I "%~1"=="--release" set "CONFIG=Release"
if /I "%~1"=="--debug"   set "CONFIG=Debug"
if /I "%~1"=="--clean"   set "CLEAN=1"
shift & goto args
:done
if "%CLEAN%"=="1" if exist "%HERE%build" rmdir /s /q "%HERE%build"
cmake -S "%HERE%." -B "%HERE%build" -A x64 || exit /b 1
cmake --build "%HERE%build" --config %CONFIG% --parallel || exit /b 1
echo Built: %HERE%build\%CONFIG%\SpektraFilm.spa
echo Install (SCRATCH closed): python -I tools\scratch.py install
endlocal
