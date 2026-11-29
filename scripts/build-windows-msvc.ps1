#Requires -Version 5.1
# Windows x64 build of ForeverViewer (viewer + race benchmark, Vulkan) with the
# MSVC toolchain, staged with the DLLs it needs in <Build>\dist and a zip, plus
# the renderer as DLLs for hosts (import libraries in lib\, headers in include\).
#
#   scripts\build-windows-msvc.ps1 -Deps DIR [-Build DIR] [-Vcpkg DIR] [-Compiler clang-cl|cl] [-Jobs N]
#
# -Deps: the unpacked foreverviewer-msvc-deps.zip of scripts/build-windows-cross.sh
# (Bink-only FFmpeg DLLs with MSVC import libraries, GLM, the authored shader
# compiler). vcpkg (-Vcpkg, default $env:VCPKG_ROOT) provides OpenSSL, zlib,
# libjpeg-turbo, GLFW and pkgconf. Needs Visual Studio 2022 (C++ tools) with
# CMake and Ninja; -Compiler clang-cl (default, the faster build) also needs
# LLVM's clang-cl.
# A compiler cache is used when sccache is on PATH.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Deps,
    [string]$Build = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build-msvc'),
    [string]$Vcpkg = $env:VCPKG_ROOT,
    [ValidateSet('clang-cl', 'cl')][string]$Compiler = 'clang-cl',
    [int]$Jobs = [Environment]::ProcessorCount
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Targets = @('foreverviewer', 'foreverviewer-race-benchmark')
# The renderer as DLLs for hosts: render-only, and with race playback.
$Libraries = @('foreverviewer_render', 'foreverviewer_race')

function Invoke-Checked([string]$File, [string[]]$Arguments) {
    # Native tools write progress to stderr; only the exit code decides.
    $ErrorActionPreference = 'Continue'
    & $File @Arguments 2>&1 | ForEach-Object { "$_" }
    if ($LASTEXITCODE -ne 0) { throw "$File failed with exit code $LASTEXITCODE" }
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with the C++ x64 tools was not found' }
& "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
if (-not $Vcpkg -or -not (Test-Path "$Vcpkg\vcpkg.exe")) { throw 'vcpkg not found: pass -Vcpkg or set VCPKG_ROOT' }

$installed = Join-Path $Build 'vcpkg-installed'
$env:VCPKG_DISABLE_METRICS = '1'
Invoke-Checked "$Vcpkg\vcpkg.exe" @('install', '--triplet', 'x64-windows', "--x-install-root=$installed",
    'openssl', 'zlib', 'libjpeg-turbo', 'glfw3', 'vulkan-headers', 'vulkan-loader', 'pkgconf')
$triplet = Join-Path $installed 'x64-windows'

$cc = 'cl'
if ($Compiler -eq 'clang-cl') {
    $found = Get-Command clang-cl -ErrorAction SilentlyContinue
    $cc = if ($found) { $found.Source } else { "$env:ProgramFiles\LLVM\bin\clang-cl.exe" }
}
$launcher = @()
if (Get-Command sccache -ErrorAction SilentlyContinue) {
    $launcher = @('-DCMAKE_C_COMPILER_LAUNCHER=sccache', '-DCMAKE_CXX_COMPILER_LAUNCHER=sccache',
        '-DCMAKE_POLICY_DEFAULT_CMP0141=NEW', '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded')
}
$cmakeBuild = Join-Path $Build 'cmake'
Invoke-Checked cmake (@('-S', $Root, '-B', $cmakeBuild, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    "-DCMAKE_C_COMPILER=$cc", "-DCMAKE_CXX_COMPILER=$cc",
    "-DCMAKE_PREFIX_PATH=$triplet;$Deps", "-DCMAKE_INCLUDE_PATH=$Deps\include",
    "-DPKG_CONFIG_EXECUTABLE=$triplet\tools\pkgconf\pkgconf.exe",
    "-DFOREVERVIEWER_VKD3D_PREBUILT=$Deps\vkd3d",
    '-DFOREVERVALIDATOR_BUILD_CLI=OFF', '-DFOREVERVALIDATOR_BUILD_TESTS=OFF',
    '-DFOREVERVALIDATOR_BUILD_BENCHMARKS=ON', '-DFOREVERVALIDATOR_ENABLE_CUDA=OFF',
    '-DFOREVERVIEWER_SHARED=ON') + $launcher)
Invoke-Checked cmake (@('--build', $cmakeBuild, '--parallel', "$Jobs", '--target') + $Targets +
    ($Libraries | ForEach-Object { "${_}_shared" }))

# Stage the executables, every DLL they import that Windows lacks (searched in
# vcpkg's and -Deps' bin folders), and the C++ runtime app-local. The Vulkan
# loader comes with the GPU driver and is never bundled.
$dist = Join-Path $Build 'dist'
Remove-Item -Recurse -Force $dist -ErrorAction SilentlyContinue
New-Item -ItemType Directory $dist | Out-Null
$search = @("$triplet\bin", "$Deps\bin", "$Deps\vkd3d\build\.libs")
$queue = [Collections.Generic.Queue[string]]::new()
foreach ($t in $Targets) { Copy-Item "$cmakeBuild\$t.exe" $dist; $queue.Enqueue("$dist\$t.exe") }
New-Item -ItemType Directory "$dist\lib", "$dist\include" | Out-Null
foreach ($l in $Libraries) {
    Copy-Item "$cmakeBuild\$l.dll" $dist; $queue.Enqueue("$dist\$l.dll")
    Copy-Item "$cmakeBuild\import\$l.lib" "$dist\lib\"
}
Copy-Item -Recurse "$Root\include\foreverviewer" "$dist\include\"
Get-ChildItem "$env:VCToolsRedistDir\x64\Microsoft.VC143.CRT\*.dll" |
    Where-Object { $_.Name -match '^(msvcp140|vcruntime140|vcruntime140_1)\.dll$' } | Copy-Item -Destination $dist
$missing = @()
while ($queue.Count -gt 0) {
    $file = $queue.Dequeue()
    $names = dumpbin /nologo /dependents $file | Where-Object { $_ -match '^\s+\S+\.dll\s*$' } | ForEach-Object { $_.Trim() }
    foreach ($n in $names) {
        if ((Test-Path "$dist\$n") -or $n -eq 'vulkan-1.dll') { continue }
        $found = $search | ForEach-Object { Join-Path $_ $n } | Where-Object { Test-Path $_ } | Select-Object -First 1
        if ($found) { Copy-Item $found $dist; $queue.Enqueue("$dist\$n") }
        elseif (-not (Test-Path "$env:SystemRoot\System32\$n") -and $n -notmatch '^(api|ext)-ms-') { $missing += "$n ($(Split-Path -Leaf $file))" }
    }
}
if ($missing) { throw "Imported DLLs not found: $($missing -join ', ')" }
New-Item -ItemType Directory "$dist\licenses" | Out-Null
Copy-Item "$Deps\licenses\*" "$dist\licenses\"
Get-ChildItem "$triplet\share" -Directory | ForEach-Object {
    if (Test-Path "$($_.FullName)\copyright") { Copy-Item "$($_.FullName)\copyright" "$dist\licenses\$($_.Name).txt" }
}
$zip = Join-Path $Build 'foreverviewer-windows-x64-msvc.zip'
Remove-Item $zip -ErrorAction SilentlyContinue
Compress-Archive -Path "$dist\*" -DestinationPath $zip
Get-ChildItem $dist -Recurse -File |
    ForEach-Object { '{0,-48} {1,12:n0}' -f $_.FullName.Substring($dist.Length + 1), $_.Length }
"Package: $zip"
