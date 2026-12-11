/* What a running process's decoded frames hold, read where they are: /proc/<pid>/fd, the dma-bufs of a plausible frame
 * size, mapped read-only, and the bytes it finds.
 *
 * The question it answers is the one a green or black video element leaves open: did the decoder write the planes at
 * all, or did the import read zeros?  A client that decodes in one process and composites in another (Firefox: RDD
 * process decodes, the parent composites) has the frames in the decoder's process, so that is where they are read.
 *
 *   gcc -O2 -o ~/cbt/frame-fds frame-fds.c
 *   ~/cbt/frame-fds <pid> [min_mb] [max_mb]
 *
 * It maps with PROT_READ and MAP_SHARED, closes every descriptor it opened, and changes nothing: a read-only look at
 * another process's buffers, which needs no ptrace and no root when the process is the same user's.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

int main(int argc, char **argv)
{
   if (argc < 2) {
      fprintf(stderr, "usage: %s PID [min_mb] [max_mb]\n", argv[0]);
      return 2;
   }
   const int pid = atoi(argv[1]);
   const long long min_size = (argc > 2 ? atoll(argv[2]) : 0) * 1024LL * 1024LL;
   const long long max_size = (argc > 3 ? atoll(argv[3]) : 40) * 1024LL * 1024LL;

   char dir[64];
   snprintf(dir, sizeof(dir), "/proc/%d/fd", pid);
   DIR *d = opendir(dir);
   if (!d) {
      fprintf(stderr, "%s: %s\n", dir, strerror(errno));
      return 1;
   }

   int seen = 0;
   struct dirent *e;
   while ((e = readdir(d))) {
      char path[384], target[256] = "";
      struct stat st;
      snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
      ssize_t n = readlink(path, target, sizeof(target) - 1);
      if (n <= 0 || e->d_name[0] == '.')
         continue;
      target[n] = 0;
      if (lstat(path, &st) != 0 || st.st_size < min_size || st.st_size > max_size)
         continue;
      if (!strstr(target, "dmabuf")) {
         printf("fd %-4s %-48s size=%-10lld (not a dma-buf)\n", e->d_name, target, (long long)st.st_size);
         continue;
      }
      seen++;

      /* An anon inode can be reopened through /proc on this kernel; if it cannot, that is the answer and not a guess. */
      int fd = open(path, O_RDONLY | O_CLOEXEC);
      struct stat st2;
      if (fd < 0) {
         printf("fd %-4s dmabuf size=%lld: open failed: %s\n", e->d_name, (long long)st.st_size, strerror(errno));
         continue;
      }
      if (fstat(fd, &st2) != 0 || st2.st_size <= 0) {
         printf("fd %-4s dmabuf: fstat after open says %lld\n", e->d_name, (long long)st2.st_size);
         close(fd);
         continue;
      }
      size_t len = (size_t)st2.st_size;
      unsigned char *map = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
      if (map == MAP_FAILED) {
         printf("fd %-4s dmabuf size=%zu: mmap failed: %s\n", e->d_name, len, strerror(errno));
         close(fd);
         continue;
      }

      size_t nonzero = 0;
      unsigned hist[16] = {0};
      for (size_t i = 0; i < len; i++) {
         unsigned char v = map[i];
         nonzero += v != 0;
         hist[v >> 4]++;
      }
      size_t mid = (len / 2) & ~(size_t)4095, mid_nonzero = 0;
      for (size_t i = mid; i < mid + 4096 && i < len; i++)
         mid_nonzero += map[i] != 0;

      printf("fd %-4s dmabuf size=%zu nonzero=%zu (%.2f%%) first=%02x %02x %02x %02x page at %zu: %zu/4096 nonzero\n",
             e->d_name, len, nonzero, 100.0 * (double)nonzero / (double)len, map[0], map[1], map[2], map[3], mid,
             mid_nonzero);
      printf("        histogram of the high nibble:");
      for (int i = 0; i < 16; i++)
         printf(" %u", hist[i]);
      printf("\n");
      munmap(map, len);
      close(fd);
   }
   closedir(d);
   if (!seen)
      printf("no dma-buf fds in the size range\n");
   return 0;
}
