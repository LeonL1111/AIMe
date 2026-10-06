#Requires -Version 7.5
param([Parameter(Mandatory)][string]$FilePath, [Parameter(Mandatory)][string]$IdentityPath)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.Security.Cryptography.Pkcs
Add-Type -AssemblyName System.Formats.Asn1
function Digest([byte[]]$Bytes) {
    return [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Bytes)).ToLowerInvariant()
}
function Reader([byte[]]$Bytes) {
    return [System.Formats.Asn1.AsnReader]::new([ReadOnlyMemory[byte]]::new($Bytes), [System.Formats.Asn1.AsnEncodingRules]::DER)
}
function Has-Eku($Certificate, [string]$Oid) {
    $extension = @($Certificate.Extensions | Where-Object { $_.Oid.Value -eq '2.5.29.37' })
    return $extension.Count -eq 1 -and $Oid -in @($extension[0].EnhancedKeyUsages | ForEach-Object { $_.Value })
}
$expected = Get-Content -LiteralPath $IdentityPath -Raw | ConvertFrom-Json -DateKind String
if ($expected.schema -cne 'aime.v2.public-signing-identity.v1' -or
    $expected.policy_id -cne 'aime.v2.development-authenticode.v1') { throw 'SIGNATURE_IDENTITY_SCHEMA' }
$file = Get-Item -LiteralPath $FilePath
if ($file.Length -gt 512MB) { throw 'SIGNATURE_PE_SIZE' }
$bytes = [IO.File]::ReadAllBytes($file.FullName)
if ($bytes.Length -lt 256 -or [Text.Encoding]::ASCII.GetString($bytes, 0, 2) -cne 'MZ') { throw 'SIGNATURE_PE_HEADER' }
$pe = [BitConverter]::ToUInt32($bytes, 0x3c)
if ($pe + 24 + 152 -gt $bytes.Length -or
    [BitConverter]::ToUInt32($bytes, $pe) -ne 0x4550 -or
    [BitConverter]::ToUInt16($bytes, $pe + 4) -ne 0x8664 -or
    [BitConverter]::ToUInt16($bytes, $pe + 24) -ne 0x20b) { throw 'SIGNATURE_PE_HEADER' }
$offset = [BitConverter]::ToUInt32($bytes, $pe + 24 + 144)
$size = [BitConverter]::ToUInt32($bytes, $pe + 24 + 148)
if ($offset -eq 0 -or $size -eq 0) { throw 'SIGNATURE_MISSING' }
if ($offset + [long]$size -gt $bytes.Length -or $size -lt 8 -or $offset % 8 -ne 0) { throw 'SIGNATURE_TABLE' }
$length = [BitConverter]::ToUInt32($bytes, $offset)
if ($length -lt 8 -or $length -gt $size -or [BitConverter]::ToUInt16($bytes, $offset + 4) -ne 0x200 -or
    [BitConverter]::ToUInt16($bytes, $offset + 6) -ne 2 -or [Math]::Ceiling($length / 8.0) * 8 -ne $size) {
    throw 'SIGNATURE_TABLE'
}
$encoded = [byte[]]::new($length - 8)
[Array]::Copy($bytes, $offset + 8, $encoded, 0, $encoded.Length)
$cms = [Security.Cryptography.Pkcs.SignedCms]::new()
$cms.Decode($encoded)
$cms.CheckSignature($true)
if ($cms.ContentInfo.ContentType.Value -cne '1.3.6.1.4.1.311.2.1.4' -or $cms.SignerInfos.Count -ne 1) {
    throw 'SIGNATURE_AUTHENTICODE_CONTENT'
}
$signer = $cms.SignerInfos[0]
if ($signer.DigestAlgorithm.Value -cne '2.16.840.1.101.3.4.2.1') { throw 'SIGNATURE_DIGEST_ALGORITHM' }
$certificate = $signer.Certificate
if ($certificate.Thumbprint -cne $expected.thumbprint -or (Digest $certificate.RawData) -cne $expected.certificate_der_sha256) {
    throw 'SIGNATURE_CERTIFICATE_PIN'
}
$rsa = [Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPublicKey($certificate)
try {
    if ($null -eq $rsa -or $rsa.KeySize -ne 3072) { throw 'SIGNATURE_KEY_ALGORITHM' }
    $spki = Digest $rsa.ExportSubjectPublicKeyInfo()
} finally { if ($null -ne $rsa) { $rsa.Dispose() } }
if ($certificate.Thumbprint -cne $expected.thumbprint -or $certificate.Subject -cne $expected.subject -or
    (Digest $certificate.RawData) -cne $expected.certificate_der_sha256 -or
    $spki -cne $expected.subject_public_key_info_sha256 -or -not (Has-Eku $certificate '1.3.6.1.5.5.7.3.3')) {
    throw 'SIGNATURE_CERTIFICATE_PIN'
}
$attributes = @($signer.UnsignedAttributes | Where-Object { $_.Oid.Value -eq '1.3.6.1.4.1.311.3.3.1' })
if ($attributes.Count -ne 1 -or $attributes[0].Values.Count -ne 1) { throw 'SIGNATURE_RFC3161_MISSING' }
$timestamp = [Security.Cryptography.Pkcs.SignedCms]::new()
$timestamp.Decode($attributes[0].Values[0].RawData)
$timestamp.CheckSignature($true)
if ($timestamp.ContentInfo.ContentType.Value -cne '1.2.840.113549.1.9.16.1.4' -or $timestamp.SignerInfos.Count -ne 1 -or
    $timestamp.SignerInfos[0].DigestAlgorithm.Value -cne '2.16.840.1.101.3.4.2.1') {
    throw 'SIGNATURE_RFC3161_CONTENT'
}
$reader = Reader $timestamp.ContentInfo.Content
$sequence = $reader.ReadSequence()
if ($sequence.ReadInteger() -ne 1) { throw 'SIGNATURE_RFC3161_VERSION' }
$timestampPolicy = $sequence.ReadObjectIdentifier()
$imprint = $sequence.ReadSequence()
$algorithm = $imprint.ReadSequence()
if ($algorithm.ReadObjectIdentifier() -cne '2.16.840.1.101.3.4.2.1') { throw 'SIGNATURE_TIMESTAMP_DIGEST' }
if ($algorithm.HasData) { $algorithm.ReadNull() }
$algorithm.ThrowIfNotEmpty()
$hash = $imprint.ReadOctetString()
$imprint.ThrowIfNotEmpty()
if ((Digest $signer.GetSignature()) -cne [Convert]::ToHexString($hash).ToLowerInvariant()) {
    throw 'SIGNATURE_TIMESTAMP_IMPRINT'
}
$serial = $sequence.ReadInteger().ToString()
$time = $sequence.ReadGeneralizedTime().UtcDateTime
$tsa = $timestamp.SignerInfos[0].Certificate
if (-not (Has-Eku $tsa '1.3.6.1.5.5.7.3.8') -or $time -gt [DateTime]::UtcNow.AddMinutes(5) -or
    $time -lt $certificate.NotBefore.ToUniversalTime() -or $time -gt $certificate.NotAfter.ToUniversalTime() -or
    $time -lt $tsa.NotBefore.ToUniversalTime() -or $time -gt $tsa.NotAfter.ToUniversalTime()) { throw 'SIGNATURE_TIMESTAMP_VALIDITY' }
$chain = [Security.Cryptography.X509Certificates.X509Chain]::new()
try {
    $chain.ChainPolicy.ExtraStore.AddRange($timestamp.Certificates)
    $chain.ChainPolicy.VerificationTime = $time.ToLocalTime()
    $chain.ChainPolicy.RevocationMode = [Security.Cryptography.X509Certificates.X509RevocationMode]::Online
    $chain.ChainPolicy.UrlRetrievalTimeout = [TimeSpan]::FromSeconds(10)
    if (-not $chain.Build($tsa)) {
        throw ('SIGNATURE_TIMESTAMP_CHAIN: ' + (($chain.ChainStatus | ForEach-Object { $_.Status.ToString() }) -join ','))
    }
} finally { $chain.Dispose() }
$native = Get-AuthenticodeSignature -LiteralPath $file.FullName
if ($null -eq $native.SignerCertificate -or $native.SignerCertificate.Thumbprint -cne $certificate.Thumbprint -or
    $null -eq $native.TimeStamperCertificate -or $native.TimeStamperCertificate.Thumbprint -cne $tsa.Thumbprint -or
    $native.Status.ToString() -in @('NotSigned', 'HashMismatch', 'NotSupported', 'Incompatible')) {
    throw 'SIGNATURE_NATIVE_CONTENT'
}
@{result='passed'; file_sha256=Digest $bytes; certificate_der_sha256=$expected.certificate_der_sha256
  subject_public_key_info_sha256=$spki; thumbprint=$certificate.Thumbprint; digest_algorithm='SHA256'
  timestamp_protocol='RFC3161'; timestamp_digest_algorithm='SHA256'; timestamp_utc=$time.ToString('o')
  timestamp_policy_oid=$timestampPolicy; timestamp_serial=$serial; timestamp_certificate_sha256=Digest $tsa.RawData
  timestamp_subject=$tsa.Subject; native_status=$native.Status.ToString(); native_message=$native.StatusMessage
  timestamp_chain_valid=$true
  verification_scope='CMS signature, pins, RFC3161 signature/imprint/time and trusted TSA chain; signer trust requires separate controlled and clean environment evidence'} | ConvertTo-Json -Depth 6
