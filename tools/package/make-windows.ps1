# Makes the installer, the MSI and the portable zip of the installed files in dist, all at the same time.
param([Parameter(Mandatory)][ValidateSet('x64', 'arm64')][string]$Arch)
$ErrorActionPreference = 'Stop'
$root = $PWD.Path
$name = "Perlin-windows-$Arch"
$url = "https://github.com/$env:GITHUB_REPOSITORY"
$run = [long]$env:GITHUB_RUN_NUMBER
New-Item -ItemType Directory -Force pkg | Out-Null

$installer = {
    Set-Location $using:root
    $ErrorActionPreference = 'Stop'
    $PSNativeCommandUseErrorActionPreference = $true
    $iscc = (Get-Command iscc.exe -ErrorAction SilentlyContinue).Source
    if (-not $iscc) { $iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" }
    for ($i = 1; $i -le 3 -and -not (Test-Path $iscc); $i++) {
        try { choco install innosetup -y --no-progress } catch { Start-Sleep (20 * $i) }
    }
    $version = (Get-Content -Raw VERSION).Trim()
    if ($env:PERLIN_UPDATE_CHANNEL -eq 'nightly') { $version += "-nightly.$using:run" }
    & $iscc /Q "/DAppVersion=$version" "/DSourceDir=$PWD\dist" "/DOutputDir=$PWD\pkg" "/DOutputName=$using:name-setup" `
        "/DArch=$using:Arch" "/DAppUrl=$using:url" platforms\windows\perlin.iss
}
$msi = {
    Set-Location $using:root
    $ErrorActionPreference = 'Stop'
    $PSNativeCommandUseErrorActionPreference = $true
    dotnet tool install --global wix --version 5.0.2
    $version = "1.$([math]::Floor($using:run / 65536)).$($using:run % 65536)"
    & "$env:USERPROFILE\.dotnet\tools\wix.exe" build -arch $using:Arch -d "Version=$version" -d "AppUrl=$using:url" `
        -bindpath "dist=$PWD\dist" -bindpath "$PWD\platforms\windows" -o "pkg\$using:name.msi" platforms\windows\perlin.wxs
}
$portable = {
    Set-Location $using:root
    $ErrorActionPreference = 'Stop'
    $PSNativeCommandUseErrorActionPreference = $true
    Copy-Item -Recurse dist portable
    Set-Content -Path portable\portable.txt -Value 'Perlin keeps its settings, worlds and downloads in the data folder beside it while this file is here.'
    Set-Location portable
    7z a -tzip -bso0 "..\pkg\$using:name-portable.zip" .
}
$jobs = $installer, $msi, $portable | ForEach-Object { Start-ThreadJob -ScriptBlock $_ }
$jobs | Receive-Job -Wait
if ($jobs.State -contains 'Failed') { exit 1 }
Get-Item "pkg\$name-setup.exe", "pkg\$name.msi", "pkg\$name-portable.zip"
