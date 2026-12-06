# Deploy Soulbrandt.msix to the console through its Device Portal.
# Anonymous read is enough: the portal only wants the CSRF token it hands out with the page.
param(
    [string]$Console = "192.168.0.7:11443",
    [string]$Package = "$PSScriptRoot\uwp\Soulbrandt.msix"
)

[System.Net.ServicePointManager]::ServerCertificateValidationCallback = { $true }
[System.Net.ServicePointManager]::SecurityProtocol = [System.Net.SecurityProtocolType]::Tls12

$base = "https://$Console"
$session = New-Object Microsoft.PowerShell.Commands.WebRequestSession

Write-Host "GET $base/ (csrf)"
$page = Invoke-WebRequest -Uri "$base/" -Method Get -WebSession $session -UseBasicParsing -TimeoutSec 30
$csrf = $page.Headers['CSRF-Token']
if (-not $csrf) { throw "no CSRF token from the portal" }
Write-Host "csrf: $csrf"

$bytes = [System.IO.File]::ReadAllBytes($Package)
Write-Host ("POST packagemanager ({0:N0} bytes)" -f $bytes.Length)
$url = "$base/api/app/packagemanager/package?package=Soulbrandt.msix"
try {
    $resp = Invoke-WebRequest -Uri $url -Method Post -Body $bytes -ContentType "application/octet-stream" `
        -Headers @{ "X-CSRF-Token" = $csrf } -WebSession $session -UseBasicParsing -TimeoutSec 3600
    Write-Host "status: $($resp.StatusCode)"
    Write-Host $resp.Content
} catch {
    Write-Host "FAILED: $($_.Exception.Message)"
    if ($_.Exception.Response) {
        $reader = New-Object System.IO.StreamReader($_.Exception.Response.GetResponseStream())
        Write-Host $reader.ReadToEnd()
    }
    exit 1
}
