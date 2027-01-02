' Settings for a new Windows XP image: 800x600 in 16-bit color, no screen saver, no messages about updates, virus scanners and the
' tour of Windows, and Internet Explorer uses the network card without asking first.
Set shell = CreateObject("WScript.Shell")
' The graphics card's place has a number of its own. Windows notes it here at every start: \REGISTRY\Machine\System\CurrentControlSet\...
' (RegRead can't read a value with "\" in its name.)
GetObject("winmgmts:root\default:StdRegProv").GetStringValue &H80000002, "HARDWARE\DEVICEMAP\VIDEO", "\Device\Video0", video
video = "HKLM\SYSTEM\CurrentControlSet\Hardware Profiles\Current\System" & Mid(video, InStr(1, video, "\CurrentControlSet\", 1)) & "\"
For Each place In Array(video, video & "Mon11223344\")  ' the second: for the monitor, which has this name when it doesn't tell its own
    shell.RegWrite place & "DefaultSettings.XResolution", 800, "REG_DWORD"
    shell.RegWrite place & "DefaultSettings.YResolution", 600, "REG_DWORD"
    shell.RegWrite place & "DefaultSettings.BitsPerPel", 16, "REG_DWORD"
    shell.RegWrite place & "DefaultSettings.VRefresh", 60, "REG_DWORD"
    shell.RegWrite place & "DefaultSettings.Flags", 0, "REG_DWORD"
Next
shell.RegWrite "HKCU\Control Panel\Desktop\ScreenSaveActive", "0"
shell.RegWrite "HKEY_USERS\.DEFAULT\Control Panel\Desktop\ScreenSaveActive", "0"
center = "HKLM\SOFTWARE\Microsoft\Security Center\"
For Each name In Array("AntiVirusDisableNotify", "FirewallDisableNotify", "UpdatesDisableNotify")
    shell.RegWrite center & name, 1, "REG_DWORD"
Next
shell.RegWrite "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\WindowsUpdate\Auto Update\AUOptions", 1, "REG_DWORD"  ' there are none any more
shell.RegWrite "HKCU\Software\Microsoft\Windows\CurrentVersion\Applets\Tour\RunCount", 0, "REG_DWORD"
shell.RegWrite "HKCU\Software\Microsoft\Internet Connection Wizard\Completed", 1, "REG_DWORD"
shell.RegWrite "HKCU\Software\Microsoft\Windows\CurrentVersion\Internet Settings\EnableAutodial", 0, "REG_DWORD"
shell.RegWrite "HKCU\Software\Microsoft\Internet Explorer\Main\Start Page", "about:blank"
' Today's pages have scripts that it doesn't understand. Without this it asks at every error whether to look for it
shell.RegWrite "HKCU\Software\Microsoft\Internet Explorer\Main\Disable Script Debugger", "yes"
shell.RegWrite "HKCU\Software\Microsoft\Internet Explorer\Main\Error Dlg Displayed On Every Error", "no"
shell.RegWrite "HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Desktop\CleanupWiz\NoRun", 1, "REG_DWORD"  ' asks about icons after 60 days
' The PC's clock is the one of the phone. A time server would set it to the time of the zone in the image, which is another one
shell.RegWrite "HKLM\SYSTEM\CurrentControlSet\Services\W32Time\Parameters\Type", "NoSync"
On Error Resume Next
shell.RegDelete "HKCU\Software\Microsoft\Windows\CurrentVersion\Run\MSMSGS"  ' Windows Messenger: its service has ended
