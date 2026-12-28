// Shared between the Android platform files (platform_android*.cpp).
#pragma once

#include <functional>
#include <string>
#include <android/input.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>

namespace nx::plat {

ANativeWindow* android_window();                   // platform_android.cpp: the current window, or null
int32_t on_input(android_app*, AInputEvent* e);    // platform_android_input.cpp: the glue's input callback
void show_toast(const char* msg);                  // platform_android.cpp: short Android Toast on UI thread
void request_mouse_capture(bool capture);
void reset_mouse();
bool show_keyboard(std::u16string title, std::u16string initial, int min, int max,
                   std::function<void(std::u16string)> finish);
// platform_android.cpp: the input device the player's buttons and sticks came from (rumble goes to its motors when it
// is an external controller that has some).
void note_controller(int32_t device_id);
// Resolve the device's display style without changing its input mapping.
int controller_prompt_style(int32_t device_id);

}  // namespace nx::plat
