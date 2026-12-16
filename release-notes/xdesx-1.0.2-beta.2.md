# xdesx 1.0.2-beta.2

This test build updates Burrow, the runtime for the built-in Ubuntu desktop. Save your work before installing xdesx.apk over beta.1. The update restarts the session. Existing Ubuntu files and the receiver protocol keep their current formats.

- Reduce repeated path lookups for missing files and for symlinks at the end of a path. Recheck a replaced file or directory link even when the filesystem reuses its timestamp and inode.
- Avoid building a hard-link chain when the destination already exists. Keep the existing on-disk links readable.
- Read common ELF headers together, reuse space for small program launches and close descriptors when script startup fails.
- Stop scanning shared memory once a request cannot fit. The limit stays the same.

Please test Ubuntu startup, terminal commands, Python apps, package upgrades, Git checkouts, linked directories, camera enumeration and video playback. The beta.1 audio and idle changes remain included. This build keeps Burrow's existing isolation model.
