@echo off
rem 在 Windows 上编译并运行主干单元测试（需要 Visual Studio 2022 或更新版本的 C++ 生成工具，以及 Ninja）
setlocal
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
if not exist "%VSWHERE%" (
  echo 找不到 vswhere.exe，请先安装 Visual Studio 生成工具
  exit /b 1
)
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSDIR=%%i
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set ROOT=%~dp0..
cmake -S "%ROOT%\core" -B "%ROOT%\build\core" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBEI_BUILD_TESTS=ON || exit /b 1
cmake --build "%ROOT%\build\core" || exit /b 1
"%ROOT%\build\core\bei_tests.exe" "%ROOT%"
