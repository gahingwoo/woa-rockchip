# Make room for Armbian next to Windows

`Shrink-ForArmbian.ps1` shrinks the running Windows so that free space lies
at the end of the eMMC. Maskrom Studio then writes Armbian there.
Windows 10 19041+ and Windows 11.

1. Open PowerShell as administrator in this folder.
2. Look first, nothing is changed: `.\shrink-for-armbian.cmd -Check -SizeGB 16`
3. Shrink: `.\shrink-for-armbian.cmd -SizeGB 16` and type `YES`.
   At least 8 GB, 16 recommended. Windows keeps 4 GB free for itself.

The firmware at the start of the disk and all other partitions are compared
before and after. If a step fails, the script takes its changes back and
names each one. The log is in `C:\ProgramData\woa-shrink`.

| Message | What to do |
| --- | --- |
| 11 not enough space | free up space, or ask for less |
| 12 encrypted | `manage-bde -off C:`, wait until it is finished |
| 13 file system errors | `chkdsk C: /f`, restart |
| 14 restart pending | restart, run again |
| 16 unmovable files | `-PreparePagefile`, restart, run again (the page file comes back by itself) |
| 20 Recovery partition behind C: | run again with `-MoveRecovery` (WinRE moves into `C:\Recovery`) |

New installation: set `WOA_DEPLOY_ARMBIAN_GB=16` before `deploy-windows.cmd`
and the space is left free from the start.
