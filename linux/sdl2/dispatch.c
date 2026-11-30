#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stddef.h>

/* SDL passes its writable jump table from the calling library. Some SDL2
 * builds insert two keyboard-height slots before SDL_Init. Passing those
 * clients a standard table would shift every subsequent input function. */
typedef int32_t (*fill_table)(uint32_t, void *, uint32_t);

int32_t SDL_DYNAPI_entry(uint32_t version, void *table, uint32_t size)
{
    Dl_info owner;
    if (!dladdr(table, &owner) || !owner.dli_fname)
        return -1;
    void *client = dlopen(owner.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
    if (!client)
        return -1;
    fill_table original = (fill_table)dlsym(client, "SDL_DYNAPI_entry");
    Dl_info entry_owner, api_owner;
    void *sdl2_api = dlsym(client, "SDL_GetRevisionNumber");
    if (!original || !dladdr((void *)original, &entry_owner) ||
        entry_owner.dli_fbase != owner.dli_fbase) {
        dlclose(client);
        return -1;
    }
    /* SDL3 also reads SDL_DYNAMIC_API. Preserve its own ABI. */
    if (version != 1 || !sdl2_api || !dladdr(sdl2_api, &api_owner) ||
        api_owner.dli_fbase != owner.dli_fbase) {
        int32_t result = original(version, table, size);
        dlclose(client);
        return result;
    }
    void *height = dlsym(client, "SDL_GetScreenKeyboardHeight");
    void *moved = dlsym(client, "SDL_GetMovedHeightByScreenKeyboard");
    Dl_info height_owner, moved_owner;
    int extended = height && moved && dladdr(height, &height_owner) &&
                   dladdr(moved, &moved_owner) &&
                   height_owner.dli_fbase == owner.dli_fbase &&
                   moved_owner.dli_fbase == owner.dli_fbase;
    const char *path = extended ? "$ORIGIN/xdesx-sdl2-extended.so" :
                                  "$ORIGIN/xdesx-sdl2-standard.so";
    void *runtime = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    fill_table fill = runtime ? (fill_table)dlsym(runtime, "SDL_DYNAPI_entry") : NULL;
    int32_t result = fill ? fill(version, table, size) : -1;
    if (result < 0) {
        if (runtime) dlclose(runtime);
        result = original(version, table, size);
    }
    dlclose(client);
    /* A successful table retains function pointers into runtime. */
    return result;
}
