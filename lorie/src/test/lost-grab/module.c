/* lost-grab.h in a real X server: a module for Xorg with the dummy driver, in the place of xwindows.c. */
#include <xorg-server.h>
#include <string.h>
#include <X11/X.h>
#include <X11/Xproto.h>
#include <misc.h>
#include <os.h>
#include <dix.h>
#include <dixstruct.h>
#include <extnsionst.h>
#include <client.h>
#include <windowstr.h>
#include <propertyst.h>
#include <inputstr.h>
#include <xf86Module.h>

#define LOST_GRAB_WAIT 400
#include "../../main/cpp/lorie/lost-grab.h"

/* Xorg does not export PropertyStateCallback, which xwindows.c uses: look after each ChangeProperty instead. */
static int (*changeProperty)(ClientPtr);
static int propertyChanged(ClientPtr client) {
    xChangePropertyReq *req = client->requestBuffer;
    Atom list = MakeAtom("_NET_CLIENT_LIST", 16, TRUE);
    Window window = req->window;
    Atom name = req->property;
    WindowPtr w;
    PropertyPtr p;
    int rc = changeProperty(client);
    if (rc == Success && name == list && dixLookupWindow(&w, window, serverClient, DixGetAttrAccess) == Success &&
        !w->parent && dixLookupProperty(&p, w, list, serverClient, DixReadAccess) == Success)
        lostGrabCheck(p);
    return rc;
}

static void *setup(void *module, void *opts, int *errmaj, int *errmin) {
    changeProperty = ProcVector[X_ChangeProperty];
    ProcVector[X_ChangeProperty] = propertyChanged;
    return (void *) 1;
}

static XF86ModuleVersionInfo version = {"lostgrab", "xdesx", MODINFOSTRING1, MODINFOSTRING2, XORG_VERSION_CURRENT,
    1, 0, 0, ABI_CLASS_EXTENSION, ABI_EXTENSION_VERSION, MOD_CLASS_EXTENSION, {0, 0, 0, 0}};
_X_EXPORT XF86ModuleData lostgrabModuleData = {&version, setup, NULL};
