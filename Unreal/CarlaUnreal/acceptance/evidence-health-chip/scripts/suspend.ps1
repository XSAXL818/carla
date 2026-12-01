param(
  [Parameter(Mandatory=$true)][int]$ProcId,
  [int]$Seconds = 25
)
$sig = @'
using System;
using System.Runtime.InteropServices;
public static class NtProbe {
  [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
  [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool CloseHandle(IntPtr h);
}
'@
Add-Type -TypeDefinition $sig
# PROCESS_QUERY_INFORMATION 0x0400 | PROCESS_SUSPEND_RESUME 0x0800 | PROCESS_QUERY_LIMITED_INFORMATION 0x1000
$handle = [NtProbe]::OpenProcess(0x1C00, $false, $ProcId)
if ($handle -eq [IntPtr]::Zero) { "FAILED to open pid $ProcId err=$([System.Runtime.InteropServices.Marshal]::GetLastWin32Error())"; exit 1 }
"pid=$ProcId handle=$handle"
"suspend at   " + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss.fff')
$rc = [NtProbe]::NtSuspendProcess($handle)
"suspend rc=$rc"
for ($i = 1; $i -le $Seconds; $i++) { Start-Sleep -Seconds 1 }
"resume at    " + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss.fff')
$rc2 = [NtProbe]::NtResumeProcess($handle)
"resume rc=$rc2"
$null = [NtProbe]::CloseHandle($handle)
"closed"
