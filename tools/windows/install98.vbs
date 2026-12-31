' Runs inside a fresh Windows 98, from the CD that tools/get_cpuz.sh makes.
' 1. CPU-Z: copies it to the hard disk and puts a shortcut on the desktop.
' 2. Clock: no own change to daylight saving time, because the clock of the phone or PC already includes it.
Set files = CreateObject("Scripting.FileSystemObject")
Set shell = CreateObject("WScript.Shell")
folder = shell.RegRead("HKLM\Software\Microsoft\Windows\CurrentVersion\ProgramFilesDir") & "\CPU-Z"
If Not files.FolderExists(folder) Then files.CreateFolder folder
program = folder & "\cpuz_w9x.exe"
files.CopyFile files.BuildPath(files.GetParentFolderName(WScript.ScriptFullName), "CPUZ.EXE"), program, True
files.GetFile(program).Attributes = 0  ' not read-only as on the CD
Set link = shell.CreateShortcut(shell.SpecialFolders("Desktop") & "\CPU-Z.lnk")
link.TargetPath = program
link.WorkingDirectory = folder
link.Description = "Shows the processor, the board and the memory"
link.Save
shell.RegWrite "HKLM\System\CurrentControlSet\Control\TimeZoneInformation\DisableAutoDaylightTimeSet", 1, "REG_DWORD"
shell.Popup "CPU-Z is installed, its shortcut is on the desktop. The clock is set up.", 5, "emu386", 64
