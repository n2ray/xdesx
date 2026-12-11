/* The xfwm4 title rule from tools/xdesx/xfwm/local-hostname.patch, compiled on its own: same function body, a stub
 * DisplayInfo.  Checks the three answers the session depends on: the guest's name is local (no "(on ...)"), another
 * machine is not, and an empty WM_CLIENT_MACHINE is (xfwm4's own default).
 *   gcc -O2 -o hostname-rule hostname-rule.c $(pkg-config --cflags --libs glib-2.0)
 */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { gchar *hostname; } DisplayInfo;

static gboolean
clientHostnameIsLocal (DisplayInfo *display_info, const gchar *hostname)
{
    gchar **names;
    gboolean local;

    if (!hostname || !*hostname)
    {
        return TRUE;
    }
    if (display_info->hostname && !g_ascii_strcasecmp (display_info->hostname, hostname))
    {
        return TRUE;
    }

    local = FALSE;
    names = g_strsplit_set (g_getenv ("XDESX_LOCAL_HOSTS") ? g_getenv ("XDESX_LOCAL_HOSTS") : "", ":,", -1);
    for (gchar **name = names; *name && !local; name++)
    {
        local = (**name != '\0' && !g_ascii_strcasecmp (*name, hostname));
    }
    g_strfreev (names);

    return local;
}

static int failures;
static void expect(DisplayInfo *d, const char *host, gboolean want, const char *why)
{
    gboolean got = clientHostnameIsLocal (d, host);
    printf("%s host=%-12s local=%d want=%d (%s)\n", got == want ? "ok  " : "FAIL",
           host ? host : "(null)", got, want, why);
    if (got != want) failures++;
}

int main(void)
{
    DisplayInfo d = { .hostname = "AKC0218A16000718" };   /* the Android side's own name */

    unsetenv("XDESX_LOCAL_HOSTS");
    expect(&d, "xdesk", FALSE, "before the session names the guest: suffixed as before");
    expect(&d, "AKC0218A16000718", TRUE, "the WM's own name");
    expect(&d, "", TRUE, "no WM_CLIENT_MACHINE");

    setenv("XDESX_LOCAL_HOSTS", "xdesk", 1);
    expect(&d, "xdesk", TRUE, "the guest's nodename, as the app exports it");
    expect(&d, "XDESK", TRUE, "case-insensitive, as upstream compares");
    expect(&d, "elsewhere", FALSE, "another machine is still remote");
    expect(&d, "", TRUE, "no WM_CLIENT_MACHINE");

    setenv("XDESX_LOCAL_HOSTS", "xdesk,box:laptop", 1);
    expect(&d, "laptop", TRUE, "a list, ':' or ',' separated");
    expect(&d, "box", TRUE, "a list, second name");
    expect(&d, "xdesk-b", FALSE, "no prefix matching");

    printf("%s\n", failures ? "FAILED" : "ALL OK");
    return failures ? 1 : 0;
}
