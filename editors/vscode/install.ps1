# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.
<#
Installs the NodeLang VS Code extension on Windows (twin of install.sh):
  1. npm ci and compile;
  2. builds the nodelang CLI (CMake + the Visual Studio C++ toolset) into Saved\NodeLang\bin of the Unreal project that
     holds this folder, else into bin\ of the installed extension;
  3. copies the extension (no symlink) into %USERPROFILE%\.vscode\extensions\razielsun.nodelang-vscode-<version>.
Dialect extensions run this script first.
Run from anywhere: powershell -ExecutionPolicy Bypass -File editors\vscode\install.ps1
  -ExtensionsDir <dir>   install somewhere else (e.g. code-insiders, or a test folder)
  -SkipCli               do not build the nodelang CLI
Exit: 0 ok, 2 missing tool or failed step. Restart VS Code (or "Developer: Reload Window") afterwards.
#>
param([string] $ExtensionsDir = '', [switch] $SkipCli)
$ErrorActionPreference = 'Stop'
$Here = $PSScriptRoot
function Fail([string] $Message) { Write-Host "install: $Message" -ForegroundColor Red; exit 2 }

$Dir = $Here
$ProjectRoot = $null
while ($Dir) {
	if (Get-ChildItem -LiteralPath $Dir -Filter *.uproject -File -ErrorAction SilentlyContinue) { $ProjectRoot = $Dir; break }
	$Parent = Split-Path -Parent $Dir
	if (-not $Parent -or $Parent -eq $Dir) { break }
	$Dir = $Parent
}

if (-not (Get-Command npm -ErrorAction SilentlyContinue)) { Fail 'npm not found (install Node.js 18+)' }
Push-Location $Here
try {
	npm ci --no-audit --no-fund | Out-Host
	if ($LASTEXITCODE -ne 0) { Fail 'npm ci failed' }
	npm run compile | Out-Host
	if ($LASTEXITCODE -ne 0) { Fail 'compile failed' }
} finally { Pop-Location }

$Cli = if ($ProjectRoot) { Join-Path $ProjectRoot 'Saved\NodeLang\bin\nodelang.exe' } else { Join-Path $Here 'bin\nodelang.exe' }
if (-not $SkipCli) {
	if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { Fail 'cmake not found (needed for the nodelang CLI; or pass -SkipCli)' }
	$Lib = (Resolve-Path (Join-Path $Here '..\..')).Path
	$Build = Join-Path (Split-Path (Split-Path $Cli)) 'build'
	New-Item -ItemType Directory -Force $Build, (Split-Path $Cli) | Out-Null
	cmake -S $Lib -B $Build -DNODELANG_TOOLS=ON | Out-Null
	if ($LASTEXITCODE -ne 0) { Fail 'cmake configure failed (Visual Studio with the C++ toolset required)' }
	cmake --build $Build --config Release --target nodelang_cli | Out-Null
	if ($LASTEXITCODE -ne 0) { Fail 'nodelang CLI build failed' }
	$Built = Get-ChildItem -Path $Build -Recurse -Filter nodelang_cli.exe | Sort-Object LastWriteTime -Descending | Select-Object -First 1
	if (-not $Built) { Fail 'nodelang_cli.exe not produced' }
	Copy-Item $Built.FullName $Cli -Force
}

$Version = (Get-Content -Raw (Join-Path $Here 'package.json') | ConvertFrom-Json).version
if (-not $ExtensionsDir) { $ExtensionsDir = Join-Path $env:USERPROFILE '.vscode\extensions' }
$Target = Join-Path $ExtensionsDir "razielsun.nodelang-vscode-$Version"
Get-ChildItem -LiteralPath $ExtensionsDir -Directory -Filter 'razielsun.nodelang-vscode-*' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
Get-ChildItem -LiteralPath $ExtensionsDir -Directory -Filter 'local.nodelang-vscode-*' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force  # before the extension had a publisher
New-Item -ItemType Directory -Force $Target | Out-Null
foreach ($Item in 'package.json', 'README.md', 'CHANGELOG.md', 'LICENSE', 'images', 'language-configuration.json', 'THIRD_PARTY_NOTICES.md', 'syntaxes', 'media', 'out') {
	Copy-Item -Recurse -Force (Join-Path $Here $Item) $Target
}
if (-not $ProjectRoot -and (Test-Path $Cli)) { Copy-Item -Recurse -Force (Join-Path $Here 'bin') $Target }
# Runtime dependency of the graph view (layout); dev dependencies stay behind.
New-Item -ItemType Directory -Force (Join-Path $Target 'node_modules') | Out-Null
Copy-Item -Recurse -Force (Join-Path $Here 'node_modules\elkjs') (Join-Path $Target 'node_modules')
Write-Host "installed: $Target"
Write-Host "nodelang:  $(if ($SkipCli) { '(skipped)' } else { $Cli })"
exit 0
