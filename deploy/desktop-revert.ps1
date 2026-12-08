# Reverse both desktop changes. Nothing else on this machine is touched.
#
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -File desktop-revert.ps1
$ErrorActionPreference = "Stop"

$hosts = Join-Path $env:SystemRoot "System32\drivers\etc\hosts"
$lines = Get-Content -LiteralPath $hosts
$kept = $lines | Where-Object {
    $_ -notmatch [regex]::Escape("basement.local") -and
    $_ -notmatch [regex]::Escape("basement-chat: basement.local")
}
if ($kept.Count -ne $lines.Count) {
    Set-Content -LiteralPath $hosts -Value $kept -Encoding ASCII
    Write-Output "removed the hosts entry"
} else {
    Write-Output "no hosts entry to remove"
}

$der = Join-Path $PSScriptRoot "..\data\basement-chat.der"
$sha1 = (Get-FileHash -LiteralPath (Resolve-Path -LiteralPath $der).Path -Algorithm SHA1).Hash
$present = Get-ChildItem Cert:\CurrentUser\Root | Where-Object { $_.Thumbprint -eq $sha1 }
if ($present) {
    $present | Remove-Item
    Write-Output "removed the certificate from CurrentUser\Root"
} else {
    Write-Output "no certificate to remove"
}
