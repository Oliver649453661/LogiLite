$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcDir = Join-Path $root 'src'
$distDir = Join-Path $root 'dist'
$iconPath = Join-Path $root 'assets\LogiLite.ico'
$outExe = Join-Path $distDir 'LogiLite.exe'

$netDir = 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319'
$wpfDir = Join-Path $netDir 'WPF'
$csc = Join-Path $netDir 'csc.exe'
if (-not (Test-Path $csc)) {
  throw "Windows built-in C# compiler not found: $csc"
}

if (-not (Test-Path $iconPath)) {
  Write-Host 'Generating application icon...' -ForegroundColor Cyan
  & (Join-Path $root 'scripts\generate-icon.ps1')
}

New-Item -ItemType Directory -Path $distDir -Force | Out-Null

$sources = Get-ChildItem -Path $srcDir -Filter '*.cs' | Sort-Object Name | ForEach-Object { $_.FullName }
if ($sources.Count -eq 0) { throw "No C# source files found in $srcDir" }

Write-Host "Building LogiLite.exe (WPF + HID++ 2.0, $($sources.Count) source files)..." -ForegroundColor Cyan

$cscArgs = @(
  '/nologo',
  '/utf8output',
  '/warn:4',
  '/target:winexe',
  '/platform:x64',
  '/optimize+',
  '/debug-',
  "/win32icon:$iconPath",
  "/out:$outExe",
  '/reference:System.dll',
  '/reference:System.Core.dll',
  '/reference:System.Drawing.dll',
  '/reference:System.Windows.Forms.dll',
  '/reference:System.Web.Extensions.dll',
  "/reference:$netDir\System.Xaml.dll",
  "/reference:$wpfDir\WindowsBase.dll",
  "/reference:$wpfDir\PresentationCore.dll",
  "/reference:$wpfDir\PresentationFramework.dll"
) + $sources

& $csc @cscArgs
if ($LASTEXITCODE -ne 0) {
  throw "csc.exe failed with exit code $LASTEXITCODE"
}

$fi = Get-Item $outExe
Write-Host ("Build succeeded: {0} ({1:N1} KB)" -f $fi.FullName, ($fi.Length / 1KB)) -ForegroundColor Green
