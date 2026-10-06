#Requires -Version 7.5
param([ValidateSet('Initialize', 'Check')][string]$Action = 'Check')
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$projectRoot = Split-Path -Parent $PSScriptRoot
$policy = Get-Content -LiteralPath (Join-Path $projectRoot 'shared/signing-policy.json') -Raw | ConvertFrom-Json
$localFile = Join-Path $projectRoot 'build/local/signing-identity.json'
$identityFile = Join-Path $projectRoot 'docs/signing/development-identity.json'
$cerFile = Join-Path $projectRoot 'docs/signing/development.cer'

function Get-Digest([byte[]]$Bytes) {
    return [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($Bytes)).ToLowerInvariant()
}
function Write-Json([string]$Path, $Value) {
    [IO.Directory]::CreateDirectory((Split-Path -Parent $Path)) | Out-Null
    $temporary = $Path + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'
    try {
        $json = ($Value | ConvertTo-Json -Depth 8).Replace("`r`n", "`n") + "`n"
        [IO.File]::WriteAllText($temporary, $json, [Text.UTF8Encoding]::new($false))
        [IO.File]::Move($temporary, $Path, $true)
    } finally {
        if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
    }
}
if ($policy.schema -cne 'aime.v2.signing-policy.v1' -or
    $policy.policy_id -cne 'aime.v2.development-authenticode.v1' -or
    $policy.certificate_store -cne 'CurrentUser/My' -or
    $policy.certificate_subject -cne 'CN=AIMe v2 Development Signing' -or
    $policy.key_provider -cne 'Microsoft Software Key Storage Provider' -or
    $policy.key_algorithm -cne 'RSA' -or $policy.key_bits -ne 3072 -or
    $policy.key_export_policy -cne 'NonExportable' -or $policy.validity_years -ne 2 -or
    $policy.certificate_hash_algorithm -cne 'SHA256' -or
    $policy.code_signing_eku -cne '1.3.6.1.5.5.7.3.3' -or
    $policy.public_identity -cne 'licenses/signing/development-identity.json' -or
    $policy.public_certificate -cne 'licenses/signing/development.cer') {
    throw 'SIGNING_POLICY'
}
$saved = if (Test-Path -LiteralPath $localFile) { Get-Content -LiteralPath $localFile -Raw | ConvertFrom-Json } else { $null }
$published = if (Test-Path -LiteralPath $identityFile) { Get-Content -LiteralPath $identityFile -Raw | ConvertFrom-Json -DateKind String } else { $null }
if ($Action -eq 'Check' -and ($null -eq $saved -or $null -eq $published)) {
    throw 'SIGNING_IDENTITY_NOT_INITIALIZED'
}
if ($null -ne $saved -and ($saved.schema -cne 'aime.v2.local-signing-identity.v1' -or
    $saved.certificate_store -cne $policy.certificate_store -or $saved.policy_id -cne $policy.policy_id)) {
    throw 'SIGNING_LOCAL_POLICY'
}
$pin = if ($null -ne $saved) { $saved.thumbprint } elseif ($null -ne $published) { $published.thumbprint } else { $null }
if ($null -ne $pin) {
    if ($pin -cnotmatch '^[A-F0-9]{40}$') { throw 'SIGNING_THUMBPRINT' }
    $certificate = Get-Item -LiteralPath "Cert:\CurrentUser\My\$pin"
} else {
    $existing = @(Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -ceq $policy.certificate_subject })
    if ($existing.Count -gt 1) { throw 'SIGNING_AMBIGUOUS_IDENTITY' }
    if ($existing.Count -eq 1) { $certificate = $existing[0] } else {
        # Creation is restricted to this explicitly requested Initialize action.
        $certificate = New-SelfSignedCertificate -Type CodeSigningCert -Subject $policy.certificate_subject `
            -FriendlyName 'AIMe v2 development signing' -CertStoreLocation 'Cert:\CurrentUser\My' `
            -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 `
            -Provider $policy.key_provider -KeyExportPolicy NonExportable -NotAfter (Get-Date).AddYears(2)
    }
}
if ($certificate.Subject -cne $policy.certificate_subject -or -not $certificate.HasPrivateKey -or
    $certificate.NotBefore.ToUniversalTime() -gt [DateTime]::UtcNow -or
    $certificate.NotAfter.ToUniversalTime() -le [DateTime]::UtcNow -or
    ($certificate.NotAfter - $certificate.NotBefore).TotalDays -gt 733 -or
    $certificate.SignatureAlgorithm.Value -cne '1.2.840.113549.1.1.11') { throw 'SIGNING_CERTIFICATE_POLICY' }
$ekus = @($certificate.EnhancedKeyUsageList | ForEach-Object { $_.ObjectId })
if ($ekus.Count -ne 1 -or $ekus[0] -cne $policy.code_signing_eku) { throw 'SIGNING_EKU' }
$rsa = [Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($certificate)
try {
    if ($rsa -isnot [Security.Cryptography.RSACng] -or $rsa.KeySize -ne $policy.key_bits -or
        $rsa.Key.Provider.Provider -cne $policy.key_provider -or $rsa.Key.IsMachineKey -or
        $rsa.Key.ExportPolicy -ne [Security.Cryptography.CngExportPolicies]::None) { throw 'SIGNING_PRIVATE_KEY_POLICY' }
    $spki = Get-Digest $rsa.ExportSubjectPublicKeyInfo()
} finally { if ($null -ne $rsa) { $rsa.Dispose() } }
$identity = [ordered]@{
    schema = 'aime.v2.public-signing-identity.v1'; policy_id = $policy.policy_id
    subject = $certificate.Subject; thumbprint = $certificate.Thumbprint
    certificate_der_sha256 = Get-Digest $certificate.RawData
    subject_public_key_info_sha256 = $spki; code_signing_eku = $policy.code_signing_eku
    not_before_utc = $certificate.NotBefore.ToUniversalTime().ToString('o')
    not_after_utc = $certificate.NotAfter.ToUniversalTime().ToString('o')
    key_algorithm = 'RSA'; key_bits = 3072; previous_subject_public_key_info_sha256 = @()
}
if ($null -ne $published) {
    foreach ($name in $identity.Keys) {
        if (($identity[$name] | ConvertTo-Json -Compress) -cne ($published.$name | ConvertTo-Json -Compress)) {
            throw "SIGNING_PUBLIC_PIN: $name"
        }
    }
}
if ($null -ne $saved -and ($saved.certificate_der_sha256 -cne $identity.certificate_der_sha256 -or
    $saved.subject_public_key_info_sha256 -cne $spki)) { throw 'SIGNING_LOCAL_PIN' }
if (Test-Path -LiteralPath $cerFile) {
    if ((Get-Digest ([IO.File]::ReadAllBytes($cerFile))) -cne $identity.certificate_der_sha256) { throw 'SIGNING_PUBLIC_CER' }
} elseif ($Action -eq 'Check') { throw 'SIGNING_PUBLIC_CER_MISSING' }
if ($Action -eq 'Initialize') {
    Write-Json $localFile ([ordered]@{schema='aime.v2.local-signing-identity.v1'; policy_id=$policy.policy_id
        certificate_store=$policy.certificate_store; thumbprint=$certificate.Thumbprint
        certificate_der_sha256=$identity.certificate_der_sha256; subject_public_key_info_sha256=$spki})
    Write-Json $identityFile $identity
    [IO.File]::WriteAllBytes($cerFile, $certificate.RawData)
}
# No Root/TrustedPublisher import is performed; controlled trust is an A32 environment step.
@{result='passed'; identity=$identity; certificate_store=$policy.certificate_store
  key_provider=$policy.key_provider; key_export_policy='NonExportable'; private_key_available=$true
  controlled_trust='not-configured-by-this-command'} | ConvertTo-Json -Depth 8
