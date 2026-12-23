# The cutscene prompts in the menus' letters. Never starts the game.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    New-Item -ItemType Directory -Force build\skip_prompt_obj | Out-Null
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Fo:build\skip_prompt_obj\ /Fe:build\skip_prompt_test.exe tests\skip_prompt.cpp src\smooth_text.cpp /link gdi32.lib user32.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Skip prompt test build failed' }
    & .\build\skip_prompt_test.exe build\prompt-
    if ($LASTEXITCODE) { throw 'Skip prompt test failed' }
}
finally { Pop-Location }
