# Threads and locks

Part of the [architecture guide](../architecture.md). File paths are relative to `src/`
unless they say otherwise.

The kernel runs several threads on its one CPU. They share the kernel's memory, and each has a
stack of its own. The code from `kernel_main` on, with the desktop, is the thread `main`. The
thread `shell` runs the commands, so the desktop goes on while one takes long. `idle` runs when
the others wait. Each [program](processes.md) has a thread, and tests start more.

| File | What it does |
| --- | --- |
| `kernel/thread.c` | Threads, the scheduler, sleeping, waiting and waking |
| `kernel/mutex.c` | Locks |
| `kernel/request.c` | What other threads have `main` do for them |
| `kernel/kstack.c` | The threads' stacks, with their guard pages |
| `arch/x86/switch.asm`, `context.h` | The switch from one stack to another |
| `kernel/thread_stress.c`, `space_stress.c` | The test behind `threadtest` |
| `drivers/input.c` | Waiting for the keyboard and the mouse |
| `shell/input.c` | The keys on their way from `main` to the shell |

`threads` in the shell lists them, with the most stack that each ever used:

```text
> threads
  main            waiting  1236 of 16384 bytes of stack used
  idle            ready    156 of 16384 bytes of stack used
  shell           running  532 of 16384 bytes of stack used
```

## Threads

| State | The thread |
| --- | --- |
| ready | Could run, and waits for its turn in the ready queue. `idle` is ready without being in the queue |
| running | Has the CPU |
| waiting | Waits in a wait queue, or until a tick, or for whichever comes first |
| ended | Is over. `thread_join` gives its memory back |

- **Start and end.** `thread_create(name, entry, arg)` starts a thread that runs `entry(arg)`.
  It ends when that returns, or with `thread_exit`. One other thread, usually the one that
  started it, must call `thread_join` once. That waits for the end and gives back the stack and
  the `struct thread`: a thread cannot free the stack that it runs on.
- **Stacks.** A stack has 16 KiB, like the boot stack, which is `main`'s. The others are in
  4 MiB of address space of their own, from `0xFF800000`. Each takes 32 KiB there, of which the
  lower half is never mapped, so there can be 128. A stack that grows too far hits that guard,
  and the [task for double faults](boot.md#double-faults-and-the-task-state-segments) stops the
  kernel with a panic that names the thread. `crash stack` shows it. New stacks are all zeros,
  which is how `threads` can tell how much of one was used. The deepest command measured,
  `cp -r` to a FAT32 disk, takes less than 5 KiB. A panic needs none of it: it has a [stack of
  its own](boot.md#the-panic-stack).
- **`thread_init`** runs after the heap's self-test, before interrupts are on. It only makes
  `idle`: the code that is running already is `main`.

## Scheduler

Threads take turns, in the order in which they became ready. A turn ends when the thread waits,
ends or calls `thread_yield`, or at the next tick of the timer, at most 10 ms later. There are no
priorities. `idle` runs when no other thread is ready, and halts the CPU until the next interrupt.

- **Switching.** `run_next` takes the first thread of the ready queue and calls `context_switch`,
  which pushes the four registers that a C function must preserve, stores the stack pointer in the
  old thread, loads the new thread's, pops its registers and returns: into the `run_next` that the
  new thread called when it gave up the CPU. A new thread's stack is prepared so that it returns
  into its first function. If the new thread uses another [address space](memory.md#address-spaces),
  `run_next` loads its page directory before the switch: both stacks are in the kernel's part, which
  all of them have. It also puts the end of the new thread's stack into the task state segment, for
  the next interrupt in [ring 3](processes.md#ring-3). Segment registers are the same for all
  threads, and nobody uses the FPU.
- **Interrupts are off** during a switch, and whenever the scheduler's own data is touched, which
  on one CPU keeps everybody else out. The new thread turns them on again, or not, as it had them:
  `EFLAGS` belongs to the code that saved it. `run_next` panics if they are on.
- **From an interrupt.** Handlers do not switch. `thread_tick` and the functions that wake a
  thread only note that a switch is due, and `isr_handler` makes it at the very end, after the PIC
  has its EOI. The interrupted thread's registers are in the frame on its own stack, and it
  returns from the interrupt when its next turn comes. Exceptions in the kernel never switch: they
  panic.
- **Waking up.** A thread that is woken goes to the end of the ready queue, so nothing can keep
  another thread from its turn for ever. If an interrupt handler woke it, the interrupted thread's
  turn ends at once. So with one busy thread, the desktop reacts to a key without waiting for the
  tick; with `n` busy ones, after at most `n` ticks.

## Waiting

`thread_sleep(ticks)` waits for time. For anything else there are wait queues:

```c
uint32_t flags = irq_save();                    /* the thread that waits */
while (!there)
    thread_wait(&queue);
irq_restore(flags);

there = 1;                                      /* another thread, or an interrupt handler */
thread_wake_all(&queue);
```

Interrupts have to be off from the look at `there` until the thread is in the queue. Otherwise the
wake-up could come in between, find nobody in the queue, and be lost. `thread_wait` panics if they
are on. `thread_wait_ticks` gives up after a number of ticks. The loop is needed because another
thread may have been faster.

Nobody ends a thread from outside, because it could hold a lock. `thread_ask_stop(t)` asks it: it
sets a flag, and `thread_stopped()` tells `t` about it. A [program](processes.md#stopping-a-program)
ends then, and code in the kernel has to look between two steps, when it holds nothing. If `t` waits
in `thread_wait_or_stop`, that returns `WAIT_STOPPED` at once. That is the wait for what may never
come, such as time or the end of a program. The other waits go on: locks and disks take only a
moment, and what comes after them relies on them.

The keyboard's and the mouse's interrupt handlers wake one queue, in `drivers/input.c`. The event
loop of the desktop waits in it with `input_wait` when both have nothing, for one tick at most,
because the serial port has no interrupt and must be polled.

## Requests to `main`

The windows, the theme, the settings and much more belong to `main` and have no locks, because
nearly everything about the desktop happens there. A thread that needs something from them calls
`request_run(fn, arg)` (`kernel/request.h`): `main` then calls `fn(arg)` between two events, and
the thread waits until that has returned. In `main` itself it is a plain call.

- **When.** A request wakes `main` from `input_wait`, and the event loop does the first one that is
  there, after the keys and the mouse. If more are left, it comes back for the next without waiting
  for input. So threads that never stop asking cannot keep it from its events. In text mode the
  loop in `kernel_main` does the same. `fn` runs to its end while the desktop waits, so it must be
  short.
- **No deadlock.** `main` never waits for a thread that can ask it for something. The other way
  round, a thread must not hold a mutex when it asks, because `main` could need it before it
  gets there: `request_run` panics then, and names the thread and the lock.
- **Mistakes show.** Every change of the desktop ends in `wm_invalidate`, which panics in any other
  thread and names it.
- **Who asks.** The shell runs the commands that change the desktop this way, and `halt` and
  `reboot`: those with `MAIN` in its [table](shell.md#shell). `cp -r`, `mv` and `rm -r` ask for the
  start of [`vfs_keep`](filesystem.md#in-use-moved-removed), so that it does not come in the
  middle of a save.

## Locks

A `struct mutex` (`kernel/mutex.h`) is held by one thread at a time, and the others wait for it in
the order they came. Its owner can be interrupted, lose its turn and wait. `MUTEX_HOLD(&m)` holds
one until the block that it stands in is left, so a `return` cannot forget it.

- **Handed on.** `mutex_unlock` gives the mutex to the thread that waits longest, not to whoever
  comes first. A thread that locks it over and over cannot keep the others out.
- **Order.** Two threads that each hold what the other one wants would wait for ever. So a thread
  that holds a mutex may only lock those that come later in `enum mutex_order`. `mutex_lock` checks
  it every time, in every build, not only when somebody has to wait: a mistake panics the first
  time the code runs.
- **What panics.** Locking in the wrong order, or a mutex that the thread already has; both
  locks and the thread are named. So do locking in an interrupt handler, waiting for a mutex
  with interrupts off, unlocking one that is not the last one locked, and ending or calling
  `thread_join` with one held. A thread that joins itself panics too, because it would wait for
  ever.
- **In a panic** `mutex_lock` and `mutex_unlock` do nothing. Interrupts are off for good then
  and only the panic runs, so it prints and paints whatever is locked, and by whom. What it
  finds can be half changed; a fault because of that is a [nested
  panic](boot.md#interrupt-path). `crash lock` shows a panic in the middle of a `kprintf`.

In the order in which they may be locked:

| Mutex | Where | What it protects |
| --- | --- | --- |
| `thread test` | `kernel/thread_stress.c` | Only what `threadtest` counts |
| `file systems` | `fs/vfs.c` | The tree, the mounts, the open files, and all file systems below them. Every public function holds it from start to end, apart from `vfs_close` and `vfs_dup`: descriptors change with interrupts off, and closing takes the lock only for the end of a file |
| `disks` | `drivers/block.c` | The IDE channels and their drives, for one transfer or flush |
| `kernel heap` | `kernel/heap.c` | All of the heap |
| `page tables` | `kernel/vmm.c` | The page directory and the page tables |
| `page frames` | `kernel/pmm.c` | The bitmaps and counts of the page frame allocator |
| `console output` | `kernel/console.c` | The serial port's output, and that a `kprintf` is not mixed with another |
| `console grid` | `kernel/console.c` | The console's lines, cursor, color and view |

The two for the console are apart because the serial port is slow. A `kprintf` holds
`console output` until the last character is sent, and `console grid` only while it puts one
character into the grid. The desktop paints the Terminal with `console grid` alone, so it never
waits for the serial port.

How long the desktop waits for a lock that a command in another thread holds, measured in QEMU
without KVM, with disks of 256 and 512 MiB:

| Lock | Longest wait | While |
| --- | --- | --- |
| `console grid` | 0.2 ms | `cat` prints 6,000 lines, also when nobody reads the serial port |
| `file systems` | 0.7 ms | `fstest`, `fstest shell` and `threadtest`, on the RAM file system |
| `file systems` | 25 ms | `cp` of 24 MB to or on the disk |
| `file systems` | 27 ms | `fstest /disk` |

A thread that got a lock from another one also waits for its turn, up to a tick per busy thread.

All file systems share one lock, so a RAM folder waits for the disk too. What counts for the
desktop is how often it asks: next to a `cp` on the disk each call waits for about 4 ms. So
whoever needs many things at once has to ask for them at once. Files reads [128
entries](apps.md#files) at a time, and shows a folder with 100 files within 25 ms and one with
1,000 within 60 ms. With an entry at a time, 100 files took 420 ms. Saving a text takes 25 ms
then, and saving the settings 55 ms.

## Who may use what

What has no lock belongs to one thread, or needs none:

| What | Who |
| --- | --- |
| Heap, page frames, page tables, file systems, disks, console output | Any thread, through the locks above. No interrupt handler |
| A `struct process` (`kernel/process.c`) | Its own thread. The state, the threads that wait for it, the count of processes and the list for `process_reap`: any thread, with interrupts off. How it ended: whoever holds it, once it has |
| Windows, widgets, drawing, theme, wallpaper, clock format, resolution, settings file, the apps, change listeners | `main` only. Others [ask it](#requests-to-main) |
| A program's [address space](memory.md#address-spaces), and the copies from and to it | Only the thread that uses it |
| The shell: its line, its current directory, its commands | `shell` only |
| The keys that wait for the shell, and which command runs (`shell/input.c`) | `main` puts keys in, `shell` takes them out: interrupts are off |
| Reading the keyboard, the mouse and the serial port, and the mouse speed | `main` only. The interrupt handlers fill the queues |
| Scrolling the console, and `console_take_dirty` | `main` only, but under `console grid`, because others print |
| PCI and the display adapter's registers | `main` only |
| The real-time clock | Any thread: interrupts are off between the write of the register number and the read |
| The ticks | Any thread and any handler reads them. Only the timer's handler writes them, a whole 32-bit word at once |
| What the boot loader reported | Any thread: nothing changes it after the boot |
| The scheduler's data, wait queues | Any thread and any handler: interrupts are off |
| Handle tables, and how often an object is held (`kernel/handles.c`) | Any thread: interrupts are off. No handler, because the end of an object can wait |
| `heap_fail_after` | One thread at a time, and only that one's allocations fail |
| `tree_list` and `tree_count` | `main` only: their buffer is there once |

A few calls look at shared things without a lock, on purpose: `vm` prints the page tables while
others may change them, and `threads` asks for one thread after the other. Both can print a line
that is out of date by then, and nothing worse.

## Tests

- **`threadtest [rounds]`** starts four threads at a time. They count under a mutex with a
  `thread_yield` in the middle, pass numbers through a small buffer, sleep, wait with a limit,
  compute without ever waiting while they compare every register, and write, read, rename and
  remove files with blocks from the heap. Then 100 threads start and end. The turns of a thread
  among busy ones must come in time. All of them ask `main` to count for them. Four more have an
  address space each, with different contents at the same addresses. They copy 64 KiB in and out
  while ticks come, and name addresses that are no program's. Two more parts run with
  `mutex_yield_always`, which ends a thread's turn at every unlock: large blocks, for which the
  heap maps and unmaps pages, and a line from each thread. Both take many locks one after the
  other, so the other threads are in the middle of them every time, and a missing lock around
  them shows at once. At the end the threads must have given back all that they took from the
  heap. If no other thread used it meanwhile, its size and the number of free page frames must be
  what they were, too. It prints `threadtest: passed`, or what failed. A lost wake-up shows as a
  test that does not end. Whether the lines are whole is for the smoke test to see. The threads
  of a part begin together, once all of them exist. If there is no memory for one of them, the
  others end without doing anything, and the test is over; it also tries that out.
- **The [host test](tests.md#threads)** runs `thread.c` and `mutex.c` with interrupts at random
  places, and makes every mistake that must panic. The handles, the descriptors, the page frames,
  the page tables, the disks, the clock, the console and the keys for the shell are in it too: a
  missing lock there is open for a few instructions only, which a tick in QEMU hardly ever hits.
- **The [GUI scenarios](tests.md#gui-tests)** `busy-desktop` and `busy-terminal` use the desktop
  while a command runs, and `busy-programs` beside programs that compute.
