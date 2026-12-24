# ============================================================
#  build.ps1 - 构建并打包 UncraftingTable 服务端/客户端模组
#
#  用法：
#      pwsh build.ps1                  # 同时构建 server + client（release）
#      pwsh build.ps1 -Target server   # 只构建专用服务器
#      pwsh build.ps1 -Target client   # 只构建客户端（LeviLauncher）
#      pwsh build.ps1 -Mode debug
#
#  输出：
#      bin\UncraftingTable\               # 最后一次构建的完整模组目录（dll/manifest/packs/lang）
#      dist\UncraftingTable-server-windows-x64.zip
#      dist\UncraftingTable-client-windows-x64.zip
# ============================================================
param(
    [ValidateSet('server', 'client', 'all')][string]$Target = 'all',
    [ValidateSet('release', 'debug')][string]$Mode = 'release'
)

$ErrorActionPreference = 'Continue'

$Root    = $PSScriptRoot
$ModName = 'UncraftingTable'
$BinDir  = Join-Path $Root "bin\$ModName"
$DistDir = Join-Path $Root 'dist'

# 新 shell 可能 PATH 还没刷新：追加（不前置）机器/用户 PATH，让调用者 PATH 优先。
$env:Path = $env:Path + ';' + [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
if ($env:LLVM_PATH -and (Test-Path (Join-Path $env:LLVM_PATH 'bin\clang-cl.exe'))) {
    $env:Path = (Join-Path $env:LLVM_PATH 'bin') + ";$env:Path"
}
if (-not (Get-Command clang-cl -ErrorAction SilentlyContinue)) {
    foreach ($dir in "$env:ProgramFiles\LLVM\bin", "${env:ProgramFiles(x86)}\LLVM\bin") {
        if (Test-Path (Join-Path $dir 'clang-cl.exe')) { $env:Path = "$dir;$env:Path"; break }
    }
}
if (-not (Get-Command xmake -ErrorAction SilentlyContinue)) { throw 'xmake not found on PATH' }
if (-not (Get-Command clang-cl -ErrorAction SilentlyContinue)) { throw 'clang-cl not found on PATH' }

git config --global core.longpaths true | Out-Null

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

function Assemble-Pack {
    Copy-Pack 'behavior'  'behavior_packs' $ModName
    Copy-Pack 'resources' 'resource_packs' $ModName

    $LangDir = Join-Path $Root 'lang'
    if (Test-Path -LiteralPath $LangDir) {
        $DestLang = Join-Path $BinDir 'lang'
        if (Test-Path -LiteralPath $DestLang) { Remove-Item -LiteralPath $DestLang -Recurse -Force }
        Copy-Item -LiteralPath $LangDir -Destination $DestLang -Recurse -Force
        Write-Host 'copied lang'
    }
}

function Package-Target([string]$t) {
    $targetDir = Join-Path $DistDir "UncraftingTable-$t-windows-x64"
    $modDir    = Join-Path $targetDir $ModName
    if (Test-Path -LiteralPath $targetDir) { Remove-Item -LiteralPath $targetDir -Recurse -Force }
    New-Item -ItemType Directory -Path $modDir -Force | Out-Null
    Copy-Item -Path (Join-Path $BinDir '*') -Destination $modDir -Recurse -Force

    Get-ChildItem -LiteralPath $modDir -Filter *.pdb -Recurse -File | Remove-Item -Force

    $zipPath = Join-Path $DistDir "UncraftingTable-$t-windows-x64.zip"
    if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
    $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
    if (-not (Test-Path -LiteralPath $tar)) { throw 'tar.exe not found' }
    & $tar -a -c -f $zipPath -C $targetDir $ModName
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }

    $sizeKB = [math]::Round((Get-Item -LiteralPath $zipPath).Length / 1KB, 1)
    Write-Host ''
    Write-Host ("Pack done: {0} ({1} KB)" -f $zipPath, $sizeKB)
}

Push-Location $Root
try {
    $targets = if ($Target -eq 'all') { @('server', 'client') } else { @($Target) }
    foreach ($t in $targets) {
        Write-Host "==> configuring $t ($Mode)"
        xmake f -y -p windows -a x64 -m $Mode --target_type=$t -o "build/$t"
        if ($LASTEXITCODE) { throw "xmake config failed for $t" }

        Write-Host "==> building $t"
        xmake
        if ($LASTEXITCODE) { throw "build failed for $t" }

        if (-not (Test-Path -LiteralPath (Join-Path $BinDir "$ModName.dll"))) {
            throw "Missing $BinDir\$ModName.dll - build did not produce the mod."
        }
        if (-not (Test-Path -LiteralPath (Join-Path $BinDir 'manifest.json'))) {
            throw "Missing $BinDir\manifest.json - build did not produce the mod."
        }

        Assemble-Pack
        Package-Target $t
    }
} finally {
    Pop-Location
}
