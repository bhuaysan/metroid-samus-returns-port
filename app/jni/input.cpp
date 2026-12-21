// The app's input half on Android: Input.java's buttons, touches and stick and Main.java's system
// events, on the UI thread - Android's input thread of input.h - handed to the portable half
// (input_core.cpp), which maps them and writes the boundary's input block. Nothing is mapped
// here.
#include <jni.h>

#include "input.h"

extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Input_pad(JNIEnv*, jclass, jint bits) {
  input::pad(uint32_t(bits));
}

extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Input_thumb(JNIEnv*, jclass, jint which,
                                                                       jboolean down) {
  input::thumb(int(which), down != 0);
}

extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Input_menu(JNIEnv*, jclass, jboolean down) {
  input::menu_button(down != 0);
}

extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Input_touch(JNIEnv*, jclass,
                                                                       jboolean down, jfloat x,
                                                                       jfloat y) {
  input::touch(down != 0, x, y);
}

extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Input_stick(JNIEnv*, jclass, jfloat x,
                                                                       jfloat y) {
  input::stick(x, y);
}

// Main.java's window lost the focus (Input.focusLost): an unfocused window gets no key or
// joystick events.
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Input_lost(JNIEnv*, jclass) {
  input::lost("focus lost");
}

extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Input_mark(JNIEnv*, jclass) {
  input::mark();
}

// Main.java's onPause - HOME or SLEEP for the game.
extern "C" JNIEXPORT void JNICALL Java_dev_msr_app_Main_system(JNIEnv*, jclass, jint event) {
  input::system_event(uint32_t(event));
}
