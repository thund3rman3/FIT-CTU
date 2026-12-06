@echo off
setlocal

rem Locate Visual Studio Community, Professional, Enterprise, or Build Tools.
set "SEGMENTER_VSROOT="
set "SEGMENTER_VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%SEGMENTER_VSWHERE%" (
  for /f "usebackq delims=" %%I in (`"%SEGMENTER_VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "SEGMENTER_VSROOT=%%I"
)
if not defined SEGMENTER_VSROOT set "SEGMENTER_VSROOT=C:\Program Files\Microsoft Visual Studio\2022\Community"
if not exist "%SEGMENTER_VSROOT%\Common7\Tools\VsDevCmd.bat" (
  echo Visual Studio C++ build tools were not found. Install the Desktop development with C++ workload. 1>&2
  exit /b 1
)

call "%SEGMENTER_VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=x64
if errorlevel 1 exit /b %errorlevel%

cl /nologo /std:c++17 /EHsc /Zi /Od /W4 /Ivr /Ithird_party\stb main.cpp Segmenter.cpp PortableVR.cpp /Fe:segmenter.exe /link /DEBUG
exit /b %errorlevel%
