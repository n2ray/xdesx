/*
 * XFree86-VidModeExtension DDX backend for lorie.
 *
 * Exposes a single read-only mode matching the current root size and output
 * refresh rate (sourced from RandR) so clients such as Mesa's __glxGetMscRate
 * (glXGetMscRateOML) can read the display refresh rate via XF86VidModeGetModeLine.
 */

#ifdef HAVE_DIX_CONFIG_H
#include <dix-config.h>
#endif

#include <stdlib.h>
#include <libxcvt/libxcvt.h>
#include <X11/X.h>
#include "misc.h"
#include "scrnintstr.h"
#include "randrstr.h"
#include "vidmodestr.h"

#include "lorie.h"

#ifdef XF86VIDMODE

static DisplayModeRec lorieCurrentMode;
static Bool lorieCurrentModeValid;

static vidMonitorValue
lorieVidModeGetMonitorValue(ScreenPtr pScreen, int valtyp, int indx)
{
    vidMonitorValue ret = { NULL };

    switch (valtyp) {
    case VIDMODE_MON_VENDOR:
        ret.ptr = "X.Org";
        break;
    case VIDMODE_MON_MODEL:
        ret.ptr = "Lorie";
        break;
    case VIDMODE_MON_NHSYNC:
    case VIDMODE_MON_NVREFRESH:
        ret.i = 0;
        break;
    case VIDMODE_MON_HSYNC_LO:
    case VIDMODE_MON_HSYNC_HI:
    case VIDMODE_MON_VREFRESH_LO:
    case VIDMODE_MON_VREFRESH_HI:
        ret.f = 0.0f;
        break;
    }
    return ret;
}

static Bool
lorieVidModeGetCurrentModeline(ScreenPtr pScreen, DisplayModePtr *mode, int *dotClock)
{
    if (!lorieCurrentModeValid)
        return FALSE;

    *mode = &lorieCurrentMode;
    *dotClock = lorieCurrentMode.Clock;
    return TRUE;
}

static Bool
lorieVidModeGetFirstModeline(ScreenPtr pScreen, DisplayModePtr *mode, int *dotClock)
{
    return lorieVidModeGetCurrentModeline(pScreen, mode, dotClock);
}

static Bool
lorieVidModeGetNextModeline(ScreenPtr pScreen, DisplayModePtr *mode, int *dotClock)
{
    return FALSE;
}

static Bool
lorieVidModeDeleteModeline(ScreenPtr pScreen, DisplayModePtr mode)
{
    return FALSE;
}

static Bool
lorieVidModeZoomViewport(ScreenPtr pScreen, int zoom)
{
    return FALSE;
}

static Bool
lorieVidModeGetViewPort(ScreenPtr pScreen, int *x, int *y)
{
    *x = 0;
    *y = 0;
    return TRUE;
}

static Bool
lorieVidModeSetViewPort(ScreenPtr pScreen, int x, int y)
{
    return FALSE;
}

static Bool
lorieVidModeSwitchMode(ScreenPtr pScreen, DisplayModePtr mode)
{
    return FALSE;
}

static Bool
lorieVidModeLockZoom(ScreenPtr pScreen, Bool lock)
{
    return FALSE;
}

static int
lorieVidModeGetNumOfClocks(ScreenPtr pScreen, Bool *progClock)
{
    *progClock = TRUE;
    return 0;
}

static Bool
lorieVidModeGetClocks(ScreenPtr pScreen, int *Clocks)
{
    return FALSE;
}

static ModeStatus
lorieVidModeCheckModeForMonitor(ScreenPtr pScreen, DisplayModePtr mode)
{
    return MODE_OK;
}

static ModeStatus
lorieVidModeCheckModeForDriver(ScreenPtr pScreen, DisplayModePtr mode)
{
    return MODE_BAD;
}

static void
lorieVidModeSetCrtcForMode(ScreenPtr pScreen, DisplayModePtr mode)
{
}

static Bool
lorieVidModeAddModeline(ScreenPtr pScreen, DisplayModePtr mode)
{
    return FALSE;
}

static int
lorieVidModeGetDotClock(ScreenPtr pScreen, int Clock)
{
    return Clock;
}

static int
lorieVidModeGetNumOfModes(ScreenPtr pScreen)
{
    return lorieCurrentModeValid ? 1 : 0;
}

static Bool
lorieVidModeSetGamma(ScreenPtr pScreen, float red, float green, float blue)
{
    return FALSE;
}

static Bool
lorieVidModeGetGamma(ScreenPtr pScreen, float *red, float *green, float *blue)
{
    *red = 1.0f;
    *green = 1.0f;
    *blue = 1.0f;
    return TRUE;
}

static Bool
lorieVidModeSetGammaRamp(ScreenPtr pScreen, int size, CARD16 *r, CARD16 *g, CARD16 *b)
{
    return FALSE;
}

static Bool
lorieVidModeGetGammaRamp(ScreenPtr pScreen, int size, CARD16 *r, CARD16 *g, CARD16 *b)
{
    return FALSE;
}

static int
lorieVidModeGetGammaRampSize(ScreenPtr pScreen)
{
    return 0;
}

void
lorieVidModeUpdate(ScreenPtr pScreen, uint32_t framerate)
{
    RRCrtcPtr crtc;
    RRModePtr rrMode;

    if (!pScreen) {
        lorieCurrentModeValid = FALSE;
        return;
    }

    crtc = RRFirstEnabledCrtc(pScreen);
    rrMode = crtc ? crtc->mode : NULL;

    if (rrMode && rrMode->mode.width == pScreen->width && rrMode->mode.height == pScreen->height) {
        const xRRModeInfo *rr = &rrMode->mode;

        lorieCurrentMode = (DisplayModeRec) {
            .prev = &lorieCurrentMode,
            .next = &lorieCurrentMode,
            .name = "",
            .status = MODE_OK,
            .Clock = (int) (rr->dotClock / 1000),
            .HDisplay = rr->width,
            .HSyncStart = rr->hSyncStart,
            .HSyncEnd = rr->hSyncEnd,
            .HTotal = rr->hTotal,
            .HSkew = rr->hSkew,
            .VDisplay = rr->height,
            .VSyncStart = rr->vSyncStart,
            .VSyncEnd = rr->vSyncEnd,
            .VTotal = rr->vTotal,
            .VScan = 1,
            .Flags = (int) rr->modeFlags,
        };
        lorieCurrentModeValid = TRUE;
        return;
    }

    struct libxcvt_mode_info *info = libxcvt_gen_mode_info(
        pScreen->width, pScreen->height, framerate ? (float) framerate : 60.0f, 0, 0);
    if (!info) {
        lorieCurrentModeValid = FALSE;
        return;
    }

    lorieCurrentMode = (DisplayModeRec) {
        .prev = &lorieCurrentMode,
        .next = &lorieCurrentMode,
        .name = "",
        .status = MODE_OK,
        .Clock = (int) info->dot_clock,
        .HDisplay = (int) info->hdisplay,
        .HSyncStart = info->hsync_start,
        .HSyncEnd = info->hsync_end,
        .HTotal = info->htotal,
        .HSkew = 0,
        .VDisplay = (int) info->vdisplay,
        .VSyncStart = info->vsync_start,
        .VSyncEnd = info->vsync_end,
        .VTotal = info->vtotal,
        .VScan = 1,
        .Flags = (int) info->mode_flags,
    };
    free(info);
    lorieCurrentModeValid = TRUE;
}

Bool
lorieVidModeInit(ScreenPtr pScreen, uint32_t framerate)
{
    VidModePtr pVidMode;

    pVidMode = VidModeInit(pScreen);
    if (!pVidMode)
        return FALSE;

    lorieVidModeUpdate(pScreen, framerate);

    pVidMode->Flags = 0;
    pVidMode->First = NULL;
    pVidMode->Next = NULL;

    pVidMode->GetMonitorValue = lorieVidModeGetMonitorValue;
    pVidMode->GetCurrentModeline = lorieVidModeGetCurrentModeline;
    pVidMode->GetFirstModeline = lorieVidModeGetFirstModeline;
    pVidMode->GetNextModeline = lorieVidModeGetNextModeline;
    pVidMode->DeleteModeline = lorieVidModeDeleteModeline;
    pVidMode->ZoomViewport = lorieVidModeZoomViewport;
    pVidMode->GetViewPort = lorieVidModeGetViewPort;
    pVidMode->SetViewPort = lorieVidModeSetViewPort;
    pVidMode->SwitchMode = lorieVidModeSwitchMode;
    pVidMode->LockZoom = lorieVidModeLockZoom;
    pVidMode->GetNumOfClocks = lorieVidModeGetNumOfClocks;
    pVidMode->GetClocks = lorieVidModeGetClocks;
    pVidMode->CheckModeForMonitor = lorieVidModeCheckModeForMonitor;
    pVidMode->CheckModeForDriver = lorieVidModeCheckModeForDriver;
    pVidMode->SetCrtcForMode = lorieVidModeSetCrtcForMode;
    pVidMode->AddModeline = lorieVidModeAddModeline;
    pVidMode->GetDotClock = lorieVidModeGetDotClock;
    pVidMode->GetNumOfModes = lorieVidModeGetNumOfModes;
    pVidMode->SetGamma = lorieVidModeSetGamma;
    pVidMode->GetGamma = lorieVidModeGetGamma;
    pVidMode->SetGammaRamp = lorieVidModeSetGammaRamp;
    pVidMode->GetGammaRamp = lorieVidModeGetGammaRamp;
    pVidMode->GetGammaRampSize = lorieVidModeGetGammaRampSize;

    return TRUE;
}

void
lorieVidModeExtensionInit(void)
{
    VidModeAddExtension(FALSE);
}

#else

void
lorieVidModeUpdate(ScreenPtr pScreen, uint32_t framerate)
{
}

Bool
lorieVidModeInit(ScreenPtr pScreen, uint32_t framerate)
{
    return TRUE;
}

void
lorieVidModeExtensionInit(void)
{
}

#endif /* XF86VIDMODE */
