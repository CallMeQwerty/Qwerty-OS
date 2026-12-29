# File systems

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

Everything that uses files goes through the virtual file system (VFS), whichever file system
they are in. There are two kinds. A RAM file system is mounted at `/` at boot: the kernel unpacks
the [initial files](#initial-files) into it, and what is changed or added later is gone after a
reboot. The first FAT32 disk is mounted at `/disk`, and what is there stays:
[FAT32 disks](fat32.md) describes that driver.

| File | What is in it |
| --- | --- |
| `fs/vfs.h` | The API for callers: the shell and the apps |
| `fs/vfs.c` | Paths, the mount table and open files |
| `fs/file.h`, `fs/descriptors.c` | Open files for an owner with a handle table of its own, and the kernel's table with its descriptors |
| `fs/filesystem.h` | What a file system implements: `struct vnode`, `struct fs_ops`, `struct filesystem` |
| `fs/ramfs.c` | The RAM file system |
| `fs/fat32/`, `fs/storage.c` | [FAT32](fat32.md), and mounting a disk at `/disk` |
| `fs/path.c` | The text of a path, to put together and take apart: `struct path` |
| `fs/cwd.c` | A current directory, and the paths that begin there |
| `fs/tree.c` | Listing a directory, removing one with everything in it, and counting what that is |
| `fs/initrd.c`, `fs/ustar.c` | The initial files: finding the archive at boot, and unpacking it |
| `fs/fs_selftest.c`, `fs/fs_stress.c`, `fs/fs_files.c` | The self-test at boot, and the `fstest` command |

The shell's commands for files are in `shell/files.c` and `shell/transfer.c`
([Files and directories](shell.md#files-and-directories)).

## Using files

```c
int fd = vfs_open("/notes.txt", VFS_WRITE | VFS_CREATE | VFS_TRUNCATE);
if (fd < 0) {
    kprintf("/notes.txt: %s\n", vfs_error_text(fd));
    return;
}
int32_t n = vfs_write(fd, text, len);
if (n < 0)
    kprintf("/notes.txt: %s\n", vfs_error_text(n));
else if ((uint32_t)n < len)
    kprintf("/notes.txt: only %d of %u bytes fit\n", n, len);
vfs_close(fd);
```

| Calls | What they do |
| --- | --- |
| `vfs_open`, `vfs_close`, `vfs_dup` | Descriptors. The flags are `VFS_READ`, `VFS_WRITE`, `VFS_CREATE`, `VFS_EXCLUSIVE`, `VFS_TRUNCATE` and `VFS_APPEND` |
| `vfs_read`, `vfs_write`, `vfs_seek`, `vfs_truncate`, `vfs_fstat` | An open file |
| `vfs_readdir` | The next entries of a directory opened with `VFS_READ`, as many as the caller has room for, each with its name, type and size |
| `vfs_stat`, `vfs_mkdir`, `vfs_unlink`, `vfs_rmdir`, `vfs_rename` | Files and directories by path |
| `vfs_rename_onto` (`fs/file.h`) | `vfs_rename` that replaces only the file that the caller has open, or none. It looks and renames in one step, so no other thread can take the name in between |
| `vfs_same`, `vfs_is_inside`, `vfs_has_mount` | How paths relate: the same file, a directory in another one, a mount point at or below a directory |
| `vfs_changes`, `vfs_moves`, `file_changes` (`fs/file.h`) | Numbers that change with the tree, with where paths lead, and with one open file or directory: is a listing still right? |
| `file_is_at` (`fs/file.h`) | Does a path still lead to the file or directory that the caller has open? |
| `vfs_keep`, `vfs_keep_new`, `vfs_let_go` | For a while, only one thread can change a file or a directory with everything in it, or a new one from the start |
| `vfs_mount`, `vfs_unmount` | File systems |
| `vfs_sync` | Has the disks write out their own caches |
| `vfs_stop` | The same before the machine is switched off, and keeps every other thread from beginning another change |
| `vfs_error_text` | Words for an error code |

- **Errors.** A call returns 0 or a count, or a negative `VFS_ERR_` code. `vfs_error_text`
  turns the code into words that fit after the path, such as `no such file or directory`. A
  call that fails changes nothing. The one exception is a device that fails in the middle of a
  change: a part of it may be done then, but the tree stays usable and no other file is
  damaged.
- **Nothing waits.** When a call succeeds, the file system has handed the whole change to its
  device: contents, size and directory entry. Closing the QEMU window ends a session without
  warning, so nothing may still be in kernel memory. That is why the example does not check
  `vfs_close`: with a valid descriptor it cannot fail or lose data. A drive also has a cache of
  its own, which only a power cut can empty. `halt` and `reboot` call `vfs_stop`, which waits
  until no other thread is in the middle of a call, flushes that cache and keeps the lock for
  good. So the power never goes in the middle of a change.
- **A folder in pieces.** `vfs_readdir` fills an array of the caller's and returns how many
  entries it put there, or 0 at the end. The other threads wait during a call, so how long they
  wait, and how much memory a listing takes, depends on the array and not on the folder. The
  entries of one call were all there at the same moment. What changes between two calls can be
  in the listing or not ([below](#in-use-moved-removed)); `vfs_changes` tells whether something
  did.
- **Short reads.** Fewer bytes than asked for means the end of the file and nothing else. If a
  part cannot be read, `vfs_read` returns an error.
- **Short writes.** `vfs_write` can stop halfway, when memory or space runs out or the device
  fails. It returns how many bytes it wrote, the file holds just those, and the next
  `vfs_write` returns the error if it is still there. Only a result equal to the length is a
  complete write.
- **Saving safely.** To save over a file, write everything to a second name in the same
  directory, check that every `vfs_write` returned its full length, close it, and only then
  `vfs_rename` it over the old file, which that replaces in one step. If anything fails
  before the rename, the old file is untouched. On `/disk` this also holds in a power cut: the
  name has the whole old file or the whole new one. `text_save` of the
  [Text Editor](apps.md#text-editor) saves like this.
- **Following changes.** Nobody is told when a file changes. `vfs_changes` returns a number that
  is another one after every call that may have changed a name, a type, a size or the contents of
  a file in the tree, or what is mounted; it can also change without a difference to see. While a
  command writes somewhere, it changes all the time. So a window that shows a directory keeps the
  directory open and takes two more numbers before it lists it. `file_changes` changes only with
  that directory: with its entries, their sizes, and when it is removed. `vfs_moves` changes when
  another directory gets a new name, or something is mounted or unmounted, because then the same
  path can lead elsewhere; only in that case the window has to ask `file_is_at`. It lists again if
  one of them says so, as the [Files app](apps.md#files) does once a second. The three numbers are
  read without the lock, so a window never waits for a command only to learn that nothing has
  changed.
- **Sizes.** Sizes are 32-bit, as on FAT32: a file has at most 4 GiB minus one byte.
- **Threads.** Any thread may call the VFS. One [mutex](threads.md#locks) is held for the whole of
  each call, whichever file system it is for, so a call sees the others as a whole or not at all.
  Between two calls anything can change: a file that was there may be gone. Descriptors belong to
  the kernel and not to a thread, and two threads that read from one each get a part. An
  interrupt handler must never call the VFS.

## Paths

A path is absolute. `find_place` in `fs/vfs.c` follows it name by name from the root, up to its
last name, which the calls then look up, create or remove.

- `/` is the only separator, repeated slashes count as one, `.` stays and `..` goes up. `..` in
  the root is the root. From the root of a mounted file system, `..` goes to the directory
  above the mount point.
- `..` is followed, not cut out of the text: in `/a/../b`, `/a` must exist and be a directory.
- A slash at the end says that the path names a directory. `/notes.txt/` is
  `VFS_ERR_NOT_DIR` if `/notes.txt` is a file.
- `vfs_rmdir`, `vfs_rename` and `vfs_rename_onto` refuse a path whose last name is `.` or `..`.
- There is no current directory. The shell keeps its own and puts it in front of relative
  paths.
- Never compare two paths as text to find out whether they are the same file: `/a/../b` is `/b`,
  and on FAT32 so is `/B`. `vfs_same` looks both up and compares the vnodes, and a file system
  returns the same vnode for the same file. `vfs_is_inside` goes up from one directory, across
  mount points, and looks for the other.

**Names belong to the file system.** The VFS knows `/`, `.` and `..`, and that a name has at
most 255 bytes (`VFS_NAME_MAX`, which sizes `struct vfs_dirent`). It never compares two names
and never checks a character. `lookup` finds a name by the file system's own rules, and
`create` and `rename` refuse the names it does not allow. So FAT32 can ignore letter case and
forbid `?` while the RAM file system next to it does neither. The VFS recognizes a file by its
vnode: renaming `/readme` to `/README` on FAT32 finds the same vnode under both names, and
changes the spelling instead of replacing the file.

## Vnodes, open files and descriptors

```mermaid
flowchart LR
    fd0["descriptor 0"] --> open1["open file: position, flags"]
    fd1["descriptor 1, from vfs_dup"] --> open1
    fd2["descriptor 2"] --> open2["open file: position, flags"]
    open1 --> vnode["vnode: type, size, holds"]
    open2 --> vnode
    vnode --> data["the file system's data"]
```

- **Vnode.** A file or directory in use. The file system allocates it, and returns the same one
  from every lookup of the same file, so every user sees the same size and contents.
  `vfs_hold` and `vfs_put` count its users. When the last one is gone, the file system's
  `release` runs.
- **Open file.** What `vfs_open` makes: a held vnode, the flags and the position. Opening a
  file twice gives two, each with its own position. `vfs_dup` makes a second descriptor for
  the same one, so they share the position.
- **Descriptors are handles** (`kernel/handles.c`): numbers in a table with 64 places. The table
  in `fs/descriptors.c` belongs to the kernel, and all of its threads share it. With user mode
  (#21) each process gets a table of its own, so its numbers mean nothing to anybody else. The
  functions in `fs/file.h` are for that: `file_open_in` opens a file in a table, `file_get`
  finds it again, and `file_read` and the others do what the `vfs_` functions do.
- **What a handle leads to** begins with a `struct object`: its type, and a count of who holds it.
  An open file is one type, and the console and other processes will be more. Handles in two
  tables can lead to one object, which is how a new program gets its input and output from the
  one that starts it. The object goes when the last hold does.
- **Closing in the middle of a call.** Whoever uses an object holds it. So a thread can close a
  descriptor while another one reads from it, and the file stays until that is done. The table
  and the count change with interrupts off, for a few instructions. A lock would have to be held
  during the whole read, and later during a wait for a key.

**A current directory** also has an owner. It is a `struct path`, and `cwd_resolve` in `fs/cwd.c`
puts it in front of a path that does not begin with `/`. The shell has one
([`shell/path.c`](shell.md#files-and-directories)), and each process will. The VFS itself knows
only absolute paths.

## In use, moved, removed

| What happens | Result |
| --- | --- |
| A file is removed, or replaced by `vfs_rename`, while it is open | Its name goes at once. Its descriptors keep working, and its contents go when the last one is closed and no call uses it any more |
| A file or directory is renamed while it is open | Its descriptors follow it |
| An empty directory is removed while it is open | It goes. Its descriptors list no more entries, and no path leads into it, so nothing can be added |
| An entry is added, removed or renamed during a listing | That entry may be listed or not. If it goes and another gets its name, the name may be listed twice. Every other entry is listed once |
| Something that another thread keeps with `vfs_keep` is changed, removed or renamed, or a directory above it is renamed | `VFS_ERR_KEPT` |
| A directory is moved into itself or below | `VFS_ERR_INTO_ITSELF`. `vfs_rename` walks up from the new place and looks for the directory |
| Something is moved to another file system | `VFS_ERR_CROSS_FS`: the caller copies and removes |
| A directory, or anything onto a directory, is moved to a path that exists | `VFS_ERR_EXISTS`. Only a file replaces a file, and with `vfs_rename_onto` only the one that the caller has open |
| The root or a mount point is removed or renamed | `VFS_ERR_BUSY` |
| A directory above a mount point is renamed | The mounted file system moves along: the mount table points at the vnode, not at a path |
| A file system with open files, or with another one mounted in it, is unmounted | `VFS_ERR_BUSY`. A file whose descriptor was closed during a call of another thread is open until that call is over |

**A command that takes many calls** for one tree, such as `cp -r`, would go wrong if the tree
changed in between: it could miss a file, and `mv` to another file system, which copies and then
removes, could remove a file that came after the copy. `rm -r` could go on in another directory, if
that one got the path of the first. So `cp -r`, `mv` and `rm -r` begin with `vfs_keep`. Until
they call `vfs_let_go`, every other thread can still read there, but to change something is
`VFS_ERR_KEPT`, "a command is still using it". That also goes for a directory above, because
another one could get its path then. It does not go for a file that is open for writing already,
which is why the shell has `main` [make the call](threads.md#requests-to-main): between two
events nothing is being saved there.

The copy needs the same. A user who sees the original and the unfinished copy next to each other
may delete from the copy, and then `mv` would remove the only whole one. `vfs_keep_new` makes the
file or directory and keeps it in one step, so there is no moment in between. It stays kept when
`vfs_rename` gives it its final name, until `mv` has removed the source. One thread at a time can
keep two things, which is enough for one shell.

**When memory runs out,** nothing is left half done. `vfs_open` takes the descriptor and its
memory before it creates or empties a file. A file system makes every allocation before it
changes its tree, and removing and truncating need none, so a full one can always be emptied.

## Mounting

`vfs_mount(path, fs)` puts a file system on a directory, and what was in the directory is
hidden until `vfs_unmount`. The mount table has 8 entries. The first is the root, and each of
the others holds the vnode of the directory it covers. A lookup that ends on a covered
directory continues at the mounted file system's root, and `..` goes the other way. A
directory can have one file system on it. `vfs_unmount` frees the file system. It refuses while
anything in it is open, and that includes the folder that the Files app shows.

`kernel_main` mounts an empty RAM file system at `/`, right after the self-test. If there is no
memory for it, the kernel panics. After the initial files were unpacked, `storage_init` makes the
directory `/disk` and mounts the first FAT32 disk there ([Which disks](fat32.md#which-disks)).

## Adding a file system

A file system fills in `struct fs_ops` and returns a `struct filesystem` with its root vnode
from a create function, as `ramfs_create` does. `fs/filesystem.h` says what each function must
do. The VFS has checked the arguments before it calls one: `dir` is a directory of that file
system, a new name does not exist yet, reads end at the end of the file, and a directory never
moves into itself. What is left to the file system:

- comparing names, and refusing names in `create` and `rename`;
- returning the same vnode for the same file while anyone holds it. The RAM file system's
  vnodes are its files, but a disk driver needs a list of the ones in use;
- keeping `parent` right in the vnode of a directory, and that parent in memory, because `..`
  and the check for moving into itself follow it;
- keeping a removed file's contents until `release`. On a disk, the entry goes at once and the
  clusters at the last close. `release` returns nothing: if freeing them fails, only space is
  lost;
- handing every change to the device before the call returns, and never leaving any of it for
  `release`;
- finding the directory of an open file (`directory`), because a new size of the file is a change
  in the listing of that directory;
- failing without a trace, or, when the device fails halfway, with a usable tree and every
  other file intact.

Codes for what only a disk can run into: `VFS_ERR_IO`, `VFS_ERR_NO_SPACE`, `VFS_ERR_READ_ONLY`
and `VFS_ERR_DAMAGED`. A file system on a device with a cache also has `sync`.

## RAM file system

`fs/ramfs.c` keeps everything on the [kernel heap](memory.md#kernel-heap). Names are compared
byte by byte, and may have any character but `/` and control characters. Only memory limits
its size.

- **Tree.** Each file and directory is a `struct node` with its vnode inside. A directory's
  entries are a list in the order they were added, each with a number one higher than the last.
  A listing's position is the number of the last entry it returned, so it stays valid whatever
  is removed. The directory remembers which entry a listing returned last (`listed`), so the
  next step starts there and not at the front, and listing thousands of files takes one pass. A
  second listing of the same directory at the same time is right too, only slower. A lookup
  goes through the list.
- **Contents.** A file is a table of pointers to blocks of 4 KiB. An append writes into the
  last block or adds one, and never copies the ones before. The table doubles when it is full,
  which copies 4 bytes for each 4 KiB of the file, and shrinks to the last block when the file
  is cut or a write runs out of memory. The smallest file with contents takes about 4 KiB.
- **Gaps.** A block that was never written has no memory and reads as zeros. `vfs_truncate`
  can extend a file without using any, and clears what it cuts off inside a block, so old
  contents never come back when the file grows again.
- **Out of memory.** The size grows after each block, so a write that fails leaves a file that
  ends at the last byte written.

## Initial files

The files that ship with Qwerty OS are in the folder `initrd/` of the repository: what is in
that folder is in `/` after boot. `make` packs it into `build/initrd.tar`, and the boot loader
loads that next to the kernel as a Multiboot module, with QEMU's `-initrd` option or GRUB's
`module` command ([Building and running](../building.md#initial-files)).

`initrd_unpack` in `fs/initrd.c` runs once, right before the desktop starts. It takes the first
module that starts with a ustar header, unpacks it with `ustar_unpack` and gives the module's
memory back with `pmm_release_module` ([Physical memory](memory.md#physical-memory)). Without a
module it does nothing: `/` stays empty and nothing is printed. When all goes well it prints
nothing either.

`fs/ustar.c` reads the ustar format of POSIX tar: files, directories, and paths up to 255 bytes
with the prefix field. Directories that are missing from the archive are made. The owner, the
mode and the time are ignored, because the VFS has none of them. The older GNU format, which GNU
tar writes without `--format=ustar`, is refused.

A file gets its name only when it is complete. Until then it has a name longer than any that fits
in a header, so no entry can have the same one, and then `vfs_rename` puts it in its place. So
no part of a file is ever left, and an entry with the name of an earlier file replaces it, or
leaves it as it was if there is no memory for the new one.

**Nothing in an archive is trusted.** Whatever is wrong with it, the desktop starts, with what
could be unpacked in `/`. The boot messages in the Terminal say what went wrong:

| Problem | What happens |
| --- | --- |
| A name that starts with `/` or has `..` in it, or that the file system refuses | The entry is left out |
| A file where a directory is needed, or the other way round | The entry is left out |
| A link, a device or any other kind of entry | The entry is left out |
| A pax header, which `tar --format=pax` writes | The header is left out. The file after it is unpacked, but if its real name was in the header, it comes out with a shortened one |
| Not enough memory for a file | The file is left out. Smaller ones after it may still fit |
| A wrong checksum, a size past the end of the module, no end mark | Unpacking stops, because the next header cannot be found. The files before it stay |
| No module is a ustar archive | `/` stays empty |
| The archive ends above 256 MiB, where the kernel [cannot read it](memory.md#paging) | `/` stays empty, with a message, and the archive's memory is free |

The first five entries that are left out get a line each, and then come the totals: the files
that are now there, and the entries that were left out.

```text
Initial files: docs/../../up.txt: the name has .. in it
Initial files: the archive is damaged at byte 6656: wrong checksum
Initial files: 3 unpacked, 1 left out, the rest not read
```

**Memory.** Until the archive is unpacked, its files are in memory twice. A small file also takes
a whole block of 4 KiB in the RAM file system. The files must not take what the desktop needs:
`gui_heap_bytes`, the 3 MiB back buffer and 16 KiB more. The archive's own frames count towards
that, because they come back in the end. `initrd_unpack` keeps as many other frames free as are
missing while it unpacks (`pmm_keep_free`), and no thread gets one of those. The shell's thread
needs none: it has its stack already, and takes no memory before the first command. So wherever
the desktop starts without an archive, it starts with any archive too, apart from the first 16 KiB
of RAM above the least that it needs, a little more than 5 MiB. With less memory, and in text
mode, nothing is kept, and the files may have it all.

## Tests

- **Self-test.** `fs_self_test()` runs at boot, before the root is mounted, so there is no tree
  to leave traces in. It mounts file systems of its own, takes each call through its main
  cases and errors, makes the heap fail at each allocation on the way to a new file, and
  unmounts everything. The heap must then have the same size, blocks and bytes in use as
  before. A failure panics with what went wrong.
- **`fstest [n]`** (`fs/fs_stress.c`) mounts a RAM file system at `/fstest` and another at
  `/fstest/m`, and takes them away at the end, after a failure too. It needs about 5 MiB of
  free memory and runs:

  | Part | What it checks |
  | --- | --- |
  | Many files | 1,000 files in one directory: each has its own contents, and each is listed once while the files are removed during the listing |
  | Nested directories | 100 inside each other, reached from the top, left again with `..`, renamed at the top, and not moved into themselves |
  | Kept files | Every way to change what another thread keeps with `vfs_keep`, which must fail, and what is next to it, which must work |
  | Appends | 4,000 small ones, read back through another descriptor |
  | Two owners | Each with a handle table and a current directory. The same number leads to another file in each, a shared file stays open for one when the other closes it, and a failed or refused open leaves no handle and no file |
  | Limits | The longest name, the largest file, the memory a cut file keeps, a full descriptor table, a full mount table, paths that name no entry, and a text for each error |
  | No memory | `heap_fail_after(n)` makes the heap fail at the first allocation of a call, then at the second, and so on. After each failure the tree and the heap must be as before; a write must have written just what it counted |
  | Random calls | `n` calls, 20,000 by default, on paths with detours through `.`, `..` and `//` |

  The random calls are checked against a model that has no tree: a flat list of full paths,
  each with a plain copy of the contents. The model says what each call must return, errors
  included, for reads, writes, seeks and truncates through up to 12 descriptors, some of them
  on removed files, and for names and mount points. Every 64 calls, every listing and every
  byte is compared. Up to four directories stay open, too, as the one in a Files window does: after
  each call the numbers for them must tell every change in their listings and every path that leads
  elsewhere, and nothing else. The run is the same every time, and takes about a second under QEMU
  without KVM. At the end the heap must be as it was.
- **`fstest /disk [n]`** runs those parts that suit a disk in the directory `/disk/fstest`: 250
  files in one directory, the nested directories, the kept files, 1,000 appends and `n` random
  calls, 5,000 by default, where the model ignores letter case as FAT32 does ([FAT32
  disks](fat32.md#tests)).
- **`fstest oom`** appends to two files in turn until memory runs out. Together they must hold
  at least nine tenths of what the heap could still map, which files that move to grow could
  not. That is the free memory or, with much RAM, the free addresses above the heap. With the
  last small blocks taken too, new files, directories and names must fail and leave nothing
  behind, while the two files can still be read, overwritten, cut and removed. It is meant for
  a small `-m`: the smoke test runs it with `-m 16M`.
- **`fstest files`** (`fs/fs_files.c`) lists what is in `/`: the path of each directory, and for
  each file the line that `cksum <path>` prints on Linux, with a CRC of the contents and the
  size. The smoke test compares that with the folder `initrd/`, and boots with damaged archives
  and with too little memory ([Test harness](tests.md#smoke-test)).
- **`fstest shell`** (`shell/files_test.c`) runs the shell's commands and checks what they leave
  behind. It works in a RAM file system at `/fstest` and in one at `/fstest/m` that behaves like
  a disk: it ignores letter case, and can run full, write less than it was asked to, or fail to
  read, remove or look up a name. So `cp` and `mv` are stopped at many points, also by letting
  the heap fail at each allocation in turn. Every time, the source and the old target must be
  intact, byte by byte. It also copies, moves and removes 300 directories inside each other,
  which would overflow the 16 KiB stack if the commands were recursive. And it runs `cp -r` and
  `mv` 20 times while another thread adds files to the source and moves a directory out of it
  and back, with a turn after every step: both must work, and no file may be lost. While `rm -r`
  runs, another thread tries to put another directory in the place of the one that goes. That
  must be refused, and the other directory must stay whole. While `cp` and `mv` make a copy of a
  file or a directory, in memory and on the "disk", another thread tries to add something to it, to
  delete from it, to rename the directory that it is in, and to delete from the finished copy while
  the source is still there. Every attempt must be refused, from the moment the copy is made. And
  while `cp` and `mv` run, another thread gives a file of its own the target's name, one turn later
  each time, until the command is quicker: that file must never be lost, on the "disk" not even if
  the name has other capitals, and also not if the thread first removes a file or a folder that had
  the name at the start. `cp` must stop if it cannot look at the target, whichever look fails, and
  must have closed a file that it replaced before it makes the next copy.
