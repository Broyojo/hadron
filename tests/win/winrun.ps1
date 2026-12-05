# winrun.ps1: run a test program on a Windows machine in the logged-in desktop session, as the
# reference runs in tests/win/reference/ were made (docs/findings.md #86). Programs started over SSH
# have no desktop; a scheduled task with an interactive logon does, under the same account.
param([Parameter(Mandatory)][string]$Cmd, [Parameter(Mandatory)][string]$Out, [int]$Timeout = 180)
$name = "winrun-" + [guid]::NewGuid().ToString('N').Substring(0, 8)
Remove-Item $Out -ErrorAction SilentlyContinue
$action = New-ScheduledTaskAction -Execute "conhost.exe" -Argument "--headless cmd.exe /c $Cmd > `"$Out`" 2>&1" -WorkingDirectory C:\winref
$principal = New-ScheduledTaskPrincipal -UserId "$env:COMPUTERNAME\$env:USERNAME" -LogonType Interactive -RunLevel Limited
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -ExecutionTimeLimit (New-TimeSpan -Seconds $Timeout)
Register-ScheduledTask -TaskName $name -Action $action -Principal $principal -Settings $settings | Out-Null
Start-ScheduledTask -TaskName $name
$deadline = (Get-Date).AddSeconds($Timeout + 10)
Start-Sleep -Milliseconds 500
while ((Get-ScheduledTask -TaskName $name).State -eq 'Running' -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 300 }
$result = (Get-ScheduledTaskInfo -TaskName $name).LastTaskResult
Unregister-ScheduledTask -TaskName $name -Confirm:$false
if (Test-Path $Out) { Get-Content $Out }
if ($result -ne 0) { "winrun: exit $result" }
