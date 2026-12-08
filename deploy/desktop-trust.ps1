# Trust the exact certificate the Debian host serves for basement.local, for this user only.
#
# -user Root is the CurrentUser root store: no administrator needed, and it applies to every process this
# user runs. It trusts those exact bytes and nothing else; the script names the fingerprint it accepts and
# refuses to install anything that does not match the recorded identity.
#
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -File desktop-trust.ps1
$ErrorActionPreference = "Stop"

$recordedSha256 = "2E267A547DC95945326DFD11908D8263FB0001FF1646F6D2F2A853156A9C75E5"
$der = Join-Path $PSScriptRoot "..\data\basement-chat.der"
$der = (Resolve-Path -LiteralPath $der).Path

$sha256 = (Get-FileHash -LiteralPath $der -Algorithm SHA256).Hash
if ($sha256 -ne $recordedSha256) {
    throw "certificate-identity-mismatch: $der is $sha256, the recorded identity is $recordedSha256"
}

certutil -addstore -f -user Root $der | Out-Null
Write-Output "trusted: sha256 $sha256"

$present = Get-ChildItem Cert:\CurrentUser\Root |
    Where-Object { $_.Thumbprint -eq (Get-FileHash -LiteralPath $der -Algorithm SHA1).Hash }
if (-not $present) {
    throw "trust-not-installed: the certificate is not in CurrentUser\Root after certutil"
}
Write-Output ("store subject: " + $present.Subject)
