# xdesx 1.0.3-beta.3

Save your Ubuntu work before updating. Installing over beta.2 restarts the desktop and keeps your Ubuntu installation.

- Fix an intermittent silent desktop on cold start. The session prepares the PulseAudio socket directory before starting the server, waits for a successful connection and retries once if the server exits early.
- Reduce the cost of checking newly opened files. Burrow reuses the file information collected during open and remembers more entries for large directories.
- Reduce the setup work for short-lived programs while preserving Ubuntu 26.04 command names and hard-link counts.

Please check audio after a cold start, your preferred input device, browser video playback and file operations. This build keeps the existing graphics drivers, video decoder integration and browser sandbox settings.
