@echo off
setlocal
cd /d "%~dp0"
where clang >nul 2>&1 || (echo Missing clang on PATH & exit /b 1)
if not exist include\SDL3\SDL.h (echo Missing include\SDL3\SDL.h & exit /b 1)
if not exist include\SDL3_ttf\SDL_ttf.h (echo Missing include\SDL3_ttf\SDL_ttf.h & exit /b 1)
if not exist build mkdir build
for %%D in (SDL3 SDL3_ttf) do (
    if not exist %%D.dll (echo Missing %%D.dll beside build.bat & exit /b 1)
    call :imports %%D
    if errorlevel 1 exit /b 1
)
clang -std=c11 -Wall -Wextra -g -Iinclude -Ivendor\vterm\include engine\editor.c engine\modal.c frontend\main.c frontend\view.c frontend\shell.c frontend\search.c frontend\explorer.c frontend\terminal.c frontend\pty_backend.c vendor\vterm\src\encoding.c vendor\vterm\src\keyboard.c vendor\vterm\src\mouse.c vendor\vterm\src\parser.c vendor\vterm\src\pen.c vendor\vterm\src\screen.c vendor\vterm\src\state.c vendor\vterm\src\unicode.c vendor\vterm\src\vterm.c build\SDL3.lib build\SDL3_ttf.lib -Xlinker /SUBSYSTEM:WINDOWS -o ge.exe
exit /b %errorlevel%

:imports
set "dllname=%~1"
powershell.exe -NoProfile -Command "$ErrorActionPreference='Stop'; $n=$env:dllname; if(Get-Command llvm-readobj -ErrorAction SilentlyContinue){$out=llvm-readobj --coff-exports ($n+'.dll'); $pattern='^\s*Name:\s+(\w+)\s*$'} elseif(Get-Command dumpbin -ErrorAction SilentlyContinue){$out=dumpbin /nologo /exports ($n+'.dll'); $pattern='^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+(\w+)'} else {throw 'Need llvm-readobj or dumpbin. Try an x64 Visual Studio Developer Command Prompt.'}; if($LASTEXITCODE){exit 1}; $names=foreach($line in $out){if($line -match $pattern){$Matches[1]}}; if(!$names){throw 'No named exports found'}; @('LIBRARY '+$n+'.dll') + @('EXPORTS') + @($names) | Set-Content -Encoding ASCII ('build/'+$n+'.def')"
if errorlevel 1 exit /b 1
where llvm-dlltool >nul 2>&1
if not errorlevel 1 (
    llvm-dlltool -m i386:x86-64 -d build\%~1.def -l build\%~1.lib
    exit /b
)
where lib.exe >nul 2>&1
if not errorlevel 1 (
    lib.exe /nologo /machine:x64 /def:build\%~1.def /out:build\%~1.lib
    exit /b
)
where lld-link >nul 2>&1 || (echo Need llvm-dlltool, lib.exe or lld-link & exit /b 1)
lld-link /lib /machine:x64 /def:build\%~1.def /out:build\%~1.lib
exit /b %errorlevel%
