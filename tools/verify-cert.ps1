$path = Join-Path $PSScriptRoot "..\data\basement-chat-cert.pem"
$cert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2((Resolve-Path $path))
"subject=$($cert.Subject)"
"sha256=$($cert.GetCertHashString('SHA256'))"
foreach ($ext in $cert.Extensions) {
  if ($ext.Oid.Value -eq '2.5.29.17') { "san=$($ext.Format($true))" }
}
