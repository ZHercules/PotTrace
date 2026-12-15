# Offline only. No player, installer, settings or footage required.
param([switch]$Hardware)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    $cmake = & "$PSScriptRoot\find-cmake-tool.ps1" -Name cmake
    $ctest = & "$PSScriptRoot\find-cmake-tool.ps1" -Name ctest
    $sdk = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
    $fxc = Get-ChildItem -Path (Join-Path $sdk 'bin\*\x64\fxc.exe') |
        Sort-Object -Property FullName | Select-Object -Last 1 -ExpandProperty FullName
    if (-not $fxc) { throw 'Windows SDK fxc.exe required' }
    & $cmake -S native/PotTrace.Beauty -B out/beauty -G 'Visual Studio 18 2026' -A x64
    if ($LASTEXITCODE) { throw 'Beauty configure failed' }
    & $cmake --build out/beauty --config Release
    if ($LASTEXITCODE) { throw 'Beauty build failed' }
    & $ctest --test-dir out/beauty -C Release --output-on-failure
    if ($LASTEXITCODE) { throw 'Beauty tests failed' }
    if ($Hardware) {
        & .\out\beauty\Release\BeautyTests.exe .\native\PotTrace.Beauty\Beauty.hlsl hardware
        if ($LASTEXITCODE) { throw 'D3D11 hardware test failed' }
    }
    python -m unittest discover -s tests/probes -p 'test_beauty_*.py'
    if ($LASTEXITCODE) { throw 'Calibration tests failed' }
    foreach ($fps in 30, 60) {
        $json = python probes/BeautyProbe/run.py offline --fps $fps
        if ($LASTEXITCODE) { throw "Fixture failed at $fps fps. $json" }
        $result = $json | ConvertFrom-Json
        if (-not $result.fixture_verified -or $result.decoded_frames -ne $fps) {
            throw 'The complete fixture must be independently decoded'
        }
        $folder = Join-Path 'out' $result.case
        foreach ($level in 0, 32, 64, 96) {
            $path = Join-Path $folder "signal-$level.hlsl"
            & $fxc /nologo /T ps_3_0 /E main /WX /Fo "$path.bin" $path
            if ($LASTEXITCODE) { throw 'Calibration shader compilation failed' }
        }
        Write-Output "Verified 1080p $fps fps. Evidence in $folder"
    }
    Write-Output 'Offline only. PotPlayer playback and paused-frame refresh remain unverified.'
} finally {
    Pop-Location
}
