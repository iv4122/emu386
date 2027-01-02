' Runs inside a fresh Windows 2000, from the CD that tools/get_cpuz.sh makes.
' Copies CPU-Z to the hard disk and puts a shortcut on the desktop of all users.
Set files = CreateObject("Scripting.FileSystemObject")
Set shell = CreateObject("WScript.Shell")
from = files.GetParentFolderName(WScript.ScriptFullName)
folder = shell.RegRead("HKLM\Software\Microsoft\Windows\CurrentVersion\ProgramFilesDir") & "\CPU-Z"
If Not files.FolderExists(folder) Then files.CreateFolder folder
For Each name In Array("cpuz.exe", "cpuz.ini", "readme.txt")
    files.CopyFile files.BuildPath(from, UCase(name)), folder & "\" & name, True
    files.GetFile(folder & "\" & name).Attributes = 0  ' not read-only as on the CD
Next
Set link = shell.CreateShortcut(shell.SpecialFolders("AllUsersDesktop") & "\CPU-Z.lnk")
link.TargetPath = folder & "\cpuz.exe"
link.WorkingDirectory = folder
link.Description = "Shows the processor, the board and the memory"
link.Save
shell.Popup "CPU-Z is installed, its shortcut is on the desktop.", 5, "emu386", 64
