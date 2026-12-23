# Run the real stereo filters against deterministic synthetic scenes, without a headset.
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul && cl /nologo /EHsc /std:c++17 /O2 /Gy /MT /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /DXR_NO_PROTOTYPES /DXR_USE_PLATFORM_WIN32 /DXR_USE_GRAPHICS_API_D3D11 /Ibuild\_deps\openxr-src\include /Fo:build\world_test.obj /Fe:build\world_test.exe tests\world.cpp /link /OPT:REF d3d11.lib dxgi.lib'
    & $env:ComSpec /d /c $cmd
    if ($LASTEXITCODE) { throw 'World test build failed' }
    # Read just the spawn and world bounds from the campaign's .INFO records.
    # These supply coordinate magnitudes for synthetic geometry stress tests.
    $camp=Resolve-Path -LiteralPath '..\Area 51 Game\AREA-51\LEVELS\CAMPAIGN'
    $samples=foreach ($map in (Get-ChildItem -LiteralPath $camp -Directory)) {
        $dfs=[IO.File]::ReadAllBytes((Join-Path $map.FullName 'LEVEL.DFS'))
        $strings=[BitConverter]::ToInt32($dfs,44)
        $table=[BitConverter]::ToInt32($dfs,36)
        for ($i=0;$i -lt [BitConverter]::ToInt32($dfs,20);++$i) {
            $entry=$table+24*$i
            $ext=$strings+[BitConverter]::ToInt32($dfs,$entry+12)
            if ([Text.Encoding]::ASCII.GetString($dfs,$ext,6).TrimEnd([char]0) -ne '.INFO'){continue}
            $stream=[IO.File]::OpenRead((Join-Path $map.FullName 'LEVEL.000'))
            try {
                $stream.Position=[BitConverter]::ToInt32($dfs,$entry+16)
                $buf=[byte[]]::new([BitConverter]::ToInt32($dfs,$entry+20))
                if ($stream.Read($buf,0,$buf.Length) -ne $buf.Length){ throw "Level info truncated" }
            } finally { $stream.Dispose() }
            $info=[Text.Encoding]::ASCII.GetString($buf)
            $rows=@($info -split '\r?\n' | Where-Object {$_ -match '^\s*[-0-9]'})
            if ($rows.Count -lt 2){throw "No coordinates in $($map.Name)"}
            "$($map.Name) " + ((($rows[1].Trim() -split '\s+')[0..2] + ($rows[0].Trim() -split '\s+')[0..5]) -join ' ')
            break
        }
    }
    $samples | Set-Content -LiteralPath '.\build\world-campaign.txt' -Encoding Ascii
    & .\build\world_test.exe .\build\world-campaign.txt
    if ($LASTEXITCODE) { throw 'World test failed' }
}
finally { Pop-Location }
