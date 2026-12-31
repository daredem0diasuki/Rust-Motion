param([switch]$Test)
$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$cache = Join-Path $project 'runs/skill-build'
$geode = Join-Path $project 'runs/geode-build'
$env:CARGO_HOME = Join-Path $cache 'cargo'
$env:RUSTUP_HOME = Join-Path $cache 'rustup'
$env:PATH = "$env:CARGO_HOME\bin;$env:PATH"
$build = Join-Path $project 'runs/rust-motion-menu-build'
$env:CARGO_TARGET_DIR = Join-Path $build 'cargo'
$manifest = Join-Path $PSScriptRoot 'Cargo.toml'
if ($Test) {
    & cargo test --offline --locked --manifest-path $manifest
    if ($LASTEXITCODE) { throw 'Rust tests failed' }
}
& cargo build --release --offline --locked --manifest-path $manifest
if ($LASTEXITCODE) { throw 'Rust build failed' }
$cmake = (Select-String -LiteralPath "$geode/build/CMakeCache.txt" -Pattern '^CMAKE_COMMAND:INTERNAL=').Line.Split('=')[1]
& $cmake -S $PSScriptRoot -B $build -G 'Visual Studio 18 2026' -A x64
if ($LASTEXITCODE) { throw 'CMake configure failed' }
& $cmake --build $build --config Release --target RustMotion
if ($LASTEXITCODE) { throw 'Geode build failed' }
& "$geode/cli/geode.exe" package new $PSScriptRoot --binary "$build/Release/local.rust-motion.dll" --output "$build/local.rust-motion.geode"
if ($LASTEXITCODE) { throw 'Geode packaging failed' }
Write-Output "$build/local.rust-motion.geode"
