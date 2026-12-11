libandroid-shmem
================
System V shared memory (shmget, shmat, shmdt and shmctl) emulation on Android using ashmem for use in [Termux](https://termux.com/).

The shared memory segments it creates will be automatically destroyed when the creating process destroys them or dies, which differs from the System V shared memory behaviour.

Based on previous work in https://github.com/pelya/android-shmem.

Hacking
=======
The project can be developed on Android devices using Termux. Clone the repo and run `make` in the `tests/` folder after editing the library or test cases.

xdesx: the shmat() of a sandbox's client
========================================
bionic has no shmat(), so this file is the X server's.  A client that hands the server a SysV segment id
(XShmAttach, xcb_shm_attach -- every Chromium pool; WeChat's login QR arrives no other way) gets its pixels
shared only if the server can attach that id.  Two sources are answered: this library's own ids, and a
sandbox's store.

Burrow (xdesx's container) emulates SysV IPC with files named by the id in `<rootfs>/tmp/.burrow-ipc`, an id
marked removed being `r<id>` (Burrow's src/sysv.c).  The X server runs outside the sandbox as the same uid, so
it opens and maps that file; `XDESK_BURROW_IPC` names the directory, and a deployment that sets nothing gets no
second source.

The kernel is never asked: an app's seccomp policy kills the process that makes a SysV call (SIGSYS, not
ENOSYS), so an id that is neither ours nor the sandbox's is refused - EINVAL from shmat(), BadAccess to the
client - instead of being handed to the kernel.  (There used to be a `-force-sysvshm` switch for that; nothing
ever passed it, and it is exactly what turned a strange id into a dead desktop.)
