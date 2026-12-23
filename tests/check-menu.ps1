# Requires the Release build's x86 MinHook objects.
$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    # Compile the menu and DirectInput read paths without linking the whole renderer.
    $source=Get-Content -LiteralPath src\input.cpp -Raw
    $head=$source.Substring(0,$source.IndexOf('const char* const kKeyName'))
    $start=$source.IndexOf('constexpr DWORD kMinHoldMs')
    $end=$source.IndexOf('HRESULT CommonGetDeviceData(')
    ($head+$source.Substring($start,$end-$start)+"`n} }") | Set-Content -LiteralPath build\menu-input.inl -Encoding UTF8
    $cmd='call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Isrc /Ibuild\_deps\minhook-src\include /Fo:build\menu_test.obj /Fe:build\menu_test.exe tests\menu.cpp /link /OPT:REF build\a51vr_d3d9.dir\Release\buffer.obj build\a51vr_d3d9.dir\Release\hook.obj build\a51vr_d3d9.dir\Release\trampoline.obj build\a51vr_d3d9.dir\Release\hde32.obj'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'Menu test build failed' }
    & .\build\menu_test.exe '..\Area 51 Game\AREA-51\A51.exe'
    if ($LASTEXITCODE) { throw 'Menu test failed' }
}
finally { Pop-Location }

