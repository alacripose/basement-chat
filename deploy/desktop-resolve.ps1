# Give this desktop a persistent name for the Debian host, using the name the certificate already carries.
#
# Why the hosts file and not a resolver: this machine's resolver does not answer mDNS, so basement.local does
# not exist here even though the host publishes it. The hosts file is read by every Windows process, survives
# a reboot, and is reversed by desktop-revert.ps1. It changes no certificate and no SAN.
#
# Run elevated (the hosts file is owned by the system):
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -File desktop-resolve.ps1
$ErrorActionPreference = "Stop"

$hosts = Join-Path $env:SystemRoot "System32\drivers\etc\hosts"
$marker = "# basement-chat: basement.local -> 192.168.0.15 (deploy/desktop-resolve.ps1)"
$entry = "192.168.0.15`tbasement.local"

$text = Get-Content -LiteralPath $hosts -Raw
if ($text -notmatch [regex]::Escape("basement.local")) {
    Add-Content -LiteralPath $hosts -Value "`r`n$marker`r`n$entry"
    Write-Output "added: $entry"
} else {
    Write-Output "already present: basement.local"
}

$addresses = [System.Net.Dns]::GetHostAddresses("basement.local") | ForEach-Object { $_.IPAddressToString }
Write-Output ("resolves to: " + ($addresses -join ", "))
