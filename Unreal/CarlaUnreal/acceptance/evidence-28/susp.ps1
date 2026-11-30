param([Parameter(Mandatory=$true)][int]$Id, [Parameter(Mandatory=$true)][ValidateSet('suspend','resume')][string]$Action)
Add-Type -Namespace Win32 -Name Nt -MemberDefinition @'
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr hProcess);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr hProcess);
'@
$p = [System.Diagnostics.Process]::GetProcessById($Id)
if ($Action -eq 'suspend') { $rc = [Win32.Nt]::NtSuspendProcess($p.Handle) } else { $rc = [Win32.Nt]::NtResumeProcess($p.Handle) }
# NtSuspendProcess returns the previous suspend count (>=0 on success), so only report the raw value
"{0} pid={1} rc={2} threads={3}" -f $Action, $Id, $rc, $p.Threads.Count
