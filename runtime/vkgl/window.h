// Window surfaces: a swapchain a window, whose acquired image is framebuffer 0 of the context
// that has the surface current. RGBA8, three images or more, rows top down as the display takes
// them: the only target drawn flipped. window_create() and window_destroy() may be called by a
// thread other than the one that draws, for a window that is current on no thread.
#pragma once

#include "vk.h"

namespace vkgl {

struct Window;

// Why a window call failed, for eglGetError().
enum class WindowError { kNone, kNativeWindow, kInUse, kAlloc };

Window* window_create(void* native, WindowError* error);
void window_destroy(Window* w);
void window_size(const Window* w, int* width, int* height);
// The image framebuffer 0 draws into, acquired at its first use after a swap; nullptr when the
// surface is lost.
Image* window_image(Window* w);
// Hands the frame over and presents it; does not wait for the GPU. False when the surface is lost.
bool window_swap(Window* w);
// 1: FIFO. 0: MAILBOX, or IMMEDIATE; stops where the surface has neither.
void window_interval(Window* w, int interval);
// The thread that draws leaves the window: what is recorded into its image is submitted.
void window_leave(Window* w);

// VK_GOOGLE_display_timing: the id the next swap's picture gets, the time it is asked for, and
// the time a swapped one was shown (CLOCK_MONOTONIC ns). The driver tells that time late: on the
// RG DS only once four later pictures were presented (900 of 906 pictures; 5 to 7 for the others),
// 120 to 230 ms after the swap. So a time pending says nothing about the display, and with no
// further present it may stay pending.
uint64_t window_next_frame(const Window* w);
void window_present_at(Window* w, int64_t time);
// The display's refresh period for the window's swapchain (vkGetRefreshCycleDurationGOOGLE), as
// the driver said when the swapchain was made; false without it.
bool window_refresh(const Window* w, int64_t* ns);
enum class Shown { kKnown, kPending, kGone };
Shown window_present_time(Window* w, uint64_t id, int64_t* time);

}  // namespace vkgl
