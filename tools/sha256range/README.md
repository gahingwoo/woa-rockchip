# sha256range

The SHA-256 of a range of a disk or a file, every byte read past the cache.
Read only.

    sha256range PATH OFFSET LENGTH [SHA256]

    sha256range \\.\PhysicalDrive0 33554432 1310720

Exit code: 0 the SHA-256 is the one given (or none was given), 1 it is another
one, 2 the range could not be read. `empty=1` in the output: only zeros.

It is on the WinPE media as `woa-tools\sha256range.exe`. Maskrom Studio uses it
when Windows and Armbian are written over MaskROM together: before the install
changes anything, WinPE compares the Armbian partition and Armbian's U-Boot
with what the PC sent. Maskrom Studio looks for this file to know that a WinPE
can do that, so its name, arguments and exit codes stay as they are.

    msbuild tools\sha256range\sha256range.vcxproj /p:Configuration=Release /p:Platform=ARM64
