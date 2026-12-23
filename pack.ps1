# ============================================================
#  pack.ps1 - 组装可安装的 LeviLamina 模组目录 + 发布用 zip
#
#  用法（先构建，再打包）：
#      xmake f -c -y -p windows -a x64 -m release --target_type=client
#      xmake
#      powershell -NoProfile -ExecutionPolicy Bypass -File .\pack.ps1
# ============================================================
param(
    [switch]$WithSymbols
)

$ErrorActionPreference = "Stop"

$Root    = $PSScriptRoot
$ModName = "UncraftingTable"
$BinDir  = Join-Path $Root "bin\$ModName"
$DistDir = Join-Path $Root "dist"

if (-not (Test-Path -LiteralPath (Join-Path $BinDir "$ModName.dll"))) {
    throw "Missing $BinDir\$ModName.dll - run xmake first."
}
if (-not (Test-Path -LiteralPath (Join-Path $BinDir "manifest.json"))) {
    throw "Missing $BinDir\manifest.json - run xmake first."
}

function Copy-Pack([string]$srcName, [string]$packRoot, [string]$packName) {
    $src = Join-Path $Root $srcName
    if (-not (Test-Path -LiteralPath $src)) {
        Write-Host "skip $srcName (not found)"
        return
    }
    $dest = Join-Path $BinDir (Join-Path $packRoot $packName)
    if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
    New-Item -ItemType Directory -Path $dest -Force | Out-Null
    Copy-Item -Path (Join-Path $src '*') -Destination $dest -Recurse -Force
    Write-Host "copied $srcName -> $packRoot/$packName"
}

Copy-Pack "behavior"  "behavior_packs" $ModName
Copy-Pack "resources" "resource_packs" $ModName

# lang/ (模组 i18n，LeviLamina 从 <mod_dir>/lang 加载)
$LangDir = Join-Path $Root "lang"
if (Test-Path -LiteralPath $LangDir) {
    $DestLang = Join-Path $BinDir "lang"
    if (Test-Path -LiteralPath $DestLang) { Remove-Item -LiteralPath $DestLang -Recurse -Force }
    Copy-Item -LiteralPath $LangDir -Destination $DestLang -Recurse -Force
    Write-Host "copied lang"
}

$StageDir = Join-Path $DistDir ".stage"
$StageMod = Join-Path $StageDir $ModName
if (Test-Path -LiteralPath $StageDir) { Remove-Item -LiteralPath $StageDir -Recurse -Force }
New-Item -ItemType Directory -Path $StageDir -Force | Out-Null
Copy-Item -LiteralPath $BinDir -Destination $StageMod -Recurse -Force

if (-not $WithSymbols) {
    Get-ChildItem -LiteralPath $StageMod -Filter *.pdb -Recurse -File | Remove-Item -Force
}

if (-not (Test-Path -LiteralPath $DistDir)) {
    New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
}
$zipPath = Join-Path $DistDir "$ModName-client-windows-x64.zip"
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }

$tar = Join-Path $env:SystemRoot "System32\tar.exe"
if (-not (Test-Path -LiteralPath $tar)) { throw "tar.exe not found: $tar" }
& $tar -a -c -f $zipPath -C $StageDir $ModName
if ($LASTEXITCODE -ne 0) { throw "tar failed with exit code $LASTEXITCODE" }

Remove-Item -LiteralPath $StageDir -Recurse -Force

$sizeKB = [math]::Round((Get-Item -LiteralPath $zipPath).Length / 1KB, 1)
Write-Host ""
Write-Host ("Pack done: {0}  ({1} KB)  pdb included: {2}" -f $zipPath, $sizeKB, [bool]$WithSymbols)
