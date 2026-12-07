#include "core/logger.hpp"
#include "darwin/darwin_crt.hpp"
#include "objc/objc_runtime.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <dlfcn.h>
#include <string>
#include <unistd.h>
#include <unordered_map>
#include <vector>
using namespace cyport;
using namespace cyport::objc;
using Id = void *;
struct Point {
  double x, y;
};
struct Size {
  double w, h;
};
struct Rect {
  Point origin;
  Size size;
};
struct State {
  std::string text;
  Id target{}, image{}, action{}, mainMenu{};
  Point point{};
  Rect frame{};
  int color{}, pixels{16};
  std::vector<Point> path;
  std::vector<Id> items;
  Id submenu{};
};
static std::unordered_map<Id, State> state;
static Id app, window, view, fifteen, undoItem, timerTarget, timerAction;
static int color;
static double height;
static Id object(const char *name) {
  auto *c = lookup_class(name);
  auto *value = alloc_object(c, c->instance_size);
  set_object_dtor(value, [](ObjcObject *obj) { state.erase(obj); });
  return value;
}
static Id temporary(const char *name) {
  return autorelease_object(static_cast<ObjcObject *>(object(name)));
}
static Id allocZone(ObjcClass *c, SEL, Id) {
  return alloc_object(c, c->instance_size);
}
static Id same(Id self, SEL) { return self; }
static Id nothing(Id, SEL) { return nullptr; }
static Id stringUTF(Id, SEL, const char *text) {
  Id s = temporary("NSString");
  state[s].text = text ? text : "";
  return s;
}
static Id initItem(Id item, SEL, Id title, Id action, Id) {
  state[item].text = state[title].text;
  state[item].action = action;
  if (state[item].text == "Fifteen")
    fifteen = item;
  if (state[item].text == "Undo")
    undoItem = item;
  return item;
}
static Id initFrame(Id self, SEL, Rect frame) {
  state[self].frame = frame;
  return self;
}
static Id initWindow(Id self, SEL, Rect r, unsigned long, unsigned long, bool) {
  window = self;
  return initFrame(self, nullptr, r);
}
static Id initImage(Id self, SEL, Size sz) {
  state[self].frame.size = sz;
  return self;
}
static void setImage(Id self, SEL, Id image) {
  state[self].image = image;
  view = self;
  height = state[image].frame.size.h;
}
static Id makeColor(Id, SEL, double r, double g, double b, double) {
  Id obj = object("NSColor");
  state[obj].color = (std::lround(255 * r) << 16) |
                     (std::lround(255 * g) << 8) | std::lround(255 * b);
  return obj;
}
static void fillRect(Rect r) {
  std::printf("rect %06x %.2f %.2f %.2f %.2f\n", color, r.origin.x,
              height - r.origin.y - r.size.h, r.size.w, r.size.h);
}
static void paintPath(Id self, SEL sel) {
  auto &p = state[self].path;
  std::printf("path %06x %d %zu", color, std::strcmp(sel, "fill") == 0,
              p.size());
  for (auto pt : p)
    std::printf(" %.2f %.2f", pt.x, height - pt.y);
  std::puts("");
}
static Id font(Id, SEL, double size) {
  Id f = temporary("NSFont");
  state[f].pixels = std::lround(size);
  return f;
}
static Id attributes(Id, SEL, Id first) {
  // Apple ARM64 passes the trailing variadic key/value pairs on the stack.
  Id d = temporary("NSDictionary");
  state[d].color = state[first].color;
  return d;
}
static int currentFont = 16;
static Size measureText(Id self, SEL, Id) {
  return {state[self].text.size() * currentFont * 0.62, double(currentFont)};
}
static void drawText(Id self, SEL, Point p, Id d) {
  std::printf("text %06x %.2f %.2f %d %s\n", state[d].color, p.x, height - p.y,
              currentFont, state[self].text.c_str());
}
static Id timer(Id, SEL, double, Id target, Id action, Id, bool) {
  timerTarget = target;
  timerAction = action;
  return object("NSTimer");
}
static void invoke(Id target, Id fn, Id arg) {
  reinterpret_cast<void (*)(Id, SEL, Id)>(&cyp_objc_msgSend)(target, (SEL)fn,
                                                             arg);
}
// IDs stay local to the child. Export only actions whose complete host
// services are available; the Mac binary owns the titles, targets and selectors.
static std::vector<Id> menuActions;
static bool supportedAction(Id item) {
  const char *action = (const char *)state[item].action;
  return action && (!strcmp(action, "undoMove:") || !strcmp(action, "redoMove:") ||
                    !strcmp(action, "newGame:"));
}
static void publishMenu() {
  for (Id top : state[state[app].mainMenu].items) {
    for (Id item : state[state[top].submenu].items) {
      if (!supportedAction(item)) continue;
      std::printf("menu %zu\t%s\t%s\n", menuActions.size(),
                  state[top].text.c_str(), state[item].text.c_str());
      menuActions.push_back(item);
    }
  }
}
static void run(Id, SEL) {
  if (!fifteen || !undoItem) {
    std::fprintf(stderr, "Missing menu actions\n");
    std::exit(2);
  }
  invoke(state[fifteen].target, state[fifteen].action, fifteen);
  if (!view || !window) {
    std::fprintf(stderr, "Guest did not create its window\n");
    std::exit(3);
  }
  publishMenu();
  std::printf("present %.0f %.0f\n", state[state[view].image].frame.size.w,
              height);
  std::fflush(stdout);
  char line[128];
  for (;;) {
    AutoreleasePoolScope iteration;
    pollfd input{STDIN_FILENO, POLLIN, 0};
    int ready = poll(&input, 1, timerTarget ? 20 : -1);
    if (ready < 0)
      break;
    if (!ready) {
      invoke(timerTarget, timerAction, nullptr);
    } else {
      if (!std::fgets(line, sizeof(line), stdin))
        break;
      double x, y;
      size_t menuId;
      if (std::sscanf(line, "click %lf %lf", &x, &y) == 2) {
        Id e = object("NSEvent");
        state[e].point = {x, height - 1 - y};
        invoke(view, (Id) "mouseDown:", e);
        invoke(view, (Id) "mouseUp:", e);
        release_object((ObjcObject *)e);
      } else if (std::sscanf(line, "menu %zu", &menuId) == 1 && menuId < menuActions.size()) {
        Id item = menuActions[menuId];
        invoke(state[item].target ? state[item].target : window, state[item].action, item);
      } else if (!std::strcmp(line, "undo\n"))
        invoke(window, state[undoItem].action, undoItem);
      else if (!std::strcmp(line, "quit\n"))
        break;
    }
    std::puts("frame");
    std::fflush(stdout);
  }
}
template <class T>
void method(const char *cls, const char *sel, T imp, bool isClass = false) {
  auto *c = lookup_class(cls);
  if (isClass)
    register_class_method(c, sel, (IMP)imp);
  else
    register_method(c, sel, (IMP)imp);
}
static void registerCocoa(loader::SymbolResolver &r) {
  auto *ns = lookup_class("NSObject");
  const char *names[] = {
      "NSAlert",      "NSApplication",     "NSArray",     "NSAutoreleasePool",
      "NSBezierPath", "NSButton",          "NSColor",     "NSDictionary",
      "NSFont",       "NSGraphicsContext", "NSImage",     "NSImageView",
      "NSMenu",       "NSMenuItem",        "NSObject",    "NSOpenPanel",
      "NSPasteboard", "NSPopUpButton",     "NSSavePanel", "NSString",
      "NSTextField",  "NSTimer",           "NSWindow",    "NSEvent"};
  for (auto name : names) {
    auto *c = lookup_class(name);
    if (!c)
      c = register_class(name, ns);
    r.register_host_symbol(std::string("_OBJC_CLASS_$_") + name, c);
    r.register_host_symbol(std::string("_OBJC_METACLASS_$_") + name, c->isa);
  }
  for (auto name : {"NSString", "NSFont", "NSDictionary", "NSBezierPath"})
    set_pool_managed(lookup_class(name), true);
  app = object("NSApplication");
  method("NSObject", "allocWithZone:", allocZone, true);
  method("NSString", "stringWithUTF8String:", stringUTF, true);
  method(
      "NSApplication", "sharedApplication", +[](Id, SEL) { return app; }, true);
  method(
      "NSApplication",
      "setMainMenu:", +[](Id a, SEL, Id m) { state[a].mainMenu = m; });
  method(
      "NSApplication", "mainMenu",
      +[](Id a, SEL) { return state[a].mainMenu; });
  method("NSApplication", "run", run);
  method("NSMenu", "initWithTitle:", same);
  method("NSMenu", "addItem:", +[](Id menu, SEL, Id item) {
    if (item) state[menu].items.push_back(item);
  });
  method("NSMenuItem", "setSubmenu:", +[](Id item, SEL, Id menu) {
    state[item].submenu = menu;
  });
  method("NSMenuItem", "initWithTitle:action:keyEquivalent:", initItem);
  method(
      "NSMenuItem",
      "setTarget:", +[](Id a, SEL, Id t) { state[a].target = t; });
  method(
      "NSMenuItem",
      "setAction:", +[](Id a, SEL, Id s) { state[a].action = s; });
  method("NSWindow",
         "initWithContentRect:styleMask:backing:defer:", initWindow);
  method("NSWindow", "contentView", same);
  method("NSImage", "initWithSize:", initImage);
  method("NSImageView", "initWithFrame:", initFrame);
  method("NSImageView", "setImage:", setImage);
  method(
      "NSImageView",
      "convertPoint:fromView:", +[](Id, SEL, Point p, Id) { return p; });
  method(
      "NSEvent", "locationInWindow", +[](Id a, SEL) { return state[a].point; });
  method("NSEvent", "modifierFlags", nothing);
  method("NSTextField", "initWithFrame:", initFrame);
  method("NSTextField", "frame", +[](Id a, SEL) { return state[a].frame; });
  method(
      "NSTextField", "sizeToFit",
      +[](Id a, SEL) { state[a].frame.size.h = 18; });
  method("NSColor", "colorWithDeviceRed:green:blue:alpha:", makeColor, true);
  method("NSColor", "set", +[](Id c, SEL) { color = state[c].color; });
  method(
      "NSBezierPath", "bezierPath",
      +[](Id, SEL) { return temporary("NSBezierPath"); }, true);
  method(
      "NSBezierPath",
      "moveToPoint:", +[](Id a, SEL, Point p) { state[a].path = {p}; });
  method(
      "NSBezierPath",
      "lineToPoint:", +[](Id a, SEL, Point p) { state[a].path.push_back(p); });
  method("NSBezierPath", "fill", paintPath);
  method("NSBezierPath", "stroke", paintPath);
  for (auto m : {"userFontOfSize:", "userFixedPitchFontOfSize:"})
    method(
        "NSFont", m,
        +[](Id a, SEL s, double v) {
          currentFont = std::lround(v);
          return font(a, s, v);
        },
        true);
  method("NSDictionary", "dictionaryWithObjectsAndKeys:", attributes, true);
  method("NSString", "sizeWithAttributes:", measureText);
  method("NSString", "drawAtPoint:withAttributes:", drawText);
  method("NSTimer",
         "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:",
         timer, true);
  method("NSTimer", "invalidate", +[](Id, SEL) { timerTarget = nullptr; });
  static uintptr_t emptyVtable;
  static Id stringClass = lookup_class("NSString");
  r.register_host_symbol("___CFConstantStringClassReference", &stringClass);
  r.register_host_symbol("__objc_empty_vtable", &emptyVtable);
  static Id keys[3];
  int i = 0;
  for (auto key : {"_NSFontAttributeName", "_NSForegroundColorAttributeName",
                   "_NSStringPboardType"}) {
    keys[i] = stringUTF(nullptr, nullptr, key);
    r.register_host_symbol(key, &keys[i++]);
  }
  r.register_host_symbol("_NSRectFill", (void *)fillRect);
  for (auto name :
       {"_NSBeep", "_NSDisableScreenUpdates", "_NSEnableScreenUpdates"})
    r.register_host_symbol(name, (void *)+[]() {});
}
int main(int argc, char **argv) {
  // poll must observe every pending command, including a tap and Undo in one
  // write.
  setvbuf(stdin, nullptr, _IONBF, 0);
  if (argc < 2)
    return 2;
  loader::SymbolResolver resolver;
  loader::DyldRuntime dyld(resolver);
  register_objc_runtime(resolver);
  darwin::register_darwin_symbols(resolver, &dyld, argv[1]);
  bool xcalc = std::string(argv[1]).ends_with("/xcalc");
  if (xcalc) {
    setenv("XFILESEARCHPATH", "./defaults/%N", 1);
    // These imports use the same LP64 C ABI on macOS and Android. The
    // Darwin variadic libc calls still go through CyPort's stack adapters.
    auto bind = [&](const char *mac, const char *elf, std::initializer_list<const char *> symbols) {
      void *lib = dlopen(elf, RTLD_NOW | RTLD_LOCAL);
      if (!lib) { std::fprintf(stderr, "%s\n", dlerror()); return false; }
      for (const char *symbol : symbols) {
        void *address = dlsym(lib, symbol);
        if (!address) { std::fprintf(stderr, "%s\n", dlerror()); return false; }
        resolver.register_host_library_symbol(mac, std::string("_") + symbol, address);
      }
      return true;
    };
    if (!bind("libX11.6.dylib", "libX11.so", {
          "XBell","XCreatePixmapFromBitmapData","XDefineCursor","XInternAtom",
          "XMapWindow","XSetWMProtocols","XUnmapWindow"}) ||
        !bind("libXt.6.dylib", "libXt.so", {
          "XtAppAddActions","XtAppInitialize","XtAppMainLoop","XtCreateManagedWidget",
          "XtDestroyApplicationContext","XtDisplay","XtGetApplicationResources",
          "XtGetValues","XtOverrideTranslations","XtOwnSelection","XtParseTranslationTable",
          "XtRealizeWidget","XtScreen","XtSetKeyboardFocus","XtSetLanguageProc",
          "XtSetValues","XtShellStrings","XtStrings","XtWindow"}) ||
        !bind("libXaw.7.dylib", "libXaw.so", {
          "XawToggleUnsetCurrent","commandWidgetClass","formWidgetClass","labelWidgetClass","toggleWidgetClass"}) ||
        !bind("libSystem.B.dylib", "libc.so", {"__strlcpy_chk"}))
      return 1;
    resolver.register_host_library_symbol("libSystem.B.dylib", "_index",
        (void *)(static_cast<const char *(*)(const char *, int)>(&std::strchr)));
  } else {
    registerCocoa(resolver);
  }
  resolver.set_unresolved_handler(
      [](const std::string &lib, const std::string &sym) -> void * {
        std::fprintf(stderr, "Missing %s in %s\n", sym.c_str(), lib.c_str());
        return nullptr;
      });
  std::string error;
  auto *img = dyld.load_image(argv[1], error, false);
  if (!img) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  if (!xcalc) register_macho_objc_metadata(*img);
  dyld.run_all_initializers();
  return reinterpret_cast<int (*)(int, char **)>(img->entry_point())(argc - 1,
                                                                     argv + 1);
}
