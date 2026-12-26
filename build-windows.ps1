# Builds only. Never installs the plugin, edits OBS or changes Windows settings.
# Run on Windows x64 with Visual Studio 2022 C++ and Windows SDK 10.0.22621,
# CMake 3.30.5 or later, Git, and internet access, or use the included CI workflow.
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$Root = $PSScriptRoot
$TemplateRevision = '3e7d7ac3b5342cd7d9b88890b9c70b472d1520fc'
$TemplateUrl = 'https://github.com/obsproject/obs-plugintemplate.git'
$Work = Join-Path $Root '.build'
$Template = Join-Path $Work 'obs-template'
$Plugin = 'millenn1um-preview-optimizer'
$Output = Join-Path $Root 'dist'

function Invoke-Checked {
    param([string]$Program, [string[]]$Arguments)
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Program failed with exit code $LASTEXITCODE."
    }
}

if ($env:OS -ne 'Windows_NT') {
    throw 'This prototype builds for Windows x64 only.'
}
Get-Command git, cmake -ErrorAction Stop | Out-Null
New-Item -ItemType Directory -Force -Path $Work | Out-Null

# A separate local build directory; no existing OBS files are touched.
if (!(Test-Path (Join-Path $Template '.git'))) {
    if (Test-Path $Template) { throw "Non-Git directory exists: $Template" }
    Invoke-Checked git @('init', $Template)
    Invoke-Checked git @('-C', $Template, 'remote', 'add', 'origin', $TemplateUrl)
    Invoke-Checked git @('-C', $Template, 'fetch', '--depth=1', 'origin', $TemplateRevision)
    Invoke-Checked git @('-C', $Template, 'checkout', '--detach', 'FETCH_HEAD')
}
$ActualRevision = (& git -C $Template rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $ActualRevision -ne $TemplateRevision) {
    throw "Unexpected template revision. Use a fresh .build folder."
}

# Recover the original pinned CMake file to keep the overlay repeatable.
$BaseCmake = (& git -C $Template show "HEAD:CMakeLists.txt") -join "`n"
if ($LASTEXITCODE -ne 0) { throw 'Reading pinned template CMakeLists failed.' }
$OldLine = 'target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/plugin-main.c)'
$NewLine = @'
target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/plugin-main.cpp src/preview_core.hpp)
target_compile_features(${CMAKE_PROJECT_NAME} PRIVATE cxx_std_17)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
  target_compile_options(${CMAKE_PROJECT_NAME} PRIVATE /utf-8)
endif()
'@
if (!$BaseCmake.Contains($OldLine)) { throw 'Pinned template layout not recognized.' }
$NewCmake = $BaseCmake.Replace($OldLine, $NewLine)
[IO.File]::WriteAllText((Join-Path $Template 'CMakeLists.txt'), $NewCmake, [Text.UTF8Encoding]::new($false))

$BaseSpec = ((& git -C $Template show "HEAD:buildspec.json") -join "`n") | ConvertFrom-Json
if ($LASTEXITCODE -ne 0) { throw 'Reading pinned buildspec failed.' }
$BaseSpec.name = $Plugin
$BaseSpec.displayName = 'Millenn1um Preview Optimizer'
$BaseSpec.version = '0.2.1'
$BaseSpec.author = 'Millenn1um'
$BaseSpec.website = 'https://github.com/Millenn1um'
$BaseSpec.email = ''
[IO.File]::WriteAllText((Join-Path $Template 'buildspec.json'), ($BaseSpec | ConvertTo-Json -Depth 20), [Text.UTF8Encoding]::new($false))
Copy-Item (Join-Path $Root 'src\plugin-main.cpp') (Join-Path $Template 'src\plugin-main.cpp') -Force
Copy-Item (Join-Path $Root 'src\preview_core.hpp') (Join-Path $Template 'src\preview_core.hpp') -Force
Copy-Item (Join-Path $Root 'LICENSE') (Join-Path $Template 'LICENSE') -Force

Push-Location $Template
try {
    Invoke-Checked cmake @('--preset', 'windows-x64', '-DENABLE_FRONTEND_API=ON', '-DENABLE_QT=ON')
    Invoke-Checked cmake @('--build', '--preset', 'windows-x64', '--parallel', '2')
}
finally {
    Pop-Location
}

$Built = Join-Path $Template "build_x64\rundir\RelWithDebInfo\$Plugin.dll"
if (!(Test-Path $Built)) { throw "Expected build output not found: $Built" }
New-Item -ItemType Directory -Force -Path (Join-Path $Output 'obs-plugins\64bit') | Out-Null
Copy-Item $Built (Join-Path $Output "obs-plugins\64bit\$Plugin.dll") -Force
Copy-Item (Join-Path $Root 'INSTALL-BG.md') (Join-Path $Output 'INSTALL-BG.md') -Force
Copy-Item (Join-Path $Root 'LICENSE') (Join-Path $Output 'LICENSE') -Force
# Keep the plugin's corresponding source available alongside the binary.
New-Item -ItemType Directory -Force -Path (Join-Path $Output 'source\src') | Out-Null
Copy-Item (Join-Path $Root 'src\*') (Join-Path $Output 'source\src') -Force
Copy-Item (Join-Path $Root 'build-windows.ps1') (Join-Path $Output 'source\build-windows.ps1') -Force
Copy-Item (Join-Path $Root 'LICENSE') (Join-Path $Output 'source\LICENSE') -Force
Copy-Item (Join-Path $Root 'INSTALL-BG.md') (Join-Path $Output 'source\INSTALL-BG.md') -Force
Get-FileHash (Join-Path $Output "obs-plugins\64bit\$Plugin.dll") -Algorithm SHA256 |
    Format-List
Write-Host "Build completed: $Output"
Write-Host 'No installation performed.'
