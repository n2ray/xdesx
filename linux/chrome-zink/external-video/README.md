# Qualcomm video texture experiment

This is an opt-in build for the private Linux Chrome launcher on arm64. Run
`sh linux/chrome-zink/external-video/build.sh /path/to/empty/output` inside
the Chrome wrapper's Ubuntu build environment with Vulkan headers, glslc,
patch and Python 3 available. Start an isolated browser profile with the
built libxdesk-dri3.so replacing the launcher's existing DRI3 preload,
the output gl directory first in LD_LIBRARY_PATH, and LIBVA_DRIVERS_PATH
pointing to the output va directory. XDESX_VIDEO_STATS=1 reports whether
real video frames entered the compute path.

The VA decoder writes linear NV12 to a host-visible, coherent buffer
allocated by Vulkan. The conversion reads that buffer on the Qualcomm GPU
and writes the same external image that Zink imports for Chrome. The shader
handles full-frame, 8-bit, limited-range BT.709 at the original size. Other
VPP operations use the existing VA processor. The source is synchronized
against the decoder's actual VA surface ID before dispatch. The compute
queue releases the written image and signals completion before GL reads it.

Allocation identity, dimensions and stride must agree before the GL wrapper
can import an opaque FD. Each VA alias and GL texture keeps its allocation
alive. Binding a texture retains the allocation. A draw, blit or copy that
reads it takes a read lease at submission. The next write waits for all
active readers and their completion fences. The wrapper looks up the loaded
Mesa GLX vendor library by its ELF soname, so the launcher's choice of
library directory is respected. The private Mesa entry point exports a
native sync file from the current GLX context. With XDESX_VIDEO_STATS=1,
sampled-command messages report native fence use and the cumulative export
fallbacks for that GL entry point. Older Mesa builds use a synchronous finish. A timed-out consumer or producer
does not gain access to the image.

For performance comparisons, record the codec, coded size, hardware decoder,
GPU renderer, wall time, elapsed media time and frame counter deltas. Video
without audio can slow its media clock under load, so a lower dropped-frame
percentage alone does not establish realtime playback.
