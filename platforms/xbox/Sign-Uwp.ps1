[CmdletBinding()]
param(
    [string]$SdkVersion = '10.0.22621.0',
    [string]$OutputDir = '',
    [string]$CertificateThumbprint = ''
)
$ErrorActionPreference = 'Stop'
if (!$OutputDir) { $OutputDir = Join-Path $PSScriptRoot '..\..\dist\uwp' }
$appx = Join-Path $OutputDir 'Perlin-xbox-x64.appx'
$sign = Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\bin\$SdkVersion\x64\signtool.exe"
if (!(Test-Path -LiteralPath $appx) -or !(Test-Path -LiteralPath $sign)) { throw 'AppX or SDK SignTool not found.' }
function Check([string]$name) { if ($LASTEXITCODE -ne 0) { throw "$name failed ($LASTEXITCODE)" } }
$cert = $null
if ($env:PERLIN_UWP_PFX_BASE64) {
    $pfx = Join-Path $env:TEMP ('perlin-uwp-' + [Guid]::NewGuid().ToString('N') + '.pfx')
    try {
        [IO.File]::WriteAllBytes($pfx,[Convert]::FromBase64String($env:PERLIN_UWP_PFX_BASE64))
        $pw = ConvertTo-SecureString $env:PERLIN_UWP_PFX_PASSWORD -AsPlainText -Force
        $cert = Import-PfxCertificate -FilePath $pfx -CertStoreLocation Cert:\CurrentUser\My -Password $pw | Where-Object HasPrivateKey | Select-Object -First 1
    } finally { Remove-Item -LiteralPath $pfx -Force -ErrorAction SilentlyContinue }
} elseif ($CertificateThumbprint) {
    $cert = Get-Item "Cert:\CurrentUser\My\$CertificateThumbprint"
} else {
    $cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq 'CN=PerlinXboxDev' -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date).AddDays(7) -and ($_.EnhancedKeyUsageList.ObjectId -contains '1.3.6.1.5.5.7.3.3') } | Select-Object -First 1
    if (!$cert) { $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=PerlinXboxDev' -CertStoreLocation Cert:\CurrentUser\My -KeyExportPolicy NonExportable -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(1) }
    Write-Warning 'Local development signing; configure a persistent PFX for consistent CI upgrades.'
}
if (!$cert -or !$cert.HasPrivateKey -or $cert.Subject -ne 'CN=PerlinXboxDev' -or $cert.NotAfter -le (Get-Date)) { throw 'Signing certificate must have subject CN=PerlinXboxDev, a private key, and be valid.' }
& $sign sign /fd SHA256 /s My /sha1 $cert.Thumbprint $appx
Check 'AppX signing'
Export-Certificate -Cert $cert -FilePath (Join-Path $OutputDir 'PerlinXboxDev.cer') | Out-Null
$info = Join-Path $OutputDir 'build-info.txt'
Add-Content -LiteralPath $info -Value "Signed with certificate: $($cert.Thumbprint)"
