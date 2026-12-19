// ewmh_stub_wm: the smallest "window manager" that lets a test watch EWMH requests on a bare Xvfb
// (which has no window manager, so nothing would ever answer _NET_WM_STATE requests).
//
// It does what the EWMH spec asks of a window manager for the requests the tests make:
//   - maps windows that ask to be mapped, and applies their move/resize requests;
//   - on a _NET_WM_STATE client message sent to the root window, adds or removes the states in
//     the window's _NET_WM_STATE property (action 0 = remove, 1 = add, 2 = toggle).
// It does NOT stack windows, decorate them or focus them. A test that passes with this stub shows
// that the request is well formed; it does not show that Mutter, KWin, Openbox... honour it.
//
//   ewmh_stub_wm            runs until SIGTERM / SIGINT
//   ewmh_stub_wm --deaf     negative control: announces the same hints but never changes any state,
//                           like a window manager that ignores the request (a test must FAIL with it)
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xproto.h>
#include <sys/select.h>
#include <sys/time.h>

#include <algorithm>
#include <csignal>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <vector>

static volatile std::sig_atomic_t gStop = 0;
static void onSignal(int) { gStop = 1; }

static int onXError(Display*, XErrorEvent* e) {
  if (e->request_code == X_ChangeWindowAttributes && e->error_code == BadAccess) {
    std::fprintf(stderr, "ewmh_stub_wm: another window manager is running\n");
    std::exit(1);
  }
  return 0;  // windows vanish all the time: ignore the other errors
}

static std::vector<Atom> readStates(Display* d, Window w, Atom prop) {
  std::vector<Atom> out;
  Atom type;
  int format;
  unsigned long n, left;
  unsigned char* data = nullptr;
  if (XGetWindowProperty(d, w, prop, 0, 64, False, XA_ATOM, &type, &format, &n, &left, &data) == Success && data) {
    if (type == XA_ATOM && format == 32)
      for (unsigned long i = 0; i < n; ++i) out.push_back(reinterpret_cast<long*>(data)[i]);
    XFree(data);
  }
  return out;
}

int main(int argc, char** argv) {
  const bool deaf = argc > 1 && std::string(argv[1]) == "--deaf";
  Display* d = XOpenDisplay(nullptr);
  if (!d) { std::fprintf(stderr, "ewmh_stub_wm: cannot open the display\n"); return 1; }
  struct sigaction sa{};
  sa.sa_handler = onSignal;
  sigaction(SIGTERM, &sa, nullptr);
  sigaction(SIGINT, &sa, nullptr);
  XSetErrorHandler(onXError);
  const Window root = DefaultRootWindow(d);
  XSelectInput(d, root, SubstructureRedirectMask | SubstructureNotifyMask);
  XSync(d, False);

  const Atom netState = XInternAtom(d, "_NET_WM_STATE", False);
  const Atom supported[] = {netState, XInternAtom(d, "_NET_WM_STATE_ABOVE", False),
                            XInternAtom(d, "_NET_WM_STATE_BELOW", False)};
  XChangeProperty(d, root, XInternAtom(d, "_NET_SUPPORTED", False), XA_ATOM, 32, PropModeReplace,
                  reinterpret_cast<const unsigned char*>(supported), 3);
  XFlush(d);
  std::printf("ewmh_stub_wm: ready\n");
  std::fflush(stdout);

  while (!gStop) {
    while (XPending(d)) {
      XEvent ev;
      XNextEvent(d, &ev);
      switch (ev.type) {
        case MapRequest: XMapWindow(d, ev.xmaprequest.window); break;
        case ConfigureRequest: {
          XWindowChanges c;
          c.x = ev.xconfigurerequest.x;
          c.y = ev.xconfigurerequest.y;
          c.width = ev.xconfigurerequest.width;
          c.height = ev.xconfigurerequest.height;
          c.border_width = ev.xconfigurerequest.border_width;
          c.sibling = ev.xconfigurerequest.above;
          c.stack_mode = ev.xconfigurerequest.detail;
          XConfigureWindow(d, ev.xconfigurerequest.window, static_cast<unsigned>(ev.xconfigurerequest.value_mask), &c);
          break;
        }
        case ClientMessage:
          if (!deaf && ev.xclient.message_type == netState && ev.xclient.format == 32) {
            const Window w = ev.xclient.window;
            std::vector<Atom> states = readStates(d, w, netState);
            const long action = ev.xclient.data.l[0];
            for (int i = 1; i <= 2; ++i) {
              const Atom a = static_cast<Atom>(ev.xclient.data.l[i]);
              if (!a) continue;
              auto it = std::find(states.begin(), states.end(), a);
              const bool has = it != states.end();
              if (action == 0) { if (has) states.erase(it); }
              else if (action == 1) { if (!has) states.push_back(a); }
              else if (action == 2) { if (has) states.erase(it); else states.push_back(a); }
            }
            XChangeProperty(d, w, netState, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(states.data()), static_cast<int>(states.size()));
            XFlush(d);
          }
          break;
        default: break;
      }
    }
    XFlush(d);
    // Wait for the next event, waking up regularly to notice a signal.
    struct timeval tv{0, 50000};
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(ConnectionNumber(d), &fds);
    select(ConnectionNumber(d) + 1, &fds, nullptr, nullptr, &tv);
  }
  XCloseDisplay(d);
  return 0;
}
