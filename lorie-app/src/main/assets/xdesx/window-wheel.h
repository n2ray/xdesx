// Lorie exposes Android and touchpad wheel motion through one persistent XInput device.
// Listen only on the app content window; X still handles hit testing and window-manager grabs.
#include <X11/extensions/XInput2.h>

struct window_wheel {
    int opcode, source, axis[2];
    double increment[2], last[2];
    unsigned long baseline;
};

static void wheel_baseline(Display *d, struct window_wheel *s) {
    int count;
    s->baseline = NextRequest(d);
    XIDeviceInfo *info = XIQueryDevice(d, s->source, &count);
    if (info && count) {
        for (int i = 0; i < info->num_classes; i++) {
            if (info->classes[i]->type != XIValuatorClass) continue;
            XIValuatorClassInfo *a = (XIValuatorClassInfo *)info->classes[i];
            for (int k = 0; k < 2; k++)
                if (s->axis[k] == a->number) s->last[k] = a->value;
        }
    }
    if (info) XIFreeDeviceInfo(info);
}

static int select_window_wheel(Display *d, Window win, struct window_wheel *s) {
    int major = 2, minor = 1, event_base, error_base, count;
    if (!XQueryExtension(d, "XInputExtension", &s->opcode, &event_base, &error_base) ||
        XIQueryVersion(d, &major, &minor) != Success || (major == 2 && minor < 1)) return 0;
    XIDeviceInfo *devices = XIQueryDevice(d, XIAllDevices, &count);
    if (!devices) return 0;
    for (int i = 0; i < count; i++) {
        if (devices[i].use != XISlavePointer || strcmp(devices[i].name, "Lorie mouse")) continue;
        for (int j = 0; j < devices[i].num_classes; j++) {
            if (devices[i].classes[j]->type != XIScrollClass) continue;
            XIScrollClassInfo *c = (XIScrollClassInfo *)devices[i].classes[j];
            int k = c->scroll_type == XIScrollTypeHorizontal ? 0 : 1;
            s->axis[k] = c->number;
            s->increment[k] = c->increment;
        }
        s->source = devices[i].deviceid;
        break;
    }
    XIFreeDeviceInfo(devices);
    if (!s->increment[0] || !s->increment[1]) return 0;
    unsigned char bits[XIMaskLen(XI_Motion)] = {0};
    XISetMask(bits,XI_Motion);
    XISetMask(bits,XI_ButtonPress);
    XISetMask(bits,XI_ButtonRelease);
    XIEventMask mask = {XIAllMasterDevices, sizeof(bits), bits};
    return XISelectEvents(d,win,&mask,1)==Success;
}

// A scroll event carries the pointer position itself: scrolling over a letterbox must
// not scroll a letterboxed app at its last pointer position inside the picture.
static int window_wheel_event(int fd, struct window_wheel *s, const XIDeviceEvent *e) {
    int x = (int)e->event_x, y = (int)e->event_y;
    uint32_t coords = (uint32_t)(uint16_t)x << 16 | (uint16_t)y;
    if (e->evtype != XI_Motion) {
        int b = e->detail;
        if (b < 1 || b > 7) return 1;
        if (b >= 4 && e->sourceid == s->source && (e->flags & XIPointerEmulated)) return 1;
        return event(fd,(e->evtype == XI_ButtonPress ? 16 : 32)+b,x,y);
    }
    int scroll = 0;
    if (e->sourceid == s->source && !(e->flags & XIPointerEmulated)) {
        const double *value = e->valuators.values;
        for (int axis = 0; axis < e->valuators.mask_len * 8; axis++) {
            if (!XIMaskIsSet(e->valuators.mask,axis)) continue;
            for (int k = 0; k < 2; k++) {
                if (axis != s->axis[k]) continue;
                scroll = 1;
                // Queries on window entry can include input still queued for this client.
                if (e->serial < s->baseline) continue;
                float delta = (*value - s->last[k]) / s->increment[k];
                s->last[k] = *value;
                uint32_t wire;
                memcpy(&wire,&delta,sizeof(wire));
                if (delta && !event(fd,12+k,coords,wire)) return 0;
            }
            value++;
        }
    }
    return scroll || event(fd,6,x,y);
}
