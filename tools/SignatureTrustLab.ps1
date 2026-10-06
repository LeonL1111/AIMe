#Requires -Version 5.1
param([Parameter(Mandatory)][string]$Directory, [Parameter(Mandatory)][string]$SignTool,
    [Parameter(Mandatory)][string]$ExpectedThumbprint, [switch]$AllowInteractiveTrust)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$Directory=[IO.Path]::GetFullPath($Directory)
if (-not [IO.Path]::IsPathRooted($Directory) -or $ExpectedThumbprint -cnotmatch '^[A-F0-9]{40}$') { throw 'SIGNATURE_LAB_INPUT' }
if (-not $AllowInteractiveTrust) {
 throw 'SIGNATURE_LAB_INTERACTIVE_TRUST_REQUIRED: Windows can request confirmation when adding/removing a root certificate. Use a dedicated attended lab session.'
}
Add-Type -TypeDefinition @"
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
public static class AIMeCredentialProcess {
 [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct SI {
  public int cb; public string reserved, desktop, title; public int x,y,xSize,ySize,xChars,yChars,fill,flags;
  public short show, reservedBytes; public IntPtr reservedPointer, input, output, error;
 }
 [StructLayout(LayoutKind.Sequential)] struct PI { public IntPtr process, thread; public uint pid, tid; }
 [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool CreateProcessWithLogonW(
  string user,string domain,string password,uint logon,string app,StringBuilder args,uint flags,IntPtr env,string cwd,ref SI si,out PI pi);
 [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr handle,uint ms);
 [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetExitCodeProcess(IntPtr handle,out uint code);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
 public static uint Run(string user,string domain,string password,string app,string args,string cwd) {
  SI si=new SI(); si.cb=Marshal.SizeOf(typeof(SI)); PI pi;
  if (!CreateProcessWithLogonW(user,domain,password,1,app,new StringBuilder(args),0x08000000,IntPtr.Zero,cwd,ref si,out pi))
   throw new Win32Exception(Marshal.GetLastWin32Error());
  CloseHandle(pi.thread);
  try {
   uint wait=WaitForSingleObject(pi.process,60000);
   if (wait==258) {
    uint alive; if (!GetExitCodeProcess(pi.process,out alive)) throw new Win32Exception(Marshal.GetLastWin32Error());
    if (alive==259) {
     using (var kill=System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(
      System.IO.Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.System),"taskkill.exe"),
      "/PID "+pi.pid+" /T /F") {UseShellExecute=false,CreateNoWindow=true})) {kill.WaitForExit(10000);}
    }
    WaitForSingleObject(pi.process,10000); throw new TimeoutException("SIGNATURE_LAB_NATIVE_TIMEOUT");
   }
   if (wait!=0) throw new Win32Exception(Marshal.GetLastWin32Error());
   uint code; if (!GetExitCodeProcess(pi.process,out code)) throw new Win32Exception(Marshal.GetLastWin32Error());
   return code;
  } finally {CloseHandle(pi.process);}
 }
}
"@
function Save-Json($Value) {
 [IO.File]::WriteAllText((Join-Path $Directory 'trust-result.json'),
  ($Value|ConvertTo-Json -Depth 10).Replace("`r`n","`n")+"`n",[Text.UTF8Encoding]::new($false))
}
function Quote([string]$Value) {
 if ($Value -match '["&|<>^%!\r\n]') {throw 'SIGNATURE_LAB_COMMAND_ARGUMENT'}
 return '"'+$Value+'"'
}
function Native([string]$Executable, [string[]]$Arguments, [string]$Label) {
 $log=Join-Path $Directory ($Label+'.log')
 $command=(Quote $Executable)+' '+(($Arguments|ForEach-Object {Quote $_})-join ' ')+' > '+(Quote $log)+' 2>&1'
 $cmd=Join-Path $env:SystemRoot 'System32/cmd.exe'
 $line=(Quote $cmd)+' /d /s /c "'+$command+'"'
 $code=[AIMeCredentialProcess]::Run($user.Name,$env:COMPUTERNAME,$credential.GetNetworkCredential().Password,$cmd,$line,$Directory)
 return @{exit_code=[long]$code;log=[IO.Path]::GetFileName($log)}
}
function Verify([string]$Name,[string]$Phase) {
 $entry=Native $SignTool @('verify','/pa','/all','/v','/tw','/debug',(Join-Path $Directory $Name)) ($Phase+'-'+$Name.Replace('/','-'))
 $entry.file=$Name; $entry.file_sha256=(Get-FileHash -LiteralPath (Join-Path $Directory $Name) -Algorithm SHA256).Hash.ToLowerInvariant()
 return $entry
}
$name='AIMeSig'+[Guid]::NewGuid().ToString('N').Substring(0,12)
$bytes=[byte[]]::new(24); $random=[Security.Cryptography.RandomNumberGenerator]::Create();$random.GetBytes($bytes);$random.Dispose()
$password=ConvertTo-SecureString ('A!m9'+[Convert]::ToBase64String($bytes)) -AsPlaintext -Force
$user=$null;$credential=$null;$imported=$false
$certutil=Join-Path $env:SystemRoot 'System32/certutil.exe'
$acl=Get-Acl -LiteralPath $Directory
$originalDacl=$acl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
$result=@{schema='aime.v2.signature-trust-lab.v1';result='in-progress';user_name=$name;account_created=$false
 account_removed=$false;profile_removed=$false;root_imported=$false;root_restored=$false;directory_dacl_restored=$false
 environment='fresh standard Windows account on development host';clean=@();controlled=@();negative=@();cleanup_errors=@()
 os_version=[Environment]::OSVersion.Version.ToString();signtool_sha256=(Get-FileHash -LiteralPath $SignTool -Algorithm SHA256).Hash.ToLowerInvariant()}
Save-Json $result
try {
 if ($null -ne (Get-LocalUser -Name $name -ErrorAction SilentlyContinue)) {throw 'SIGNATURE_LAB_ACCOUNT_EXISTS'}
 $user=New-LocalUser -Name $name -Password $password -Description 'AIMe isolated Authenticode verification'
 $result.account_created=$true;$result.user_sid=$user.SID.Value;Save-Json $result
 Add-LocalGroupMember -SID ([Security.Principal.SecurityIdentifier]::new('S-1-5-32-545')) -Member $user
 $rule=[Security.AccessControl.FileSystemAccessRule]::new($user.SID,'Modify','ContainerInherit,ObjectInherit','None','Allow')
 $acl.AddAccessRule($rule);Set-Acl -LiteralPath $Directory -AclObject $acl
 $credential=[Management.Automation.PSCredential]::new($env:COMPUTERNAME+'\'+$name,$password)
 $who=Native (Join-Path $env:SystemRoot 'System32/whoami.exe') @('/user','/fo','csv','/nh') 'user-identity'
 if ($who.exit_code -ne 0 -or (Get-Content -LiteralPath (Join-Path $Directory $who.log) -Raw) -notmatch [regex]::Escape($user.SID.Value)) {throw 'SIGNATURE_LAB_USER'}
 $groups=Native (Join-Path $env:SystemRoot 'System32/whoami.exe') @('/groups','/fo','csv','/nh') 'user-groups'
 if ($groups.exit_code -ne 0 -or (Get-Content -LiteralPath (Join-Path $Directory $groups.log) -Raw) -match 'S-1-5-32-544') {throw 'SIGNATURE_LAB_ADMIN'}
 $result.user_is_admin=$false
 $initial=Native $certutil @('-user','-store','Root',$ExpectedThumbprint) 'root-before'
 if ($initial.exit_code -eq 0 -or (Get-Content -LiteralPath (Join-Path $Directory $initial.log) -Raw) -notmatch '(?i)0x(80092004|80070002)') {throw 'SIGNATURE_LAB_INITIAL_TRUST'}
 foreach($file in @('AIMe.exe','core/AIMeCore.exe')) {
  $entry=Verify $file 'clean'
  $logText=Get-Content -LiteralPath (Join-Path $Directory $entry.log) -Raw
  if ($entry.exit_code -eq 0 -or $logText -notmatch 'Number of errors:\s+1' -or
   $logText -notmatch 'A certificate chain processed, but terminated in a root\s+certificate which is not trusted by the trust provider' -or
   $logText -notmatch [regex]::Escape($ExpectedThumbprint)) {throw 'SIGNATURE_LAB_CLEAN_RESULT'}
  $entry.classification='self-signed-untrusted-root';$result.clean+=$entry
 }
 $cer=Join-Path $Directory 'development.cer'
 $identity=Get-Content -LiteralPath (Join-Path $Directory 'development-identity.json') -Raw|ConvertFrom-Json
 $certificate=[Security.Cryptography.X509Certificates.X509Certificate2]::new([IO.File]::ReadAllBytes($cer))
 try {
  if ($certificate.Thumbprint -cne $ExpectedThumbprint -or $certificate.HasPrivateKey -or
   (Get-FileHash -LiteralPath $cer -Algorithm SHA256).Hash.ToLowerInvariant() -cne $identity.certificate_der_sha256) {throw 'SIGNATURE_LAB_CER_PIN'}
 } finally {$certificate.Dispose()}
 $import=Native $certutil @('-user','-addstore','Root',$cer) 'root-import'
 if ($import.exit_code -ne 0) {throw 'SIGNATURE_LAB_IMPORT'}
 $imported=$true;$result.root_imported=$true;Save-Json $result
 foreach($file in @('AIMe.exe','core/AIMeCore.exe')) {
  $entry=Verify $file 'controlled'
  if ($entry.exit_code -ne 0) {throw 'SIGNATURE_LAB_CONTROLLED_RESULT'}
  $result.controlled+=$entry
 }
 foreach($type in @('unsigned','bad-digest','no-timestamp','wrong-certificate','failed-timestamp')) {
  $file='negative/'+$type+'.exe';$path=Join-Path $Directory $file
  if(-not(Test-Path -LiteralPath $path)){continue}
  $entry=Verify $file 'negative'
  $signature=Get-AuthenticodeSignature -LiteralPath $path
  $rejected=switch($type){
   'unsigned' {$entry.exit_code -ne 0 -and $signature.Status.ToString() -ceq 'NotSigned'}
   'bad-digest' {$entry.exit_code -ne 0 -and $signature.Status.ToString() -ceq 'HashMismatch'}
   'wrong-certificate' {$null -ne $signature.SignerCertificate -and $signature.SignerCertificate.Thumbprint -cne $ExpectedThumbprint}
   default {$null -eq $signature.TimeStamperCertificate}
  }
  if(-not $rejected){throw ('SIGNATURE_LAB_NEGATIVE: '+$type)}
  $entry.rejected=$true;$entry.classification=$type;$result.negative+=$entry
 }
 $result.result='passed'
} catch {$result.result='failed';$result.error=$_.Exception.Message}
finally {
 try {
  if($imported){
   $remove=Native $certutil @('-user','-delstore','Root',$ExpectedThumbprint) 'root-remove'
   if($remove.exit_code -ne 0){throw 'SIGNATURE_LAB_ROOT_REMOVE'}
   $after=Native $certutil @('-user','-store','Root',$ExpectedThumbprint) 'root-after'
   if($after.exit_code -eq 0 -or (Get-Content -LiteralPath (Join-Path $Directory $after.log) -Raw) -notmatch '(?i)0x(80092004|80070002)'){throw 'SIGNATURE_LAB_ROOT_RESTORE'}
   $result.root_restored=$true
  }
 } catch {$result.cleanup_errors+=$_.Exception.Message}
 try {
  if($null -ne $user){
   # A new account can start input-method/console helpers which hold its profile.
   # Scope termination to the exact disposable SID created by this invocation.
   foreach($process in Get-CimInstance Win32_Process){
    try {$owner=Invoke-CimMethod -InputObject $process -MethodName GetOwnerSid -ErrorAction Stop} catch {continue}
    if($owner.ReturnValue -eq 0 -and $owner.Sid -ceq $user.SID.Value){
     $terminated=Invoke-CimMethod -InputObject $process -MethodName Terminate -Arguments @{Reason=[uint32]0} -ErrorAction Stop
     if($terminated.ReturnValue -ne 0 -and $null -ne (Get-CimInstance Win32_Process -Filter ('ProcessId='+$process.ProcessId))){
      throw 'SIGNATURE_LAB_PROFILE_PROCESS_CLEANUP'
     }
    }
   }
   $profile=Get-CimInstance Win32_UserProfile|Where-Object {$_.SID -ceq $user.SID.Value}
   if($null -ne $profile){
    $base=[Environment]::ExpandEnvironmentVariables((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList').ProfilesDirectory)
    $expected=[IO.Path]::Combine($base,$name);$actual=[IO.Path]::GetFullPath($profile.LocalPath)
    if($actual -cne $expected -and -not $actual.StartsWith($expected+'.',[StringComparison]::OrdinalIgnoreCase)){throw 'SIGNATURE_LAB_PROFILE_BOUNDARY'}
    Remove-CimInstance -InputObject $profile
   }
   $result.profile_removed=$null -eq (Get-CimInstance Win32_UserProfile|Where-Object {$_.SID -ceq $user.SID.Value})
   if((Get-LocalUser -Name $name).SID.Value -cne $user.SID.Value){throw 'SIGNATURE_LAB_ACCOUNT_BOUNDARY'}
   Remove-LocalUser -SID $user.SID
   $result.account_removed=$null -eq (Get-LocalUser|Where-Object {$_.SID.Value -ceq $user.SID.Value})
  }
 } catch {$result.cleanup_errors+=$_.Exception.Message}
 try {
  $restore=Get-Acl -LiteralPath $Directory;$restore.SetSecurityDescriptorSddlForm($originalDacl,[Security.AccessControl.AccessControlSections]::Access)
  Set-Acl -LiteralPath $Directory -AclObject $restore;$result.directory_dacl_restored=$true
 } catch {$result.cleanup_errors+=$_.Exception.Message}
 $password.Dispose()
 if($result.cleanup_errors.Count -gt 0){$result.result='failed'}
 Save-Json $result
}
if($result.result -cne 'passed' -or -not $result.account_removed -or -not $result.profile_removed -or -not $result.root_restored){throw 'SIGNATURE_LAB_FAILED'}
$result | ConvertTo-Json -Depth 10
