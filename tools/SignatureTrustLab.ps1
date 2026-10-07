#Requires -Version 5.1
param([Parameter(Mandatory)][string]$Directory, [string]$SignTool,
    [Parameter(Mandatory)][string]$ExpectedThumbprint, [switch]$AllowInteractiveTrust,
    [string]$PackageDirectory, [switch]$ValidatePathsOnly,
    [switch]$FullLocalAcceptance, [string]$CandidateSeal, [string]$PreviousPackageDirectory,
    [string]$PreviousZip, [string]$PowerShell7, [switch]$Recover)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
if($PSVersionTable.PSEdition -ceq 'Desktop') {
 $env:PSModulePath=[IO.Path]::Combine($PSHOME,'Modules')+';'+[IO.Path]::Combine($env:ProgramFiles,'WindowsPowerShell','Modules')
}
Set-StrictMode -Version Latest
if (-not [IO.Path]::IsPathRooted($Directory) -or $ExpectedThumbprint -cnotmatch '^[A-F0-9]{40}$') { throw 'SIGNATURE_LAB_INPUT' }
if (-not $AllowInteractiveTrust -and -not $ValidatePathsOnly -and -not $Recover) {
 throw 'SIGNATURE_LAB_INTERACTIVE_TRUST_REQUIRED: Windows can request confirmation when adding/removing a root certificate. Use a dedicated attended lab session.'
}
if (-not $ValidatePathsOnly -and -not $Recover -and
    -not ([Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
 throw 'SIGNATURE_LAB_ADMINISTRATIVE_SESSION_REQUIRED: Start the attended acceptance session as administrator before creating the temporary standard user.'
}
$Directory=[IO.Path]::GetFullPath($Directory)
$projectRoot=Split-Path -Parent $PSScriptRoot
$packageParent=$null
$separatePayload=-not [string]::IsNullOrEmpty($PackageDirectory)
if ($separatePayload) {
 if (-not [IO.Path]::IsPathRooted($PackageDirectory)) {throw 'SIGNATURE_LAB_PACKAGE_ABSOLUTE'}
 $PackageDirectory=[IO.Path]::GetFullPath($PackageDirectory)
 $projectRoot=Split-Path -Parent $PSScriptRoot
 $python=Join-Path $projectRoot 'shared/runtime/r2/python/python.exe'
 $savedErrorAction=$ErrorActionPreference
 try {
  $ErrorActionPreference='Continue'
  $validation=& $python -I -B -X utf8 (Join-Path $projectRoot 'workspace/tests/CandidateRuntimeChecks.py') `
   --check-lab-paths --package $PackageDirectory --evidence $Directory 2>&1
  $validationCode=$LASTEXITCODE
 } finally {$ErrorActionPreference=$savedErrorAction}
 if ($validationCode -ne 0) {throw ('SIGNATURE_LAB_PATH_BOUNDARY: '+($validation -join "`n"))}
 if ($ValidatePathsOnly -and -not $Recover) { $validation; return }
 if (-not (Test-Path -LiteralPath (Join-Path $PackageDirectory 'release.json') -PathType Leaf)) {throw 'SIGNATURE_LAB_RELEASE_MISSING'}
 $packageParent=Split-Path -Parent $PackageDirectory
 if ($packageParent -eq [IO.Path]::GetPathRoot($packageParent) -or $packageParent -eq $projectRoot -or
     $Directory.StartsWith($packageParent+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) {
  throw 'SIGNATURE_LAB_PARENT_BOUNDARY'
 }
} else {
 $PackageDirectory=$Directory
 if ($ValidatePathsOnly -and -not $Recover) {throw 'SIGNATURE_LAB_PACKAGE_REQUIRED'}
}
function Test-LabDaclEqual([string]$Actual,[string]$Expected) {
 if ($Actual -ceq $Expected) {return $true}
 if ([string]::IsNullOrEmpty($Expected)) {return $false}
 $left=[Security.AccessControl.RawSecurityDescriptor]::new($Actual)
 $right=[Security.AccessControl.RawSecurityDescriptor]::new($Expected)
 # Windows sets this bookkeeping flag when it persists an inheritable DACL; retain every ACE and protection flag.
 foreach($descriptor in @($left,$right)) {
  $descriptor.SetFlags($descriptor.ControlFlags -band (-bnot [Security.AccessControl.ControlFlags]::DiscretionaryAclAutoInherited))
 }
 return $left.GetSddlForm([Security.AccessControl.AccessControlSections]::Access) -ceq $right.GetSddlForm([Security.AccessControl.AccessControlSections]::Access)
}
function Restore-LabAcl([string]$Path,[string]$Original,[string]$Changed) {
 if (-not [IO.Path]::IsPathRooted($Path) -or [string]::IsNullOrEmpty($Original)) {throw 'SIGNATURE_LAB_ACL_BOUNDARY'}
 $acl=Get-Acl -LiteralPath $Path
 $current=$acl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
 if (-not (Test-LabDaclEqual $current $Original)) {
  if (-not (Test-LabDaclEqual $current $Changed)) {throw 'SIGNATURE_LAB_ACL_EXTERNAL_CHANGE'}
  $acl.SetSecurityDescriptorSddlForm($Original,[Security.AccessControl.AccessControlSections]::Access)
  Set-Acl -LiteralPath $Path -AclObject $acl
 }
 if (-not (Test-LabDaclEqual ((Get-Acl -LiteralPath $Path).GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)) $Original)) {
  throw 'SIGNATURE_LAB_ACL_RESTORE'
 }
 return $true
}
function Assert-LabProfileBoundary([string]$Name,[string]$Sid,[string]$Path,[string]$Base) {
 if ($Name -cnotmatch '^AIMeSig[0-9a-f]{12}$' -or $Sid -cnotmatch '^S-1-5-21(?:-[0-9]+){3}-[0-9]+$' `
     -or [long]($Sid.Split('-')[-1]) -lt 1000) {throw 'SIGNATURE_LAB_ACCOUNT_BOUNDARY'}
 if (-not [IO.Path]::IsPathRooted($Path) -or -not [IO.Path]::IsPathRooted($Base) `
     -or $Path -match '(?:^|[\\/])\.{1,2}(?:[\\/]|$)') {throw 'SIGNATURE_LAB_PROFILE_BOUNDARY'}
 $actual=[IO.Path]::GetFullPath($Path);$basePath=[IO.Path]::GetFullPath($Base).TrimEnd([char]'\',[char]'/')
 $leaf=[IO.Path]::GetFileName($actual)
 if ([IO.Path]::GetDirectoryName($actual) -ine $basePath -or
     ($leaf -cne $Name -and -not $leaf.StartsWith($Name+'.',[StringComparison]::Ordinal))) {throw 'SIGNATURE_LAB_PROFILE_BOUNDARY'}
 if ([IO.Directory]::Exists($actual) -and ([IO.File]::GetAttributes($actual) -band [IO.FileAttributes]::ReparsePoint)) {
  throw 'SIGNATURE_LAB_PROFILE_BOUNDARY'
 }
}
function Host-SigningState {
 $rows=@()
 foreach($store in @('Cert:\CurrentUser\My','Cert:\CurrentUser\Root','Cert:\CurrentUser\TrustedPublisher',
                    'Cert:\LocalMachine\My','Cert:\LocalMachine\Root','Cert:\LocalMachine\TrustedPublisher')) {
  $certificates=@(Get-ChildItem -LiteralPath $store -ErrorAction Stop | Where-Object {$_.Thumbprint -ceq $ExpectedThumbprint})
  if ($certificates.Count -gt 1) {throw 'SIGNATURE_LAB_HOST_CERT_DUPLICATE'}
  $entry=[ordered]@{store=$store;present=($certificates.Count -eq 1)}
  if ($certificates.Count -eq 1) {
   $certificate=$certificates[0];$hash=[Security.Cryptography.SHA256]::Create()
   try {$entry.der_sha256=([BitConverter]::ToString($hash.ComputeHash($certificate.RawData))).Replace('-','').ToLowerInvariant()}
   finally {$hash.Dispose()}
   $entry.has_private_key=$certificate.HasPrivateKey
   if($store -ceq 'Cert:\CurrentUser\My' -and $certificate.HasPrivateKey) {
    $private=$null;$public=$null
    try {
     $private=[Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($certificate)
     $public=[Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPublicKey($certificate)
     $challenge=[Text.Encoding]::UTF8.GetBytes([Guid]::NewGuid().ToString('N'))
     $signature=$private.SignData($challenge,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
     $entry.private_key_verified=$public.VerifyData($challenge,$signature,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
     if(-not $entry.private_key_verified){throw 'SIGNATURE_LAB_PRIVATE_KEY'}
    } finally {if($private){$private.Dispose()};if($public){$public.Dispose()}}
   }
  }
  $rows+=$entry
 }
 return $rows
}
Add-Type -TypeDefinition @"
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;
public sealed class AIMeCredentialProcess : IDisposable {
 [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct SI {
  public int cb; public string reserved, desktop, title; public int x,y,xSize,ySize,xChars,yChars,fill,flags;
  public short show, reservedBytes; public IntPtr reservedPointer, input, output, error;
 }
 [StructLayout(LayoutKind.Sequential)] struct PI { public IntPtr process, thread; public uint pid, tid; }
 [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool LogonUserW(
  string user,string domain,string password,uint type,uint provider,out IntPtr token);
 [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool CreateProcessWithLogonW(
  string user,string domain,string password,uint logon,string app,StringBuilder args,uint flags,IntPtr env,string cwd,ref SI si,out PI pi);
 [DllImport("advapi32.dll", SetLastError=true)] static extern bool OpenProcessToken(IntPtr process,uint access,out IntPtr token);
 [StructLayout(LayoutKind.Sequential)] struct LogonGroup { public uint Count; public IntPtr Sid; public uint Attributes; }
 [DllImport("advapi32.dll", SetLastError=true)] static extern bool GetTokenInformation(IntPtr token,int information,IntPtr buffer,uint length,out uint needed);
 public static string ReadLogonSid(IntPtr token) {
  const int TokenLogonSid=28;uint needed;
  bool queried=GetTokenInformation(token,TokenLogonSid,IntPtr.Zero,0,out needed);int error=Marshal.GetLastWin32Error();
  if(queried||error!=122)throw new Win32Exception(error);
  if(needed<Marshal.SizeOf(typeof(LogonGroup))||needed>65536)throw new InvalidOperationException("SIGNATURE_LAB_LOGON_SID_SIZE");
  IntPtr buffer=Marshal.AllocHGlobal((int)needed);
  try {
   if(!GetTokenInformation(token,TokenLogonSid,buffer,needed,out needed))throw new Win32Exception(Marshal.GetLastWin32Error());
   var group=(LogonGroup)Marshal.PtrToStructure(buffer,typeof(LogonGroup));
   if(group.Count==0)throw new InvalidOperationException("SIGNATURE_LAB_LOGON_SID_MISSING");
   if(group.Count!=1)throw new InvalidOperationException("SIGNATURE_LAB_LOGON_SID_AMBIGUOUS");
   if(group.Sid==IntPtr.Zero||(group.Attributes&0xc0000000)!=0xc0000000)throw new InvalidOperationException("SIGNATURE_LAB_LOGON_SID_BOUNDARY");
   string sid=new SecurityIdentifier(group.Sid).Value;
   if(!System.Text.RegularExpressions.Regex.IsMatch(sid,@"^S-1-5-5-[0-9]+-[0-9]+$"))throw new InvalidOperationException("SIGNATURE_LAB_LOGON_SID_BOUNDARY");
   return sid;
  }finally{Marshal.FreeHGlobal(buffer);}
 }
 [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetProcessTimes(IntPtr process,out long created,out long exited,out long kernel,out long user);
 [DllImport("kernel32.dll", SetLastError=true)] static extern uint ResumeThread(IntPtr thread);
 [DllImport("kernel32.dll", SetLastError=true)] static extern uint WaitForSingleObject(IntPtr handle,uint ms);
 [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetExitCodeProcess(IntPtr handle,out uint code);
 [DllImport("kernel32.dll", SetLastError=true)] static extern bool TerminateProcess(IntPtr handle,uint code);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
 [DllImport("kernel32.dll",SetLastError=true)] static extern IntPtr OpenProcess(uint access,bool inherit,uint pid);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool QueryFullProcessImageName(IntPtr process,uint flags,StringBuilder name,ref uint length);
 public static System.Collections.Generic.Dictionary<string,object> StopSidProcess(uint pid,string sid) {
  IntPtr process=OpenProcess(0x101001,false,pid);
  if(process==IntPtr.Zero){int code=Marshal.GetLastWin32Error();if(code==87)return null;throw new Win32Exception(code);}
  try {
   uint state=WaitForSingleObject(process,0);if(state==0)return null;
   if(state!=258)throw new Win32Exception(Marshal.GetLastWin32Error());
   IntPtr token;if(!OpenProcessToken(process,8,out token))throw new Win32Exception(Marshal.GetLastWin32Error());
   try {using(var identity=new WindowsIdentity(token)){if(identity.User.Value!=sid)return null;}}
   finally{CloseHandle(token);}
   long created,exited,kernel,user;if(!GetProcessTimes(process,out created,out exited,out kernel,out user))throw new Win32Exception(Marshal.GetLastWin32Error());
   uint size=32768;var image=new StringBuilder((int)size);
   if(!QueryFullProcessImageName(process,0,image,ref size))throw new Win32Exception(Marshal.GetLastWin32Error());
   if(!TerminateProcess(process,0)||WaitForSingleObject(process,10000)!=0)throw new Win32Exception(Marshal.GetLastWin32Error());
   return new System.Collections.Generic.Dictionary<string,object>{{"pid",pid},{"creation_filetime",created.ToString()},{"executable",image.ToString()},{"sid",sid},{"terminated",true}};
  }finally{CloseHandle(process);}
 }
 IntPtr process,thread;
 public uint Pid {get;private set;} public long CreationFileTime {get;private set;}
 public string UserSid {get;private set;} public string LogonSid {get;private set;}
 public static AIMeCredentialProcess Start(string user,string domain,string password,string app,string args,string cwd,Action<string,string> beforeCreate) {
  if(beforeCreate==null)throw new InvalidOperationException("SIGNATURE_LAB_DESKTOP_PREPARE_REQUIRED");
  IntPtr logon;
  if(!LogonUserW(user,domain,password,2,0,out logon))throw new Win32Exception(Marshal.GetLastWin32Error());
  try {
   string owner;using(var identity=new WindowsIdentity(logon)){owner=identity.User.Value;}
   // Secondary Logon authenticates a fresh session. Prepare its unique account before creation,
   // then verify and record the actual process account and logon SID before resuming it.
   beforeCreate(owner,owner);
   SI si=new SI();si.cb=Marshal.SizeOf(typeof(SI));si.desktop="winsta0\\default";PI pi;
   if(!CreateProcessWithLogonW(user,domain,password,1,app,new StringBuilder(args),0x08000004,IntPtr.Zero,cwd,ref si,out pi))
    throw new Win32Exception(Marshal.GetLastWin32Error());
   var child=new AIMeCredentialProcess {process=pi.process,thread=pi.thread,Pid=pi.pid};
   try {
    long created,exited,kernel,cpu;
    if(!GetProcessTimes(child.process,out created,out exited,out kernel,out cpu))throw new Win32Exception(Marshal.GetLastWin32Error());
    child.CreationFileTime=created;
    IntPtr token;
    if(!OpenProcessToken(child.process,8,out token))throw new Win32Exception(Marshal.GetLastWin32Error());
    try {
     using(var identity=new WindowsIdentity(token)){child.UserSid=identity.User.Value;}
     child.LogonSid=ReadLogonSid(token);
     // Secondary Logon creates a fresh authentication session; bind its actual logon SID to the receipt.
     if(child.UserSid!=owner)throw new InvalidOperationException("SIGNATURE_LAB_PROCESS_SID");
    }finally{CloseHandle(token);}
    return child;
   }catch {try{child.Abort();}finally{child.Dispose();}throw;}
  }finally{CloseHandle(logon);}
 }
 public void Resume(){if(ResumeThread(thread)==0xffffffff)throw new Win32Exception(Marshal.GetLastWin32Error());}
 public uint Wait(uint timeout) {
  uint state=WaitForSingleObject(process,timeout);
  if(state==258)throw new TimeoutException("SIGNATURE_LAB_NATIVE_TIMEOUT");
  if(state!=0)throw new Win32Exception(Marshal.GetLastWin32Error());
  uint code;if(!GetExitCodeProcess(process,out code))throw new Win32Exception(Marshal.GetLastWin32Error());return code;
 }
 public void Abort(){
  uint state=WaitForSingleObject(process,0);
  if(state==0)return;
  if(state!=258||!TerminateProcess(process,1)||WaitForSingleObject(process,10000)!=0)
   throw new Win32Exception(Marshal.GetLastWin32Error(),"SIGNATURE_LAB_PROCESS_CLEANUP");
 }
 public void Dispose(){if(thread!=IntPtr.Zero){CloseHandle(thread);thread=IntPtr.Zero;}if(process!=IntPtr.Zero){CloseHandle(process);process=IntPtr.Zero;}}
}
public static class AIMeLabDesktop {
 [StructLayout(LayoutKind.Sequential)] struct UN {public ushort length,maximum;public IntPtr buffer;}
 [StructLayout(LayoutKind.Sequential)] struct OA {public int length;public IntPtr root,name;public uint flags;public IntPtr security,qos;}
 [DllImport("ntdll.dll")] static extern int NtOpenDirectoryObject(out IntPtr handle,uint access,ref OA attributes);
 [DllImport("ntdll.dll")] static extern uint RtlNtStatusToDosError(int status);
 [DllImport("kernel32.dll")] static extern uint GetCurrentProcessId();
 [DllImport("kernel32.dll",SetLastError=true)] static extern bool ProcessIdToSessionId(uint pid,out uint session);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
 [DllImport("advapi32.dll",SetLastError=true)] static extern bool GetKernelObjectSecurity(IntPtr handle,uint info,byte[] bytes,uint length,out uint needed);
 [DllImport("advapi32.dll",SetLastError=true)] static extern bool SetKernelObjectSecurity(IntPtr handle,uint info,byte[] bytes);
 [DllImport("user32.dll", SetLastError=true)] static extern IntPtr GetProcessWindowStation();
 [DllImport("user32.dll", SetLastError=true)] static extern IntPtr GetThreadDesktop(uint tid);
 [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
 [DllImport("user32.dll", SetLastError=true)] static extern bool GetUserObjectSecurity(IntPtr handle,ref uint info,byte[] bytes,uint length,out uint needed);
 [DllImport("user32.dll", SetLastError=true)] static extern bool SetUserObjectSecurity(IntPtr handle,ref uint info,byte[] bytes);
 [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool GetUserObjectInformation(IntPtr handle,int index,StringBuilder name,uint length,out uint needed);
 static IntPtr Handle(string kind) {
  if(kind=="session_namespace") {
   Handle("desktop");
   uint session;if(!ProcessIdToSessionId(GetCurrentProcessId(),out session))throw new Win32Exception(Marshal.GetLastWin32Error());
   if(session==0)throw new InvalidOperationException("SIGNATURE_LAB_INTERACTIVE_DESKTOP_REQUIRED");
   string path=@"\Sessions\"+session+@"\BaseNamedObjects";
   IntPtr text=Marshal.StringToHGlobalUni(path),nativeName=Marshal.AllocHGlobal(Marshal.SizeOf(typeof(UN)));
   try {
    var value=new UN{length=(ushort)(path.Length*2),maximum=(ushort)((path.Length+1)*2),buffer=text};
    Marshal.StructureToPtr(value,nativeName,false);
    var attributes=new OA{length=Marshal.SizeOf(typeof(OA)),name=nativeName,flags=0x40};
    IntPtr directory;int status=NtOpenDirectoryObject(out directory,0x60000,ref attributes);
    if(status<0)throw new Win32Exception((int)RtlNtStatusToDosError(status));
    return directory;
   }finally{Marshal.FreeHGlobal(nativeName);Marshal.FreeHGlobal(text);}
  }
  IntPtr handle=kind=="window_station"?GetProcessWindowStation():kind=="desktop"?GetThreadDesktop(GetCurrentThreadId()):IntPtr.Zero;
  if(handle==IntPtr.Zero)throw new InvalidOperationException("SIGNATURE_LAB_DESKTOP_KIND");
  uint needed;var name=new StringBuilder(256);
  if(!GetUserObjectInformation(handle,2,name,512,out needed))throw new Win32Exception(Marshal.GetLastWin32Error());
  if(!name.ToString().Equals(kind=="desktop"?"Default":"WinSta0",StringComparison.OrdinalIgnoreCase))
   throw new InvalidOperationException("SIGNATURE_LAB_INTERACTIVE_DESKTOP_REQUIRED");
  return handle;
 }
 public static string Read(string kind) {
  uint info=4,needed;IntPtr handle=Handle(kind);
  try {
   if(kind=="session_namespace")GetKernelObjectSecurity(handle,info,null,0,out needed);
   else GetUserObjectSecurity(handle,ref info,null,0,out needed);
   if(needed==0||needed>65536)throw new InvalidOperationException("SIGNATURE_LAB_DESKTOP_DESCRIPTOR_SIZE");
   var bytes=new byte[needed];bool read=kind=="session_namespace"?GetKernelObjectSecurity(handle,info,bytes,needed,out needed):GetUserObjectSecurity(handle,ref info,bytes,needed,out needed);
   if(!read)throw new Win32Exception(Marshal.GetLastWin32Error());
   return new RawSecurityDescriptor(bytes,0).GetSddlForm(AccessControlSections.Access);
  }finally{if(kind=="session_namespace")CloseHandle(handle);}
 }
 public static string Granted(string current,string recipientSid,string kind) {
  if(!System.Text.RegularExpressions.Regex.IsMatch(recipientSid,@"^(S-1-5-5-[0-9]+-[0-9]+|S-1-5-21(?:-[0-9]+){3}-[0-9]+)$"))throw new InvalidOperationException("SIGNATURE_LAB_LOGON_SID_BOUNDARY");
  // Mapped GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE for the exact account or logon.
  // Session directories already allow traversal; only this disposable account may create objects/subdirectories.
  int rights=kind=="window_station"?0x2037f:kind=="desktop"?0x201ff:kind=="session_namespace"?0x0c:0;
  if(rights==0)throw new InvalidOperationException("SIGNATURE_LAB_DESKTOP_KIND");
  var descriptor=new RawSecurityDescriptor(current);
  if(descriptor.DiscretionaryAcl==null)throw new InvalidOperationException("SIGNATURE_LAB_DESKTOP_NULL_DACL");
  int index=descriptor.DiscretionaryAcl.Count;
  for(int i=0;i<index;i++)if((descriptor.DiscretionaryAcl[i].AceFlags&AceFlags.Inherited)!=0){index=i;break;}
  descriptor.DiscretionaryAcl.InsertAce(index,new CommonAce(AceFlags.None,AceQualifier.AccessAllowed,rights,new SecurityIdentifier(recipientSid),false,null));
  return descriptor.GetSddlForm(AccessControlSections.Access);
 }
 public static bool Replace(string kind,string expected,string replacement) {
  string current=Read(kind);if(current==replacement)return true;
  if(current!=expected)throw new InvalidOperationException("SIGNATURE_LAB_DESKTOP_EXTERNAL_CHANGE");
  var descriptor=new RawSecurityDescriptor(replacement);var bytes=new byte[descriptor.BinaryLength];descriptor.GetBinaryForm(bytes,0);
  uint info=4;IntPtr handle=Handle(kind);
  try {
   bool written=kind=="session_namespace"?SetKernelObjectSecurity(handle,info,bytes):SetUserObjectSecurity(handle,ref info,bytes);
   if(!written)throw new Win32Exception(Marshal.GetLastWin32Error());
  }finally{if(kind=="session_namespace")CloseHandle(handle);}
  if(Read(kind)!=replacement)throw new InvalidOperationException("SIGNATURE_LAB_DESKTOP_RESTORE");return true;
 }
}
public static class AIMeLabCertificate {
 [StructLayout(LayoutKind.Sequential)] struct Context { public uint encoding; public IntPtr bytes; public uint size; public IntPtr info,store; }
 [DllImport("crypt32.dll",SetLastError=true)] static extern IntPtr CertOpenStore(IntPtr provider,uint encoding,IntPtr crypt,uint flags,IntPtr registry);
 [DllImport("crypt32.dll",SetLastError=true)] static extern IntPtr CertEnumCertificatesInStore(IntPtr store,IntPtr previous);
 [DllImport("crypt32.dll",SetLastError=true)] static extern IntPtr CertDuplicateCertificateContext(IntPtr context);
 [DllImport("crypt32.dll",SetLastError=true)] static extern bool CertDeleteCertificateFromStore(IntPtr context);
 [DllImport("crypt32.dll")] static extern bool CertFreeCertificateContext(IntPtr context);
 [DllImport("crypt32.dll")] static extern bool CertCloseStore(IntPtr store,uint flags);
 public static bool RemoveRoot(string sid,string thumbprint,string derSha256) {
  if(!System.Text.RegularExpressions.Regex.IsMatch(sid,@"^S-1-5-21(?:-[0-9]+){3}-[0-9]+$") ||
     !System.Text.RegularExpressions.Regex.IsMatch(thumbprint,@"^[A-F0-9]{40}$") ||
     !System.Text.RegularExpressions.Regex.IsMatch(derSha256,@"^[0-9a-f]{64}$"))throw new InvalidOperationException("SIGNATURE_LAB_ROOT_BOUNDARY");
  // Open the exact user registry store; inherited machine roots are outside this handle.
  using(var registry=Microsoft.Win32.Registry.Users.OpenSubKey(sid+"\\Software\\Microsoft\\SystemCertificates\\Root",true)) {
   if(registry==null)return true;
   return RemovePinned(registry,thumbprint,derSha256);
  }
 }
 static bool RemovePinned(Microsoft.Win32.RegistryKey registry,string thumbprint,string derSha256) {
  IntPtr store=CertOpenStore(new IntPtr(4),0,IntPtr.Zero,0x00004000,registry.Handle.DangerousGetHandle());
  if(store==IntPtr.Zero){int code=Marshal.GetLastWin32Error();if(code==2||code==unchecked((int)0x80070002))return true;throw new Win32Exception(code);}
  IntPtr current=IntPtr.Zero,found=IntPtr.Zero;
  try {
   for(int pass=0;pass<2;pass++) {
    while((current=CertEnumCertificatesInStore(store,current))!=IntPtr.Zero) {
     var value=(Context)Marshal.PtrToStructure(current,typeof(Context));
     if(value.size==0||value.size>1024*1024)throw new InvalidOperationException("SIGNATURE_LAB_ROOT_SIZE");
     var bytes=new byte[value.size];Marshal.Copy(value.bytes,bytes,0,bytes.Length);
     using(var identity=System.Security.Cryptography.SHA1.Create()) {
      if(BitConverter.ToString(identity.ComputeHash(bytes)).Replace("-","")!=thumbprint)continue;
      using(var hash=System.Security.Cryptography.SHA256.Create()) {
       string digest=BitConverter.ToString(hash.ComputeHash(bytes)).Replace("-","").ToLowerInvariant();
       if(digest!=derSha256)throw new InvalidOperationException("SIGNATURE_LAB_ROOT_PIN");
      }
      if(pass==1)throw new InvalidOperationException("SIGNATURE_LAB_ROOT_RESTORE");
      if(found!=IntPtr.Zero)throw new InvalidOperationException("SIGNATURE_LAB_ROOT_DUPLICATE");
      found=CertDuplicateCertificateContext(current);if(found==IntPtr.Zero)throw new Win32Exception(Marshal.GetLastWin32Error());
     }
    }
    if(Marshal.GetLastWin32Error()!=unchecked((int)0x80092004))throw new Win32Exception(Marshal.GetLastWin32Error());
    if(pass==0&&found!=IntPtr.Zero){IntPtr owned=found;found=IntPtr.Zero;if(!CertDeleteCertificateFromStore(owned))throw new Win32Exception(Marshal.GetLastWin32Error());}
   }
   return true;
  }finally {if(current!=IntPtr.Zero)CertFreeCertificateContext(current);if(found!=IntPtr.Zero)CertFreeCertificateContext(found);CertCloseStore(store,0);}
 }
}
"@
function Save-Json($Value) {
 $destination=Join-Path $Directory 'trust-result.json'
 $temporary=$destination+'.'+[Guid]::NewGuid().ToString('N')+'.tmp'
 try {
  $bytes=[Text.UTF8Encoding]::new($false).GetBytes(($Value|ConvertTo-Json -Depth 10).Replace("`r`n","`n")+"`n")
  $stream=[IO.FileStream]::new($temporary,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
  try {$stream.Write($bytes,0,$bytes.Length);$stream.Flush($true)} finally {$stream.Dispose()}
  if([IO.File]::Exists($destination)){[IO.File]::Replace($temporary,$destination,[NullString]::Value)}
  else {[IO.File]::Move($temporary,$destination)}
 } finally {if([IO.File]::Exists($temporary)){[IO.File]::Delete($temporary)}}
}
function Quote([string]$Value) {
 if ($Value -match '["&|<>^%!\r\n]') {throw 'SIGNATURE_LAB_COMMAND_ARGUMENT'}
 return '"'+$Value+'"'
}
function Native([string]$Executable, [string[]]$Arguments, [string]$Label, [uint32]$TimeoutMilliseconds=60000) {
 $log=Join-Path $runtimeEvidence ($Label+'.log')
 $command=(Quote $Executable)+' '+(($Arguments|ForEach-Object {Quote $_})-join ' ')+' > '+(Quote $log)+' 2>&1'
 $cmd=Join-Path $env:SystemRoot 'System32/cmd.exe'
 $line=(Quote $cmd)+' /d /s /c "'+$command+'"'
 $commandFile=$null
 if($line.Length -ge 1024) {
  if($command.Length -gt 8000){throw 'SIGNATURE_LAB_COMMAND_LENGTH'}
  $leaf='native-command-'+[Guid]::NewGuid().ToString('N')+'.cmd'
  $commandFile=Join-Path $Directory $leaf
  $result.command_files+=@($leaf);Save-Json $result
  $bytes=[Text.UTF8Encoding]::new($false).GetBytes("@echo off`r`nchcp 65001 >nul`r`n"+$command+"`r`n")
  $stream=[IO.FileStream]::new($commandFile,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
  try {$stream.Write($bytes,0,$bytes.Length);$stream.Flush($true)}finally{$stream.Dispose()}
  $commandAcl=Get-Acl -LiteralPath $commandFile
  $commandAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,'Write,Delete,ChangePermissions,TakeOwnership','Deny'))
  Set-Acl -LiteralPath $commandFile -AclObject $commandAcl
  $line=(Quote $cmd)+' /d /s /c "'+(Quote $commandFile)+'"'
 }
 $prepare=[Action[string,string]]{
  param($owner,$desktopSid)
  if($owner -cne $user.SID.Value -or $desktopSid -cne $owner){throw 'SIGNATURE_LAB_PROCESS_SID'}
  $result.current_phase=$Label+'-desktop-prepare';Save-Json $result
  foreach($kind in @('window_station','desktop','session_namespace')) {
   $prior=if($result.desktop_dacl_changed.ContainsKey($kind)){$result.desktop_dacl_changed[$kind]}else{$result.desktop_dacl_original[$kind]}
   $changed=[AIMeLabDesktop]::Granted($prior,$desktopSid,$kind)
   $result.desktop_dacl_changed[$kind]=$changed;Save-Json $result
   $null=[AIMeLabDesktop]::Replace($kind,$prior,$changed)
  }
 }
 $running=$null
 try {
  $running=[AIMeCredentialProcess]::Start($user.Name,$env:COMPUTERNAME,$credential.GetNetworkCredential().Password,$cmd,$line,$Directory,$prepare)
  if($running.UserSid -cne $user.SID.Value){throw 'SIGNATURE_LAB_PROCESS_SID'}
  $result.owned_processes+=@{pid=$running.Pid;creation_filetime=[string]$running.CreationFileTime;executable=$cmd;label=$Label;logon_sid=$running.LogonSid;state='suspended'}
  $result.current_phase=$Label;Save-Json $result
  $running.Resume()
  $code=$running.Wait($TimeoutMilliseconds)
  $result.owned_processes[-1].state='exited';$result.owned_processes[-1].exit_code=[long]$code;Save-Json $result
  return @{exit_code=[long]$code;log=('runtime-evidence/'+[IO.Path]::GetFileName($log))}
 } finally {
  if($running){try{$running.Abort()}finally{$running.Dispose()}}
  if($commandFile -and [IO.File]::Exists($commandFile)){[IO.File]::Delete($commandFile)}
 }

}
function Verify([string]$Name,[string]$Phase) {
 $entry=Native $SignTool @('verify','/pa','/all','/v','/tw','/debug',(Join-Path $PackageDirectory $Name)) ($Phase+'-'+$Name.Replace('/','-'))
 $entry.file=$Name; $entry.file_sha256=(Get-FileHash -LiteralPath (Join-Path $PackageDirectory $Name) -Algorithm SHA256).Hash.ToLowerInvariant()
 return $entry
}
function Initialize-LabKeyboard {
 param([string]$ExpectedSid)
 if($ExpectedSid -cnotmatch '^S-1-5-21(?:-[0-9]+){3}-[0-9]+$' -or
    [Security.Principal.WindowsIdentity]::GetCurrent().User.Value -cne $ExpectedSid){throw 'SIGNATURE_LAB_KEYBOARD_IDENTITY'}
 $list=New-WinUserLanguageList -Language 'en-US'
 $list[0].InputMethodTips.Clear();$list[0].InputMethodTips.Add('0409:00000409')
 $warnings=@()
 Set-WinUserLanguageList -LanguageList $list -Force -WarningAction SilentlyContinue -WarningVariable warnings
 Set-WinDefaultInputMethodOverride -InputTip '0409:00000409'
 $actual=Get-WinUserLanguageList;$override=Get-WinDefaultInputMethodOverride
 if($actual.Count -ne 1 -or $actual[0].LanguageTag -cne 'en-US' -or $actual[0].InputMethodTips.Count -ne 1 -or
    $actual[0].InputMethodTips[0] -cne '0409:00000409' -or $override.InputMethodTip -cne '0409:00000409'){
  throw 'SIGNATURE_LAB_KEYBOARD_RESULT'
 }
 return @{result='passed';user_sid=$ExpectedSid;language='en-US';input_tip=$override.InputMethodTip;warnings=@($warnings|ForEach-Object {[string]$_})}
}
function Local-Check([string[]]$Arguments,[string]$Label,[uint32]$TimeoutMilliseconds=240000) {
 $commandArguments=@('-I','-B','-X','utf8',$runtimeScript,'--package',$PackageDirectory,'--evidence',$runtimeEvidence)+$Arguments
 $entry=Native $python $commandArguments $Label $TimeoutMilliseconds
 if($entry.exit_code -ne 0){throw ('SIGNATURE_LAB_LOCAL_CHECK:'+ $Label)}
 $value=Get-Content -LiteralPath (Join-Path $Directory $entry.log) -Raw -Encoding UTF8|ConvertFrom-Json
 if($value.result -cne 'passed'){throw ('SIGNATURE_LAB_LOCAL_RESULT:'+ $Label)}
 return $value
}
function Convert-LabJson($Value) {
 if($Value -is [Management.Automation.PSCustomObject]) {
  $record=@{};foreach($property in $Value.PSObject.Properties){$record[$property.Name]=Convert-LabJson $property.Value};return $record
 }
 if($Value -is [array]) {return ,@($Value|ForEach-Object {Convert-LabJson $_})}
 return $Value
}
function Assert-LabRecovery($Record,[string]$Evidence,[string]$Thumbprint,[string]$InitiatorSid,[int]$Session,[string]$ProfilesRoot) {
 foreach($key in @('schema','run_id','user_name','user_sid','initiator_sid','initiator_session','machine_name','expected_thumbprint',
  'certificate_der_sha256','profiles_root','profile_path','account_created','evidence_directory','package_directory','full_local_acceptance',
  'previous_package','separate_payload','directory_dacl_original','directory_dacl_changed','desktop_dacl_original','desktop_dacl_changed','host_stores_before','cleanup_errors',
  'journal_dacl_original','journal_dacl_changed','package_dacl_original','package_dacl_changed','parent_dacl_original','parent_dacl_changed',
  'old_package_dacl_original','old_package_dacl_changed','owned_processes','root_import_attempted','root_restored','initial_root_absent',
  'hive_mount_attempted','hive_mounted_by_lab','account_removed','profile_removed','result')) {
  if(-not $Record.ContainsKey($key)){throw ('SIGNATURE_LAB_RECOVERY_RECORD:'+ $key)}
 }
 if($Record.schema -cne 'aime.v2.signature-trust-lab.v1' -or $Record.initiator_sid -cne $InitiatorSid -or
    $Record.initiator_session -ne $Session -or $Record.machine_name -cne [Environment]::MachineName -or
    $Record.expected_thumbprint -cne $Thumbprint -or $Record.certificate_der_sha256 -cnotmatch '^[0-9a-f]{64}$' -or
    $Record.run_id -cnotmatch '^[0-9a-f]{12}$' -or $Record.user_name -cne ('AIMeSig'+$Record.run_id) -or
    [IO.Path]::GetFullPath($Record.evidence_directory) -ine $Evidence -or $Record.profiles_root -ine $ProfilesRoot) {
  throw 'SIGNATURE_LAB_RECOVERY_IDENTITY'
 }
 foreach($key in @('account_created','separate_payload','full_local_acceptance','root_import_attempted','root_restored','initial_root_absent','hive_mount_attempted','hive_mounted_by_lab')) {
  if($Record[$key] -isnot [bool]){throw 'SIGNATURE_LAB_RECOVERY_BOOLEAN'}
 }
 if($Record.root_import_attempted -and (-not $Record.account_created -or -not $Record.initial_root_absent)) {throw 'SIGNATURE_LAB_RECOVERY_ACCOUNT'}
 if($Record.hive_mounted_by_lab -and -not $Record.hive_mount_attempted){throw 'SIGNATURE_LAB_RECOVERY_ACCOUNT'}
 if($Record.account_created) {
  if($Record.user_sid -ceq $InitiatorSid){throw 'SIGNATURE_LAB_RECOVERY_ACCOUNT'}
  Assert-LabProfileBoundary $Record.user_name $Record.user_sid (Join-Path $ProfilesRoot $Record.user_name) $ProfilesRoot
  if($Record.profile_path){Assert-LabProfileBoundary $Record.user_name $Record.user_sid $Record.profile_path $ProfilesRoot}
 } elseif($Record.user_sid) {throw 'SIGNATURE_LAB_RECOVERY_ACCOUNT'}
 $root=[IO.Path]::GetFullPath($projectRoot).TrimEnd([char]'\')
 $paths=@($Record.evidence_directory,$Record.package_directory)
 if($Record.full_local_acceptance){$paths+=@($Record.previous_package,$Record.candidate_seal,$Record.previous_zip)}
 foreach($path in $paths) {
  if(-not [IO.Path]::IsPathRooted($path) -or $path -match '(?:^|[\\/])\.{1,2}(?:[\\/]|$)' -or
     -not [IO.Path]::GetFullPath($path).StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase)){throw 'SIGNATURE_LAB_RECOVERY_PATH'}
  $cursor=[IO.Path]::GetFullPath($path)
  while($cursor -ine $root) {
   if((Test-Path -LiteralPath $cursor) -and ((Get-Item -LiteralPath $cursor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'SIGNATURE_LAB_RECOVERY_PATH'}
   $cursor=[IO.Path]::GetDirectoryName($cursor)
  }
 }
 if($Record.separate_payload -ne ($Record.package_directory -ine $Evidence)){throw 'SIGNATURE_LAB_RECOVERY_PATH'}
 if($Record.package_directory -ine $Evidence) {
  $separator=[IO.Path]::DirectorySeparatorChar
  if($Evidence.StartsWith($Record.package_directory+$separator,[StringComparison]::OrdinalIgnoreCase) -or
     $Record.package_directory.StartsWith($Evidence+$separator,[StringComparison]::OrdinalIgnoreCase) -or
     (Split-Path -Parent $Record.package_directory) -ieq $root){throw 'SIGNATURE_LAB_RECOVERY_PATH'}
 }
 foreach($kind in @('window_station','desktop')) {
  if(-not $Record.desktop_dacl_original.ContainsKey($kind)){throw 'SIGNATURE_LAB_RECOVERY_DESKTOP'}
 }
 foreach($kind in $Record.desktop_dacl_original.Keys) {
  if($kind -cnotin @('window_station','desktop','session_namespace')){throw 'SIGNATURE_LAB_RECOVERY_DESKTOP'}
  $null=[Security.AccessControl.RawSecurityDescriptor]::new($Record.desktop_dacl_original[$kind])
  if($Record.desktop_dacl_changed.ContainsKey($kind)){$null=[Security.AccessControl.RawSecurityDescriptor]::new($Record.desktop_dacl_changed[$kind])}
 }
 if($Record.ContainsKey('command_files')) {
  foreach($leaf in @($Record.command_files)) {
   if($leaf -isnot [string] -or $leaf -cnotmatch '^native-command-[0-9a-f]{32}\.cmd$'){throw 'SIGNATURE_LAB_RECOVERY_COMMAND_FILE'}
  }
 }
 $storeNames=@('Cert:\CurrentUser\My','Cert:\CurrentUser\Root','Cert:\CurrentUser\TrustedPublisher','Cert:\LocalMachine\My','Cert:\LocalMachine\Root','Cert:\LocalMachine\TrustedPublisher')
 if([string]::IsNullOrEmpty($Record.directory_dacl_original) -or @($Record.host_stores_before).Count -ne 6 -or
  @(Compare-Object ($storeNames|Sort-Object) (@($Record.host_stores_before|ForEach-Object {$_.store})|Sort-Object)).Count -ne 0){throw 'SIGNATURE_LAB_RECOVERY_BASELINE'}
 foreach($prefix in @('directory','journal','package','parent','old_package')) {
  if($Record[$prefix+'_dacl_changed'] -and -not $Record[$prefix+'_dacl_original']){throw 'SIGNATURE_LAB_RECOVERY_BASELINE'}
 }
 if(($Record.package_directory -ine $Evidence -and (-not $Record.package_dacl_original -or -not $Record.parent_dacl_original)) -or
    ($Record.full_local_acceptance -and -not $Record.old_package_dacl_original)){throw 'SIGNATURE_LAB_RECOVERY_BASELINE'}
 $null=[Security.AccessControl.RawSecurityDescriptor]::new($Record.directory_dacl_original)
}
function Assert-LabAccount {
 $localUsers=@(Get-LocalUser)
 $accounts=@($localUsers|Where-Object {$_.Name -ceq $result.user_name -or ($result.user_sid -and $_.SID.Value -ceq $result.user_sid)})
 if(-not $result.account_created) {if($accounts.Count -ne 0){throw 'SIGNATURE_LAB_RECOVERY_SID_MISSING'};return}
 $machineDomains=@($localUsers|Where-Object {$_.SID.Value.EndsWith('-500',[StringComparison]::Ordinal)}|ForEach-Object {$_.SID.AccountDomainSid.Value})
 if($machineDomains.Count -ne 1 -or ([Security.Principal.SecurityIdentifier]::new($result.user_sid)).AccountDomainSid.Value -cne $machineDomains[0] -or
    $result.user_sid -ceq [Security.Principal.WindowsIdentity]::GetCurrent().User.Value -or $accounts.Count -gt 1 -or
    ($accounts.Count -eq 1 -and ($accounts[0].Name -cne $result.user_name -or $accounts[0].SID.Value -cne $result.user_sid))) {
  throw 'SIGNATURE_LAB_ACCOUNT_BOUNDARY'
 }
}
function Restore-LabRoot {
 if($result.root_restored){return}
 if(-not $result.root_import_attempted){$result.root_restored=$true;return}
 if(-not $result.initial_root_absent){throw 'SIGNATURE_LAB_ROOT_BASELINE'}
 $sid=$result.user_sid;$hive='Registry::HKEY_USERS\'+$sid
 if(-not (Test-Path -LiteralPath $hive)) {
  if(-not $result.profile_path){throw 'SIGNATURE_LAB_ROOT_PROFILE'}
  $ntuser=Join-Path $result.profile_path 'NTUSER.DAT'
  if(-not (Test-Path -LiteralPath $ntuser -PathType Leaf) -or ((Get-Item -LiteralPath $ntuser -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
   if($result.profile_removed -and $result.account_removed){$result.root_restored=$true;return}
   throw 'SIGNATURE_LAB_ROOT_HIVE'
  }
  $result.hive_mount_attempted=$true;Save-Json $result
  $reg=Join-Path $env:SystemRoot 'System32/reg.exe'
  $message=& $reg load ('HKU\'+$sid) $ntuser 2>&1
  if($LASTEXITCODE -ne 0){throw ('SIGNATURE_LAB_HIVE_LOAD:'+($message -join ' '))}
  $result.hive_mounted_by_lab=$true;Save-Json $result
 }
 try {$result.root_restored=[AIMeLabCertificate]::RemoveRoot($sid,$ExpectedThumbprint,$result.certificate_der_sha256)}
 finally {
  if($result.hive_mount_attempted -and (Test-Path -LiteralPath $hive)) {
   $reg=Join-Path $env:SystemRoot 'System32/reg.exe'
   $message=& $reg unload ('HKU\'+$sid) 2>&1
   if($LASTEXITCODE -ne 0){throw ('SIGNATURE_LAB_HIVE_UNLOAD:'+($message -join ' '))}
   $result.hive_mounted_by_lab=$false
  }
 }
 Save-Json $result
}
function Complete-LabCleanup {
 Assert-LabAccount
 $sid=$result.user_sid;$name=$result.user_name
 if($result.result -ceq 'in-progress'){$result.result='failed';$result.error='SIGNATURE_LAB_INTERRUPTED'}
 $result.current_phase='cleanup';$result.cleanup_errors=@();Save-Json $result
 try {
  if($result.account_created) {
   $account=Get-LocalUser -Name $name -ErrorAction SilentlyContinue
   if($account -and $account.SID.Value -cne $sid){throw 'SIGNATURE_LAB_ACCOUNT_BOUNDARY'}
   $profiles=@(Get-CimInstance Win32_UserProfile|Where-Object {$_.SID -ceq $sid})
   if($profiles.Count -gt 1){throw 'SIGNATURE_LAB_PROFILE_AMBIGUOUS'}
   if($profiles.Count -eq 1) {
    Assert-LabProfileBoundary $name $sid $profiles[0].LocalPath $result.profiles_root
    if($result.profile_path -and $result.profile_path -ine $profiles[0].LocalPath){throw 'SIGNATURE_LAB_PROFILE_BOUNDARY'}
    $result.profile_path=$profiles[0].LocalPath;Save-Json $result
   }
   foreach($process in Get-CimInstance Win32_Process) {
    try {$owner=Invoke-CimMethod -InputObject $process -MethodName GetOwnerSid -ErrorAction Stop} catch {continue}
    if($owner.ReturnValue -eq 0 -and $owner.Sid -ceq $sid) {
     $stopped=[AIMeCredentialProcess]::StopSidProcess([uint32]$process.ProcessId,$sid)
     if($null -ne $stopped) {
      $result.owned_processes+=@{pid=$stopped['pid'];creation_filetime=$stopped['creation_filetime'];executable=$stopped['executable'];state='cleanup-terminated';reason='exact disposable SID recovery'}
      foreach($tree in @($result.package_directory,$result.previous_package)) {
       if($tree -and $stopped['executable'].StartsWith($tree+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase) -and $result.result -ceq 'passed') {
        $result.result='failed';$result.cleanup_errors+='SIGNATURE_LAB_PRODUCT_RESIDUAL'
       }
      }
      Save-Json $result
     }
    }
   }
   foreach($process in Get-CimInstance Win32_Process) {
    try {$owner=Invoke-CimMethod -InputObject $process -MethodName GetOwnerSid -ErrorAction Stop} catch {continue}
    if($owner.ReturnValue -eq 0 -and $owner.Sid -ceq $sid){throw 'SIGNATURE_LAB_PROCESS_RESIDUAL'}
   }

  }
  $result.owned_processes_exited=$true
 } catch {$result.cleanup_errors+=$_.Exception.Message}
 try {Restore-LabRoot} catch {$result.cleanup_errors+=$_.Exception.Message}
 $result.desktop_dacl_restored=$true
 $result.command_files_removed=$true
 if($result.ContainsKey('command_files')) {
  foreach($leaf in @($result.command_files)) {
   try {
    $file=Join-Path $Directory $leaf
    if([IO.File]::Exists($file)){[IO.File]::Delete($file)}
    if([IO.File]::Exists($file)){throw 'SIGNATURE_LAB_COMMAND_FILE_CLEANUP'}
   }catch{$result.command_files_removed=$false;$result.cleanup_errors+=$_.Exception.Message}
  }
 }
 foreach($kind in $result.desktop_dacl_original.Keys) {
  try {
   $changed=if($result.desktop_dacl_changed.ContainsKey($kind)){$result.desktop_dacl_changed[$kind]}else{$result.desktop_dacl_original[$kind]}
   $null=[AIMeLabDesktop]::Replace($kind,$changed,$result.desktop_dacl_original[$kind])
  } catch {$result.desktop_dacl_restored=$false;$result.cleanup_errors+=$_.Exception.Message}
 }
 foreach($pair in @(@{path=$Directory;original=$result.directory_dacl_original;changed=$result.directory_dacl_changed;key='directory_dacl_restored'},
  @{path=(Join-Path $Directory 'trust-result.json');original=$result.journal_dacl_original;changed=$result.journal_dacl_changed;key='journal_dacl_restored'},
  @{path=$result.package_directory;original=$result.package_dacl_original;changed=$result.package_dacl_changed;key='package_dacl_restored'},
  @{path=(Split-Path -Parent $result.package_directory);original=$result.parent_dacl_original;changed=$result.parent_dacl_changed;key='parent_dacl_restored'},
  @{path=$result.previous_package;original=$result.old_package_dacl_original;changed=$result.old_package_dacl_changed;key='old_package_dacl_restored'})) {
  try {if($pair.original){$result[$pair.key]=Restore-LabAcl $pair.path $pair.original $pair.changed}else{$result[$pair.key]=$true}}
  catch {$result.cleanup_errors+=$_.Exception.Message}
 }
 try {
  if($result.account_created) {
   $profiles=@(Get-CimInstance Win32_UserProfile|Where-Object {$_.SID -ceq $sid})
   foreach($profile in $profiles) {
    Assert-LabProfileBoundary $name $sid $profile.LocalPath $result.profiles_root
    Remove-CimInstance -InputObject $profile
   }
   $result.profile_removed=($null -eq (Get-CimInstance Win32_UserProfile|Where-Object {$_.SID -ceq $sid}) -and
    -not (Test-Path -LiteralPath ('Registry::HKEY_USERS\'+$sid)) -and
    -not (Test-Path -LiteralPath ('HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\'+$sid)) -and
    (-not $result.profile_path -or -not (Test-Path -LiteralPath $result.profile_path)))
   if(-not $result.profile_removed){throw 'SIGNATURE_LAB_PROFILE_RESTORE'}
   $account=Get-LocalUser -Name $name -ErrorAction SilentlyContinue
   if($account) {
    if($account.SID.Value -cne $sid){throw 'SIGNATURE_LAB_ACCOUNT_BOUNDARY'}
    Remove-LocalUser -SID ([Security.Principal.SecurityIdentifier]::new($sid))
   }
   $result.account_removed=$null -eq (Get-LocalUser|Where-Object {$_.SID.Value -ceq $sid})
  } else {$result.profile_removed=$true;$result.account_removed=$true}
 } catch {$result.cleanup_errors+=$_.Exception.Message}
 try {
  $hostAfter=@(Host-SigningState);$result.host_stores_after=$hostAfter
  $canonicalBefore=@($result.host_stores_before|Sort-Object store|ForEach-Object {[ordered]@{store=$_['store'];present=$_['present'];der_sha256=$_['der_sha256'];has_private_key=$_['has_private_key'];private_key_verified=$_['private_key_verified']}})
  $canonicalAfter=@($hostAfter|Sort-Object store|ForEach-Object {[ordered]@{store=$_['store'];present=$_['present'];der_sha256=$_['der_sha256'];has_private_key=$_['has_private_key'];private_key_verified=$_['private_key_verified']}})
  $result.host_stores_unchanged=(($canonicalBefore|ConvertTo-Json -Depth 4 -Compress) -ceq ($canonicalAfter|ConvertTo-Json -Depth 4 -Compress))
  $myBefore=@($result.host_stores_before|Where-Object {$_.store -ceq 'Cert:\CurrentUser\My'})
  $myAfter=@($hostAfter|Where-Object {$_.store -ceq 'Cert:\CurrentUser\My'})
  $result.my_private_key_preserved=($myBefore.Count -eq 1 -and $myAfter.Count -eq 1 -and $myBefore[0].present -and $myBefore[0].has_private_key -and
   $myAfter[0].has_private_key -and $myBefore[0].private_key_verified -and $myAfter[0].private_key_verified -and $myBefore[0].der_sha256 -ceq $myAfter[0].der_sha256)
  if(-not $result.host_stores_unchanged -or -not $result.my_private_key_preserved){throw 'SIGNATURE_LAB_HOST_STORES_CHANGED'}
 } catch {$result.cleanup_errors+=$_.Exception.Message}
 $keys=@('account_removed','profile_removed','root_restored','directory_dacl_restored','journal_dacl_restored','package_dacl_restored',
  'parent_dacl_restored','old_package_dacl_restored','desktop_dacl_restored','owned_processes_exited','host_stores_unchanged','my_private_key_preserved')
 $result.cleanup_complete=($result.cleanup_errors.Count -eq 0 -and @($keys|Where-Object {$result[$_] -ne $true}).Count -eq 0)
 if(-not $result.cleanup_complete){$result.result='failed'}
 Save-Json $result
}
if($Recover) {
 $receipt=Join-Path $Directory 'trust-result.json'
 if(-not (Test-Path -LiteralPath $receipt -PathType Leaf) -or ((Get-Item -LiteralPath $receipt -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'SIGNATURE_LAB_RECOVERY_RECORD'}
 $result=Convert-LabJson (Get-Content -LiteralPath $receipt -Raw -Encoding UTF8|ConvertFrom-Json)
 $profilesRoot=[Environment]::ExpandEnvironmentVariables((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList').ProfilesDirectory)
 Assert-LabRecovery $result $Directory $ExpectedThumbprint ([Security.Principal.WindowsIdentity]::GetCurrent().User.Value) ([Diagnostics.Process]::GetCurrentProcess().SessionId) $profilesRoot
 if($result.root_import_attempted -and -not $result.root_restored -and -not $AllowInteractiveTrust -and -not $ValidatePathsOnly){throw 'SIGNATURE_LAB_INTERACTIVE_TRUST_REQUIRED'}
 Assert-LabAccount
 if($ValidatePathsOnly){@{result='passed';operation='recovery-preflight';run_id=$result.run_id}|ConvertTo-Json -Compress;return}
 if($result.result -ceq 'in-progress'){$result.result='failed';$result.error='SIGNATURE_LAB_INTERRUPTED'}
 $result.recovery_only=$true
 Complete-LabCleanup
 if(-not $result.cleanup_complete){throw 'SIGNATURE_LAB_RECOVERY_FAILED'}
 $result|ConvertTo-Json -Depth 10;return
}
if(Test-Path -LiteralPath (Join-Path $Directory 'trust-result.json')){throw 'SIGNATURE_LAB_RECOVERY_REQUIRED'}
if(-not [IO.Path]::IsPathRooted($SignTool) -or -not (Test-Path -LiteralPath $SignTool -PathType Leaf)){throw 'SIGNATURE_LAB_SIGNTOOL'}
if ($FullLocalAcceptance) {
 if(-not $separatePayload -or [string]::IsNullOrEmpty($CandidateSeal) -or [string]::IsNullOrEmpty($PreviousPackageDirectory) `
    -or [string]::IsNullOrEmpty($PreviousZip)){throw 'SIGNATURE_LAB_FULL_INPUTS'}
 foreach($file in @($CandidateSeal,$PreviousZip)) {if(-not [IO.Path]::IsPathRooted($file) -or -not (Test-Path -LiteralPath $file -PathType Leaf)){throw 'SIGNATURE_LAB_FULL_FILE'}}
 if(-not [IO.Path]::IsPathRooted($PreviousPackageDirectory) -or -not (Test-Path -LiteralPath $PreviousPackageDirectory -PathType Container)){throw 'SIGNATURE_LAB_OLD_PACKAGE'}
 if([string]::IsNullOrEmpty($PowerShell7)){$PowerShell7=(Get-Command pwsh -ErrorAction Stop).Source}
 if(-not [IO.Path]::IsPathRooted($PowerShell7) -or -not (Test-Path -LiteralPath $PowerShell7 -PathType Leaf)){throw 'SIGNATURE_LAB_POWERSHELL'}
 $runtimeScript=Join-Path $projectRoot 'workspace/tests/CandidateRuntimeChecks.py'
 $python=Join-Path $projectRoot 'shared/runtime/r2/python/python.exe'
 $oldAcl=Get-Acl -LiteralPath $PreviousPackageDirectory
 $oldDacl=$oldAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
} else {$oldAcl=$null;$oldDacl=$null}
$publicRoot=if($separatePayload){Join-Path $PackageDirectory 'licenses/signing'}else{$PackageDirectory}
$cer=Join-Path $publicRoot 'development.cer'
$identity=Get-Content -LiteralPath (Join-Path $publicRoot 'development-identity.json') -Raw|ConvertFrom-Json
$certificate=[Security.Cryptography.X509Certificates.X509Certificate2]::new([IO.File]::ReadAllBytes($cer))
try {
 if($certificate.Thumbprint -cne $ExpectedThumbprint -or $certificate.HasPrivateKey -or
  (Get-FileHash -LiteralPath $cer -Algorithm SHA256).Hash.ToLowerInvariant() -cne $identity.certificate_der_sha256){throw 'SIGNATURE_LAB_CER_PIN'}
} finally {$certificate.Dispose()}
$profilesRoot=[Environment]::ExpandEnvironmentVariables((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList').ProfilesDirectory)
$runtimeEvidence=Join-Path $Directory 'runtime-evidence'
if(-not (Test-Path -LiteralPath $runtimeEvidence -PathType Container)){$null=New-Item -ItemType Directory -Path $runtimeEvidence}
$name='AIMeSig'+[Guid]::NewGuid().ToString('N').Substring(0,12)
$bytes=[byte[]]::new(24); $random=[Security.Cryptography.RandomNumberGenerator]::Create();$random.GetBytes($bytes);$random.Dispose()
$password=ConvertTo-SecureString ('A!m9'+[Convert]::ToBase64String($bytes)) -AsPlaintext -Force
$user=$null;$credential=$null;$imported=$false
$certutil=Join-Path $env:SystemRoot 'System32/certutil.exe'
$acl=Get-Acl -LiteralPath $Directory
$hostBefore=@(Host-SigningState)
$hostBeforeJson=$hostBefore|ConvertTo-Json -Depth 4 -Compress
$packageAcl=$null;$parentAcl=$null;$packageDacl=$null;$parentDacl=$null
if ($separatePayload) {
 $packageAcl=Get-Acl -LiteralPath $PackageDirectory;$parentAcl=Get-Acl -LiteralPath $packageParent
 $packageDacl=$packageAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
 $parentDacl=$parentAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
}
$desktopOriginal=@{window_station=[AIMeLabDesktop]::Read('window_station');desktop=[AIMeLabDesktop]::Read('desktop');session_namespace=[AIMeLabDesktop]::Read('session_namespace')}
$originalDacl=$acl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
$result=@{schema='aime.v2.signature-trust-lab.v1';result='in-progress';user_name=$name;account_created=$false
 account_removed=$false;profile_removed=$false;root_imported=$false;root_import_attempted=$false;root_restored=$false;directory_dacl_restored=$false
 initiator_sid=[Security.Principal.WindowsIdentity]::GetCurrent().User.Value;initiator_session=[Diagnostics.Process]::GetCurrentProcess().SessionId;machine_name=[Environment]::MachineName
 expected_thumbprint=$ExpectedThumbprint;certificate_der_sha256=$identity.certificate_der_sha256;run_id=$name.Substring(7);user_sid=$null
 profiles_root=$profilesRoot;profile_path=$null;initial_root_absent=$false;hive_mount_attempted=$false;hive_mounted_by_lab=$false;owned_processes_exited=$false
 separate_payload=[bool]$separatePayload;full_local_acceptance=[bool]$FullLocalAcceptance;candidate_seal=$CandidateSeal;previous_package=$PreviousPackageDirectory;previous_zip=$PreviousZip
 journal_dacl_original=$null;journal_dacl_changed=$null;journal_dacl_restored=$false
 old_package_dacl_original=$oldDacl;old_package_dacl_changed=$null;old_package_dacl_restored=(-not $FullLocalAcceptance)
 desktop_dacl_original=$desktopOriginal;desktop_dacl_changed=@{};desktop_dacl_restored=$false;owned_processes=@();current_phase='prepared'
 command_files=@();command_files_removed=$false
 validation_scope='signature-only';evidence_directory=$Directory;package_directory=$PackageDirectory
 host_stores_before=$hostBefore;host_stores_unchanged=$false;my_private_key_preserved=$false
 package_dacl_changed=$null;parent_dacl_changed=$null;package_dacl_original=$packageDacl;parent_dacl_original=$parentDacl;directory_dacl_original=$originalDacl;directory_dacl_changed=$null
 package_dacl_restored=(-not $separatePayload);parent_dacl_restored=(-not $separatePayload)
 environment='fresh standard Windows account on development host';clean=@();controlled=@();negative=@();cleanup_errors=@()
 os_version=[Environment]::OSVersion.Version.ToString();signtool_sha256=(Get-FileHash -LiteralPath $SignTool -Algorithm SHA256).Hash.ToLowerInvariant()}
Save-Json $result
try {
 if ($null -ne (Get-LocalUser -Name $name -ErrorAction SilentlyContinue)) {throw 'SIGNATURE_LAB_ACCOUNT_EXISTS'}
 $user=New-LocalUser -Name $name -Password $password -Description 'AIMe isolated Authenticode verification'
 $result.account_created=$true;$result.user_sid=$user.SID.Value;Save-Json $result
 $journal=Join-Path $Directory 'trust-result.json';$journalAcl=Get-Acl -LiteralPath $journal
 $result.journal_dacl_original=$journalAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
 $journalAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,'Write,Delete,ChangePermissions,TakeOwnership','Deny'))
 $result.journal_dacl_changed=$journalAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access);Save-Json $result
 Set-Acl -LiteralPath $journal -AclObject $journalAcl
 Add-LocalGroupMember -SID ([Security.Principal.SecurityIdentifier]::new('S-1-5-32-545')) -Member $user
 $rule=[Security.AccessControl.FileSystemAccessRule]::new($user.SID,'Modify','ContainerInherit,ObjectInherit','None','Allow')
 $acl.AddAccessRule($rule)
 $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,'Write,DeleteSubdirectoriesAndFiles,ChangePermissions,TakeOwnership','None','None','Deny'))
 $result.directory_dacl_changed=$acl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
 Save-Json $result
 Set-Acl -LiteralPath $Directory -AclObject $acl
 if ($separatePayload) {
  $writeRights=[Security.AccessControl.FileSystemRights]::Write -bor [Security.AccessControl.FileSystemRights]::Delete `
   -bor [Security.AccessControl.FileSystemRights]::DeleteSubdirectoriesAndFiles `
   -bor [Security.AccessControl.FileSystemRights]::ChangePermissions -bor [Security.AccessControl.FileSystemRights]::TakeOwnership
  $packageAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,$writeRights,'ContainerInherit,ObjectInherit','None','Deny'))
  $packageAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,'ReadAndExecute','ContainerInherit,ObjectInherit','None','Allow'))
  $result.package_dacl_changed=$packageAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
  Save-Json $result
  Set-Acl -LiteralPath $PackageDirectory -AclObject $packageAcl
  $parentAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,$writeRights,'None','None','Deny'))
  $parentAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,'ReadAndExecute','None','None','Allow'))
  $result.parent_dacl_changed=$parentAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
  Save-Json $result
  Set-Acl -LiteralPath $packageParent -AclObject $parentAcl
  $result.package_dacl_changed=$packageAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
  $result.parent_dacl_changed=$parentAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
  Save-Json $result
 }
 if($FullLocalAcceptance) {
  $oldAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,$writeRights,'ContainerInherit,ObjectInherit','None','Deny'))
  $oldAcl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($user.SID,'ReadAndExecute','ContainerInherit,ObjectInherit','None','Allow'))
  $result.old_package_dacl_changed=$oldAcl.GetSecurityDescriptorSddlForm([Security.AccessControl.AccessControlSections]::Access)
  Save-Json $result;Set-Acl -LiteralPath $PreviousPackageDirectory -AclObject $oldAcl
 }
 $credential=[Management.Automation.PSCredential]::new($env:COMPUTERNAME+'\'+$name,$password)
 $who=Native (Join-Path $env:SystemRoot 'System32/whoami.exe') @('/user','/fo','csv','/nh') 'user-identity'
 if ($who.exit_code -ne 0 -or (Get-Content -LiteralPath (Join-Path $Directory $who.log) -Raw) -notmatch [regex]::Escape($user.SID.Value)) {throw 'SIGNATURE_LAB_USER'}
 $groups=Native (Join-Path $env:SystemRoot 'System32/whoami.exe') @('/groups','/fo','csv','/nh') 'user-groups'
 if ($groups.exit_code -ne 0 -or (Get-Content -LiteralPath (Join-Path $Directory $groups.log) -Raw) -match 'S-1-5-32-544') {throw 'SIGNATURE_LAB_ADMIN'}
 $result.user_is_admin=$false
 $profile=Get-CimInstance Win32_UserProfile|Where-Object {$_.SID -ceq $user.SID.Value}
 if($null -eq $profile){throw 'SIGNATURE_LAB_PROFILE_MISSING'}
 $profileBase=[Environment]::ExpandEnvironmentVariables((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList').ProfilesDirectory)
 Assert-LabProfileBoundary $name $user.SID.Value $profile.LocalPath $profileBase
 $result.profile_path=$profile.LocalPath;$result.profiles_root=$profileBase;Save-Json $result
 if($FullLocalAcceptance) {
  $result.validation_scope='DD07-DD09 same-account ordinary release acceptance'
  $keyboardScript='$ErrorActionPreference='+"'Stop';`$ProgressPreference='SilentlyContinue';[Console]::OutputEncoding=[Text.UTF8Encoding]::new(`$false); & {"+
   (Get-Command Initialize-LabKeyboard).Definition+"} '"+$user.SID.Value+"' | ConvertTo-Json -Depth 4 -Compress"
  $keyboardEncoded=[Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($keyboardScript))
  $keyboard=Native (Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe') @('-NoLogo','-NoProfile','-NonInteractive','-EncodedCommand',$keyboardEncoded) 'user-keyboard'
  if($keyboard.exit_code -ne 0){throw 'SIGNATURE_LAB_KEYBOARD'}
  $result.user_keyboard=Get-Content -LiteralPath (Join-Path $Directory $keyboard.log) -Raw -Encoding UTF8|ConvertFrom-Json
  Save-Json $result
  $result.binding=Local-Check @('--bind-lab-payload','--seal',$CandidateSeal) 'payload-bind-before'
  $userArguments=@('--sid',$user.SID.Value,'--profile',$profile.LocalPath)
  $result.T0=Local-Check ($userArguments+@('--local-trust','T0','--powershell',$PowerShell7)) 'T0'
  Save-Json $result
 }
 if($FullLocalAcceptance) {
  # T0 already records the precise Windows status and this user's certificate stores for both final PE files.
  $roots=@($result.T0.user_stores|Where-Object {$_.store -ceq 'Root'})
  if($result.T0.result -cne 'passed' -or $roots.Count -ne 1 -or $roots[0].certificates.Count -ne 0) {throw 'SIGNATURE_LAB_INITIAL_TRUST'}
 } else {
  $initial=Native $certutil @('-user','-store','Root',$ExpectedThumbprint) 'root-before'
  if ($initial.exit_code -eq 0 -or (Get-Content -LiteralPath (Join-Path $Directory $initial.log) -Raw) -notmatch '(?i)0x(80092004|80070002|80090011)') {throw 'SIGNATURE_LAB_INITIAL_TRUST'}
  foreach($file in @('AIMe.exe','core/AIMeCore.exe')) {
   $entry=Verify $file 'clean'
   $logText=Get-Content -LiteralPath (Join-Path $Directory $entry.log) -Raw
   if ($entry.exit_code -eq 0 -or $logText -notmatch 'Number of errors:\s+1' -or
    $logText -notmatch 'A certificate chain processed, but terminated in a root\s+certificate which is not trusted by the trust provider' -or
    $logText -notmatch [regex]::Escape($ExpectedThumbprint)) {throw 'SIGNATURE_LAB_CLEAN_RESULT'}
   $entry.classification='self-signed-untrusted-root';$result.clean+=$entry
  }
 }
 $result.initial_root_absent=$true;Save-Json $result
 if($FullLocalAcceptance) {
  $result.runtime=Local-Check ($userArguments+@('--local-runtime','--seal',$CandidateSeal)) 'DD07-DD08-runtime' 1800000
  Save-Json $result
 }
 $publicRoot=if($separatePayload){Join-Path $PackageDirectory 'licenses/signing'}else{$PackageDirectory}
 $cer=Join-Path $publicRoot 'development.cer'
 $identity=Get-Content -LiteralPath (Join-Path $publicRoot 'development-identity.json') -Raw|ConvertFrom-Json
 $certificate=[Security.Cryptography.X509Certificates.X509Certificate2]::new([IO.File]::ReadAllBytes($cer))
 try {
  if ($certificate.Thumbprint -cne $ExpectedThumbprint -or $certificate.HasPrivateKey -or
   (Get-FileHash -LiteralPath $cer -Algorithm SHA256).Hash.ToLowerInvariant() -cne $identity.certificate_der_sha256) {throw 'SIGNATURE_LAB_CER_PIN'}
 } finally {$certificate.Dispose()}
 $result.root_import_attempted=$true;Save-Json $result
 $import=Native $certutil @('-user','-addstore','Root',$cer) 'root-import' 300000
 if ($import.exit_code -ne 0) {throw 'SIGNATURE_LAB_IMPORT'}
 $imported=$true;$result.root_imported=$true;Save-Json $result
 foreach($file in @('AIMe.exe','core/AIMeCore.exe')) {
  $entry=Verify $file 'controlled'
  if ($entry.exit_code -ne 0) {throw 'SIGNATURE_LAB_CONTROLLED_RESULT'}
  $result.controlled+=$entry
 }
 if($FullLocalAcceptance) {
  $result.T1=Local-Check ($userArguments+@('--local-trust','T1','--powershell',$PowerShell7)) 'T1'
  $remove=Native $certutil @('-user','-delstore','Root',$ExpectedThumbprint) 'root-remove' 300000
  if($remove.exit_code -ne 0){throw 'SIGNATURE_LAB_ROOT_REMOVE'}
  $imported=$false
  $result.T2=Local-Check ($userArguments+@('--local-trust','T2','--powershell',$PowerShell7)) 'T2'
  $result.root_restored=$true;Save-Json $result
  $result.rollback=Local-Check ($userArguments+@('--local-rollback','--previous-package',$PreviousPackageDirectory,'--previous-zip',$PreviousZip)) 'DD09-rollback' 900000
  $result.binding_after=Local-Check @('--bind-lab-payload','--seal',$CandidateSeal) 'payload-bind-after'
  if($result.binding.inventory_sha256 -cne $result.binding_after.inventory_sha256 -or $result.binding.zip_sha256 -cne $result.binding_after.zip_sha256){throw 'SIGNATURE_LAB_PAYLOAD_DRIFT'}
  $result.payload_unchanged=$true;Save-Json $result
 }
 foreach($type in @('unsigned','bad-digest','no-timestamp','wrong-certificate','failed-timestamp')) {
  $file='negative/'+$type+'.exe';$path=Join-Path $PackageDirectory $file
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
 try {Complete-LabCleanup} finally {$password.Dispose()}
}
if($result.result -cne 'passed' -or -not $result.cleanup_complete -or -not $result.account_removed -or -not $result.profile_removed -or -not $result.root_restored -or -not $result.package_dacl_restored -or -not $result.parent_dacl_restored `
 -or -not $result.journal_dacl_restored -or -not $result.old_package_dacl_restored -or -not $result.desktop_dacl_restored -or -not $result.host_stores_unchanged -or -not $result.my_private_key_preserved){throw 'SIGNATURE_LAB_FAILED'}
$result | ConvertTo-Json -Depth 10
