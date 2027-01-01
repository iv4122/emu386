' Settings for a new Windows 98 image: 800x600 in 16-bit color, no question for a network password at every start, and
' Internet Explorer uses the network card without asking first.
Set shell = CreateObject("WScript.Shell")
shell.RegWrite "HKEY_CURRENT_CONFIG\Display\Settings\Resolution", "800,600"
shell.RegWrite "HKEY_CURRENT_CONFIG\Display\Settings\BitsPerPixel", "16"
shell.RegWrite "HKLM\Network\Logon\PrimaryProvider", ""
shell.RegWrite "HKCU\Software\Microsoft\Internet Connection Wizard\Completed", 1, "REG_DWORD"
shell.RegWrite "HKCU\Software\Microsoft\Windows\CurrentVersion\Internet Settings\EnableAutodial", 0, "REG_BINARY"
shell.RegWrite "HKCU\Software\Microsoft\Internet Explorer\Main\Start Page", "about:blank"
