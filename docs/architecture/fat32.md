# FAT32 disks

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

At boot the kernel mounts the first disk with a FAT32 volume at `/disk`. What is saved there
survives a restart, and Windows, Linux and macOS can read the same disk image. Everything else
in the tree lives in memory ([File systems](filesystem.md)). Without such a disk there is no
`/disk`, and the rest works as before.

| File | What is in it |
| --- | --- |
| `fs/storage.c` | Which disk is mounted at `/disk`, and what `disks` prints about it |
| `fs/fat32/fat32.c` | The operations that the VFS calls, and the files in use |
| `fs/fat32/boot.c` | The boot sector and the partition table, and formatting a new disk |
| `fs/fat32/volume.c` | The cache of sectors, the FSInfo sector, and the FAT with its chains of clusters |
| `fs/fat32/directory.c` | Finding, writing and deleting entries |
| `fs/fat32/names.c` | Long and short names, and comparing them |
| `fs/fat32/file.c` | Reading, writing and resizing files |
| `fs/fat32/rename.c` | Renaming, also when it was cut off |

The driver reaches the disk through the [block device interface](drivers.md#disks).

## Which disks

`storage_init` runs at boot, after the initial files were unpacked, so that none of them can
land on a disk. It prints nothing. The shell's `disks` command says for each disk how much space
there is, or why it is not mounted:

```text
> disks
Disk 0: QEMU HARDDISK, 512.0 MiB (1048576 sectors), primary master
  FAT32 at /disk, 510.9 MiB, 510.9 MiB free
```

- **With and without partitions.** The volume can fill the whole disk, or be the first FAT32
  partition of an MBR partition table. GPT is not supported yet.
- **Refused.** FAT12, FAT16, sectors of another size than 512 bytes, and a volume whose numbers
  contradict each other or do not fit on the disk.
- **Read-only.** A volume that can be read, but not changed safely, is mounted read-only:
  without a valid FSInfo sector, or when the last reserved sector is in use, which is needed
  [for renaming](#renaming). It also becomes read-only when the driver finds damage, or when
  writing anything but the contents of a file fails, because then nobody knows what the disk
  holds. `disks` prints the reason.

## Formatting

**The kernel formats a disk only if a script has just made it.** `make run` and
`run-windows.ps1` start a new image with this line, and the rest of the first sector is zero:

```text
QWERTY OS NEW DISK: FORMAT ME AS FAT32
```

`fat32_format_new` compares the whole first sector, all 512 bytes. Every other disk stays as it
is, also one that is empty or full of zeros. The scripts write the mark only into a file that they
are just making, before it gets its name. They never change an image that exists, because Qwerty OS
may be running on it.

The boot sector takes the place of the mark at the very end, after everything else was written
and flushed. So if formatting is interrupted, the mark is still there, and the next boot formats
the disk again from the start. Nothing can be lost, because a disk with the mark has never had a
file system.

The clusters have the sizes that Windows uses: 512 bytes up to 260 MiB, and 4 KiB up to 8 GiB.
A disk needs at least 33 MiB, because with fewer clusters other systems would take it for FAT16.

## The order of writes

The owner ends a session by closing the QEMU window, so every sector can be the last one. The
driver writes through: when a call returns, the disk has everything. And within a call it orders
the sectors so that the volume is sound after each of them. The worst that can happen is that some
clusters belong to no file, or that a file has more of them than its size needs. That space is lost
until a tool such as `fsck.fat` or `chkdsk` frees it, but no file is damaged and no two files share
a cluster.

| Change | Order |
| --- | --- |
| A file grows | The chain, then the contents, then the entry with the size, and until then nobody sees what is behind the old one. The new clusters are linked from the last one back, and the end of the old chain points to them last |
| A file shrinks | The entry with the size, then the end of the chain, then the clusters that are free now |
| New file | The sectors with the start of a long name, then the one with the short name, which makes it a file |
| New directory | Its cluster with `.` and `..`, then its entry |
| A directory grows | The new clusters are filled with zeros, then linked |
| Removed | The short name, then the rest of the long name. The clusters come free when the last descriptor is closed |
| Any change of the FAT | The first FAT, then the second |

- **Overwriting.** A write inside a file replaces its sectors one by one. If it is cut off, some
  of them are new and some are old. Programs that need all or nothing write a second file and
  rename it ([Using files](filesystem.md#using-files)).
- **Two FATs.** They can differ by the one sector that was written last, and by more after a power
  cut. Everyone reads the first one. The next session that changes something copies it over the
  second one before that.
- **FSInfo.** This sector has the number of free clusters, which would be wrong most of the
  time. The first change of a session sets it to "unknown", which every system understands.
  `halt` and `reboot` put the number back. The driver itself never believes it, and counts when
  it mounts the disk: that reads the whole FAT, and later all other threads would have to wait
  for it. In QEMU without KVM it takes 40 ms of the boot with the usual disk of 512 MiB. Smaller
  disks can have smaller clusters, and more of them: 256 MiB take 190 ms. Very large ones take
  longer than half a second, 8 GiB 650 ms. "Unknown" at the start of a session means that the
  last one was cut off, and it stays until something changes, because until then the two FATs
  may differ. A session that only reads writes nothing at all.
- **Flushes.** The disk has its own cache, which only a power cut can empty, not the end of QEMU.
  It saves the sectors in any order. So the driver flushes it where one of them relies on another:
  - when a file grows, after its chain and its contents and before the entry has the new size. If
    the new clusters are in another sector of the FAT than the end of the old chain, also before
    that end points to them;
  - when a file is cut, after the entry has the new size and before anything behind it is used for
    something else. If the rest of the chain has its end in another sector of the FAT than the
    clusters that come free, also between the two;
  - when a file is removed, after its short name is gone, before its clusters come free and the
    rest of its long name goes;
  - before every rename, so that the contents of the file are there before its new name is, and
    after a rename that takes one write, before the clusters of a replaced file come free and the
    rest of the old long name goes. So a file that is [saved safely](filesystem.md#using-files) has
    all of its old contents or all of the new ones;
  - after a new directory and the new clusters of one that grows were filled, before anything leads
    there. What was in the clusters before would show up as files;
  - between the sectors of an entry whose long name does not fit into one. The short name comes
    last. If only that was saved, the file would have lost its long name. At the end of a directory
    it would not be there at all, because the end mark is in the sector before. And after a rename
    the next mount would find both names and remove the old one, the only one that anybody sees;
  - at `halt` and `reboot`, before the last sector of formatting, between the steps of a rename,
    and after the first change of a session has set the count to "unknown".
- **Without a flush** are writes inside a file, new files without contents, removing such a file,
  and a new size or more contents for a file that was removed but is still open. Nothing relies on
  them. The flushes cost some time: with QEMU for Windows and an SSD, `cp` of 10 MiB, in 320 writes,
  takes 1.7 seconds instead of 1.4.
- **If a flush fails**, the call fails too, and the clusters that it took for a file or a directory
  come free again: no entry leads to them yet. If it is the one between the end of a chain that was
  cut and the clusters behind it, those stay in the chain until the file grows or is removed. So
  trying again does not use up the disk. After a flush for an entry that has let go of something,
  nobody knows what the disk holds, and the volume becomes read-only. So it does after one between
  the steps of a [rename](#renaming), whose record then has to stay for the next mount. One case can
  still lose clusters: a file that was removed is still open during a `vfs_sync`, closing it is the
  first change after that, and the flush before that change fails. A close has nobody to try again
  for, so its clusters stay marked as used, once.
- **After a power cut** every file can be opened, and the volume can still be changed. The last
  calls may be lost, back to the last flush. Each file has its size from before or after one of
  them, and everything up to that size is right. It has its full name or is gone. Only a write
  inside a file can be there in part, as when it is cut off. Some clusters may belong to no file,
  as above. `vfs_sync` makes sure that nothing is lost.

### Renaming

If the old and the new entry are in the same sector, one write does it, with a flush before and
after. If they are not, the new one is written first. The file then has two names for a moment,
but it is never without one, whoever opens the disk next. Two names must not stay, because
whichever is removed first frees the clusters of the other. So the driver writes the rename down
before, in the last reserved sector before the FATs, which is empty on every volume that common
tools make:

1. The record, with the places of both entries and the old one as it was.
2. The new entry. If it replaces a file, one write turns that file's entry into the new one, so the
   name has the complete old contents or the complete new ones.
3. The entry `..` of a directory that gets another parent.
4. The old entry goes.
5. The record is cleared. Only then do the clusters of a replaced file come free.

The disk's cache is flushed before the first step and after each of the steps 1 to 4. If only the
case of a name changes, the directory has the same name twice for that moment. Both lead to the
same contents.

If the session is cut off, the next mount looks at both places. If both have a name that starts at
the file's cluster, it does steps 3 to 5. If only one has, the rename has not begun or is done, and
the record is cleared. This also works when another system has used the disk in between:

- It wrote to the file under one of its names. The entry that was changed has the right size and
  time, so the file keeps that one, under the new name.
- It removed or emptied the file under one of its names, and the clusters are free. The other name
  then becomes an empty file, or goes if it is a directory.

**The limit of this:** between the cut and the next start of Qwerty OS, another system removes one
of the two names and gives its clusters to a new file, or it moves one of them to a third place.
Then two files share clusters, and nothing on the disk shows it without a walk through the whole
volume. `fsck.fat` and `chkdsk` find it.

## Names

- **Case.** Names keep the case they were given, and are found in any. This holds for the Latin,
  Greek and Cyrillic alphabets, with accents. Every other character is equal only to itself. So
  `Notes.txt` and `NOTES.TXT` are the same file, and `mv notes.txt Notes.txt` changes the
  spelling.
- **Characters.** The kernel uses UTF-8 and the disk UTF-16. Any Unicode character is allowed
  apart from control characters and `" * / : < > ? \ |`. A dot or a space at the end is not
  allowed either, because Windows cuts it off. Such names, and text that is not valid UTF-8, give
  `VFS_ERR_NAME`.
- **Length.** FAT32 has room for 255 UTF-16 units and the VFS for 255 bytes, which is less for
  names with accents. A longer name gives `VFS_ERR_NAME_TOO_LONG`. A file that another system gave
  a name of more than 255 bytes, or one that no path could contain, is listed under its short
  name and can be opened with it.
- **Short names.** Each file also has a name in the old 8.3 form, such as `ALONGN~1.TXT`. The
  file can be opened with either, and a new name must differ from both of every other file.

When a file is renamed onto one that exists, the entry keeps the spelling of the name that was
there.

## Nothing on the disk is trusted

Chains that lead into themselves, out of the volume or to a free cluster, files longer than their
chain, directories that contain themselves and impossible values in the boot sector: each of these
is found before it does harm. The call returns `VFS_ERR_DAMAGED`, and the volume becomes read-only,
so that what is damaged does not get worse. Every loop over a chain or a directory has an end.

The number of a cluster is checked where it is read: in an entry when the file is looked up, in
the FAT on the way along a chain. The functions that change the FAT check it again. For a number
that is too high, the sector of the FAT would be one inside somebody's file. Before a file is
removed or replaced, the driver goes along its whole chain: if that is broken, the file stays and
none of its clusters is freed, because it may lead into the chain of another file.

An entry in use is known by its place on the disk, so on a damaged disk the same file can be found
through two directories. If the two are different ones whose chains meet, the volume becomes
read-only: the place of an entry within its directory is only right for the one it was found in.
The same happens when two entries in use start at the same cluster, because removing one would free
the clusters of the other, and when an entry starts at a free cluster. A directory that does not
start with its own entry `.` is refused: its cluster may belong to a file by now.

Two cases are left, because finding them would take a walk through the whole volume:

- A damaged entry can lead to clusters that are free, or that are freed with another file. If a new
  file gets them before anybody opens that entry, the two share clusters, and changing one changes
  the other.
- A damaged entry or chain can lead into another file: the entry can start in the middle of that
  one, or the chain go on there. If it is as long from there as the size asks for, or longer, it
  looks right. A chain may be longer: that is what a session leaves that was cut off while a file
  grew. Removing the damaged file then frees clusters of the other one, and a new file can get them.

The other codes that only a disk returns are `VFS_ERR_IO` (the disk failed), `VFS_ERR_NO_SPACE`
and `VFS_ERR_READ_ONLY`, also for changing or removing a file with the read-only attribute.

## Cache

`fat_sector` keeps 32 pieces of 4 KiB, 128 KiB in all, with directories, the FAT and parts of
files. A sector in it is never newer than the disk. When a write fails, its sectors leave the
cache, because the disk may have either version. Whole sectors of files go straight between the
disk and the caller's buffer, up to 64 KiB at once.

## Tests

- **[Host tests](tests.md#host-tests)** (`tests/host/fat32_test.py`) run the driver on Linux with
  a disk in memory. They record each sector it writes, and after each of them they check the image
  with a reader of their own, `tests/host/fat32_image.py`, which shares no code with the driver.
- **`fstest /disk [n]`** runs the parts of [`fstest`](filesystem.md#tests) that suit a disk in the
  directory `/disk/fstest`, with the same random calls and the same model, 5,000 by default. It
  removes everything again. If it was cut off, the directory is still there and the test refuses to
  start: `rm -r /disk/fstest` removes it.
- **The [smoke test](tests.md#smoke-test)** formats a disk, kills QEMU in the middle of a write and
  goes on with the same disk, and reads a disk that was made without Qwerty OS.
