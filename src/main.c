#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>

// [COPIED BOILERPLATE]: Linux X11 headers for raw window creation and pixel blitting
#include <X11/Xlib.h>
#include <X11/Xutil.h>

// [COPIED BOILERPLATE]: Linux PulseAudio Simple API for streaming raw PCM audio
#include <pulse/simple.h>
#include <pulse/error.h>

// [COPIED]: nob.h library for high-resolution timing utilities
#define NOB_IMPLEMENTATION
#define NOB_STRIP_PREFIX
#include "nob.h"

// Interface structure shared between the platform layer and the game cartridge
typedef struct {
    uint32_t *display;        // Pointer to the RGBA32 pixel framebuffer
    size_t display_width;
    size_t display_height;
    int16_t *audio;           // Pointer to the interleaved 16-bit PCM audio buffer
    size_t audio_sample_rate;
    size_t audio_channels;
    size_t fps;
} Game_Config;

// External game callbacks implemented in src/game.c
extern Game_Config game_init(void);
extern void game_update(uint64_t current_fps);
extern void game_key_event(KeySym key, bool pressed);

int main(void) {
    // 1. Initialize the game and retrieve display/audio specifications
    Game_Config game = game_init();

    // 2. [COPIED BOILERPLATE]: Initialize PulseAudio playback stream
    pa_sample_spec ss = {
        .format = PA_SAMPLE_S16LE, // Signed 16-bit Little Endian
        .rate = game.audio_sample_rate,
        .channels = game.audio_channels
    };
    int pa_err;
    pa_simple *pa = pa_simple_new(NULL, "3D_Software_Game", PA_STREAM_PLAYBACK, NULL, "GameAudio", &ss, NULL, NULL, &pa_err);
    if (!pa) {
        fprintf(stderr, "PulseAudio error: %s\n", pa_strerror(pa_err));
        return 1;
    }

    // 3. [COPIED BOILERPLATE]: Connect to X11 server and create a simple window
    Display *display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "Cannot open X11 display\n");
        return 1;
    }
    Window root = DefaultRootWindow(display);
    Window window = XCreateSimpleWindow(display, root, 0, 0, game.display_width, game.display_height, 0, 0, 0);
    XStoreName(display, window, "No-GPU 3D Engine");

    XWindowAttributes wa;
    XGetWindowAttributes(display, window, &wa);

    // Wrap the game's display buffer in an XImage for zero-copy software blitting
    XImage *image = XCreateImage(display, wa.visual, wa.depth, ZPixmap, 0,
                                 (char*)game.display, game.display_width, game.display_height, 32, 0);
    GC gc = XCreateGC(display, window, 0, NULL);

    // Register window close protocol (WM_DELETE_WINDOW) and keyboard input events
    Atom wm_delete = XInternAtom(display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(display, window, &wm_delete, 1);
    XSelectInput(display, window, KeyPressMask | KeyReleaseMask);
    XMapWindow(display, window);

    uint64_t frame_duration_ns = NOB_NANOS_PER_SEC / game.fps;
    size_t audio_bytes = (game.audio_sample_rate / game.fps) * game.audio_channels * sizeof(int16_t);
    bool quit = false;
    uint64_t current_fps = game.fps;

    // 4. Main Game Loop
    while (!quit) {
        uint64_t begin = nanos_since_unspecified_epoch();
	uint64_t current_fps = game.fps;

        // Drain and process all pending X11 events
        while (XPending(display) > 0) {
            XEvent event;
            XNextEvent(display, &event);
            switch (event.type) {
                case ClientMessage:
                    if ((Atom)event.xclient.data.l[0] == wm_delete) quit = true;
                    break;
                case KeyPress:
                    game_key_event(XLookupKeysym(&event.xkey, 0), true);
                    break;
                case KeyRelease:
                    game_key_event(XLookupKeysym(&event.xkey, 0), false);
                    break;
            }
        }

        // Advance game logic and render the next frame into memory buffers
        game_update(current_fps);

        XPutImage(display, window, gc, image, 0, 0, 0, 0, game.display_width, game.display_height);
        pa_simple_write(pa, game.audio, audio_bytes, &pa_err);

        // Blit pixel buffer to the X11 window and write audio samples to PulseAudio
        XPutImage(display, window, gc, image, 0, 0, 0, 0, game.display_width, game.display_height);
        pa_simple_write(pa, game.audio, audio_bytes, &pa_err);
	// Measure frame time before sleeping to calculate raw CPU FPS
        uint64_t work_elapsed = nanos_since_unspecified_epoch() - begin;
        if (work_elapsed > 0) {
            current_fps = NOB_NANOS_PER_SEC / work_elapsed;
        }

        // Sleep for remaining frame time to cap at target FPS
        if (work_elapsed < frame_duration_ns) {
            usleep((frame_duration_ns - work_elapsed) / 1000);
        }

        // Sleep for remaining frame time to maintain target FPS
        uint64_t elapsed = nanos_since_unspecified_epoch() - begin;
        if (elapsed < frame_duration_ns) {
            usleep((frame_duration_ns - elapsed) / 1000);
        }
    }

    // Cleanup resources
    pa_simple_free(pa);
    XCloseDisplay(display);
    return 0;
}
