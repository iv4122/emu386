' Settings for a new Windows 2000 image: 800x600 in 16-bit color, starts without asking for a name and password, no screen saver,
' no "Configure Your Server" window at every start, and Internet Explorer uses the network card without asking first.
Set shell = CreateObject("WScript.Shell")
video = "HKLM\SYSTEM\CurrentControlSet\Hardware Profiles\Current\System\CurrentControlSet\Services\cirrus\Device0\"
For Each place In Array(video, video & "Mon11223344\")  ' the second: for the monitor, which has this name when it doesn't tell its own
    shell.RegWrite place & "DefaultSettings.XResolution", 800, "REG_DWORD"
    shell.RegWrite place & "DefaultSettings.YResolution", 600, "REG_DWORD"
    shell.RegWrite place & "DefaultSettings.BitsPerPel", 16, "REG_DWORD"
    shell.RegWrite place & "DefaultSettings.VRefresh", 60, "REG_DWORD"
    shell.RegWrite place & "DefaultSettings.Flags", 0, "REG_DWORD"
Next
' Without a password, Windows would do this only once and then ask again
password = "emu386"
shell.Run "net user Administrator " & password, 0, True
logon = "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon\"
shell.RegWrite logon & "AutoAdminLogon", "1"
shell.RegWrite logon & "DefaultUserName", "Administrator"
shell.RegWrite logon & "DefaultPassword", password
shell.RegWrite "HKCU\Software\Microsoft\Windows NT\CurrentVersion\Setup\Welcome\srvwiz", 0, "REG_DWORD"
shell.RegWrite "HKCU\Control Panel\Desktop\ScreenSaveActive", "0"
shell.RegWrite "HKEY_USERS\.DEFAULT\Control Panel\Desktop\ScreenSaveActive", "0"
shell.RegWrite "HKCU\Software\Microsoft\Internet Connection Wizard\Completed", 1, "REG_DWORD"
shell.RegWrite "HKCU\Software\Microsoft\Windows\CurrentVersion\Internet Settings\EnableAutodial", 0, "REG_DWORD"
shell.RegWrite "HKCU\Software\Microsoft\Internet Explorer\Main\Start Page", "about:blank"
' Today's pages have scripts that it doesn't understand. Without this it asks at every error whether to look for it
shell.RegWrite "HKCU\Software\Microsoft\Internet Explorer\Main\Disable Script Debugger", "yes"
shell.RegWrite "HKCU\Software\Microsoft\Internet Explorer\Main\Error Dlg Displayed On Every Error", "no"
