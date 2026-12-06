$ErrorActionPreference = "Stop"
$root = "D:\Freebuff\SH Arcade UWP\SoulbrandtUwp\uwp"

# The package's Publisher is CN=SoulbrandtDev; the signature must use the same subject.
$existing = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq "CN=SoulbrandtDev" } | Select-Object -First 1
if ($existing) {
    $cert = $existing
    Write-Output "reusing certificate $($cert.Thumbprint)"
} else {
    $cert = New-SelfSignedCertificate `
        -Type Custom `
        -Subject "CN=SoulbrandtDev" `
        -KeyUsage DigitalSignature `
        -FriendlyName "Soulbrandt Dev" `
        -CertStoreLocation "Cert:\CurrentUser\My" `
        -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3", "2.5.29.19={text}")
    Write-Output "created certificate $($cert.Thumbprint)"
}

$pwd = ConvertTo-SecureString -String "soulbrandt" -Force -AsPlainText
Export-PfxCertificate -Cert $cert -FilePath "$root\SoulbrandtDev.pfx" -Password $pwd | Out-Null
Export-Certificate -Cert $cert -FilePath "$root\SoulbrandtDev.cer" | Out-Null
Write-Output "pfx: $root\SoulbrandtDev.pfx"
Write-Output "cer: $root\SoulbrandtDev.cer"
