@echo off
setlocal

rem Locate Visual Studio Community, Professional, Enterprise, or Build Tools.
set "SEGMENTER_VSROOT="
set "SEGMENTER_VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%SEGMENTER_VSWHERE%" (
  for /f "usebackq delims=" %%I in (`"%SEGMENTER_VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "SEGMENTER_VSROOT=%%I"
)
if not defined SEGMENTER_VSROOT if exist "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" set "SEGMENTER_VSROOT=C:\Program Files\Microsoft Visual Studio\18\Community"
if not defined SEGMENTER_VSROOT set "SEGMENTER_VSROOT=C:\Program Files\Microsoft Visual Studio\2022\Community"
if not exist "%SEGMENTER_VSROOT%\Common7\Tools\VsDevCmd.bat" (
  echo Visual Studio C++ build tools were not found. Install the Desktop development with C++ workload. 1>&2
  exit /b 1
)

call "%SEGMENTER_VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=x64
if errorlevel 1 exit /b %errorlevel%

rem ---- Language standard ------------------------------------------------------
rem /std:c++latest = C++23 plus whatever else the installed MSVC already supports (works on every VS 2026).
rem Pin it with e.g.  set SEGMENTER_STD=/std:c++23   (needs MSVC Build Tools 14.52 / VS 2026 18.12 or newer).
if not defined SEGMENTER_STD set "SEGMENTER_STD=/std:c++latest"

rem ---- Optional CUDA K-means (RTX 3060 Ti = sm_86) --------------------------
set "SEGMENTER_CUDA_OBJ="
set "SEGMENTER_CUDA_DEFS="
set "SEGMENTER_CUDA_LINK="
if defined SEGMENTER_NO_CUDA goto build

rem Auto-detect CUDA_PATH if not already set and add bin to PATH for this session.
if not defined CUDA_PATH (
  for /d %%D in ("C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v*") do set "CUDA_PATH=%%~fD"
)
if defined CUDA_PATH if exist "%CUDA_PATH%\bin\nvcc.exe" (
  set "PATH=%CUDA_PATH%\bin;%PATH%"
)

where nvcc >nul 2>nul
if errorlevel 1 (
  echo nvcc not found - building CPU-only segmenter.
  goto build
)

rem RTX 3060 Ti uses Ampere architecture (compute capability 8.6 -> sm_86).
if not defined SEGMENTER_CUDA_ARCH set "SEGMENTER_CUDA_ARCH=sm_86"
rem Allow compiling with newer MSVC / VS 2026 if nvcc has not officially whitelisted it yet.
if not defined SEGMENTER_NVCC_EXTRA set "SEGMENTER_NVCC_EXTRA=-allow-unsupported-compiler"

echo Compiling CUDA K-means ^(arch=%SEGMENTER_CUDA_ARCH%, GPU=RTX 3060 Ti^) ...
nvcc -c -std=c++20 -arch=%SEGMENTER_CUDA_ARCH% -lineinfo %SEGMENTER_NVCC_EXTRA% -I"vr" -Xcompiler /MD,/EHsc,/Zi,/Od "KMeansCuda.cu" -o "KMeansCuda.obj"
if errorlevel 1 exit /b %errorlevel%
set "SEGMENTER_CUDA_OBJ=KMeansCuda.obj"
set "SEGMENTER_CUDA_DEFS=/DSEGMENTER_USE_CUDA"
if defined CUDA_PATH if exist "%CUDA_PATH%\lib\x64\cudart_static.lib" (
  set SEGMENTER_CUDA_LINK=/LIBPATH:"%CUDA_PATH%\lib\x64" cudart_static.lib
) else (
  set "SEGMENTER_CUDA_LINK=cudart_static.lib"
)

:build
cl /nologo %SEGMENTER_STD% /EHsc /MD /Zi /Od /openmp /W4 %SEGMENTER_CUDA_DEFS% /I"vr" /I"third_party\stb" main.cpp Segmenter.cpp PortableVR.cpp %SEGMENTER_CUDA_OBJ% /Fe:segmenter.exe /link /DEBUG %SEGMENTER_CUDA_LINK%
exit /b %errorlevel%