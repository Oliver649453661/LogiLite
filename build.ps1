$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcDir = Join-Path $root 'src'
$distDir = Join-Path $root 'dist'
$objDir = Join-Path $root '.build_obj'
$iconPath = Join-Path $root 'assets\CheCore.ico'
$outExe = Join-Path $distDir 'CheCore.exe'

# Locate MinGW-w64 GCC 14+ (prefers local D:\R\rtools45 static posix toolchain, falls back to PATH)
$toolchainBin = $null
$candidates = @(
  'D:\R\rtools45\x86_64-w64-mingw32.static.posix\bin',
  'C:\rtools45\x86_64-w64-mingw32.static.posix\bin',
  'D:\msys64\ucrt64\bin',
  'D:\msys64\mingw64\bin'
)
foreach ($c in $candidates) {
  if ((Test-Path (Join-Path $c 'g++.exe')) -and (Test-Path (Join-Path $c 'windres.exe'))) {
    $toolchainBin = $c
    break
  }
}
if ($toolchainBin) {
  $env:PATH = "$toolchainBin;$env:PATH"
} else {
  $gppCmd = Get-Command 'g++.exe' -ErrorAction SilentlyContinue
  $wrCmd = Get-Command 'windres.exe' -ErrorAction SilentlyContinue
  if (-not $gppCmd -or -not $wrCmd) {
    throw 'MinGW-w64 g++.exe / windres.exe not found. Expected D:\R\rtools45\x86_64-w64-mingw32.static.posix\bin or PATH.'
  }
}

if (-not (Test-Path $iconPath)) {
  Write-Host 'Generating application icon...' -ForegroundColor Cyan
  & (Join-Path $root 'scripts\generate-icon.ps1')
}

New-Item -ItemType Directory -Path $distDir -Force | Out-Null
New-Item -ItemType Directory -Path $objDir -Force | Out-Null

$sources = Get-ChildItem -Path $srcDir -Filter '*.cpp' | Sort-Object Name | ForEach-Object { $_.FullName }
if ($sources.Count -eq 0) { throw "No C++ source files found in $srcDir" }

Write-Host "Building CheCore.exe (Pure Native C++20 Win32 + Dynamic Direct2D/DirectWrite + Dynamic WMI, $($sources.Count) translation units)..." -ForegroundColor Cyan

# 1. Compile Win32 resources (icon + PerMonitorV2 manifest + version info)
$resRc = Join-Path $srcDir 'resource.rc'
$resObj = Join-Path $objDir 'resource.o'
& windres.exe -I $srcDir $resRc -O coff -o $resObj
if ($LASTEXITCODE -ne 0) {
  throw "windres.exe failed with exit code $LASTEXITCODE"
}

# 2. Compile & link native single-binary executable (Zero heavy DLLs in static IAT!)
$cxxFlags = @(
  '-std=c++20',
  '-O3',
  '-flto=auto',
  '-fno-rtti',
  '-Wall',
  '-Wextra',
  '-Wno-unused-parameter',
  '-Wno-stringop-overread',
  '-DUNICODE',
  '-D_UNICODE',
  '-DNOMINMAX',
  '-DWIN32_LEAN_AND_MEAN',
  '-ffunction-sections',
  '-fdata-sections'
)

$ldFlags = @(
  '-flto=auto',
  '-municode',
  '-mwindows',
  '-static',
  '-Wl,--gc-sections',
  '-s'
)

$sysLibs = @(
  '-lkernel32',
  '-luser32',
  '-lgdi32',
  '-lshell32',
  '-ladvapi32',
  '-lhid',
  '-lsetupapi',
  '-lpsapi'
)

$tmpExe = "$outExe.new"
$allArgs = $cxxFlags + $sources + @($resObj) + $ldFlags + @('-o', $tmpExe) + $sysLibs
& g++.exe @allArgs
if ($LASTEXITCODE -ne 0) {
  Remove-Item -Path $tmpExe -Force -ErrorAction SilentlyContinue
  throw "g++.exe failed with exit code $LASTEXITCODE"
}

$replacedInUse = $false
if (Test-Path $outExe) {
  try {
    Remove-Item -Path $outExe -Force -ErrorAction Stop
  } catch {
    $prevExe = "$outExe.prev"
    Remove-Item -Path $prevExe -Force -ErrorAction SilentlyContinue
    Move-Item -Path $outExe -Destination $prevExe -Force
    $replacedInUse = $true
  }
}
Move-Item -Path $tmpExe -Destination $outExe -Force
Remove-Item -Path $objDir -Recurse -Force -ErrorAction SilentlyContinue

$fi = Get-Item $outExe
Write-Host ("Build succeeded: {0} ({1:N1} KB)" -f $fi.FullName, ($fi.Length / 1KB)) -ForegroundColor Green
if ($replacedInUse) {
  Write-Host 'Note: Previous running instance was moved to CheCore.exe.prev; exit and relaunch CheCore.exe to use the new build.' -ForegroundColor Yellow
}
