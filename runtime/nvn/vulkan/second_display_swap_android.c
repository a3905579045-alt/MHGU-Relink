// Android's extra game surface. The HUD window is independent (second_display_android.c).
#include "second_display.h"
#if defined(MHGU_DUAL_SCREEN) && defined(__ANDROID__)
#include <android/native_window_jni.h>
#include <pthread.h>
#include <time.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static ANativeWindow *available, *pending, *rendering;

ANativeWindow *second_display_game_window(void) {
    pthread_mutex_lock(&lock);
    pending = available;
    if (pending) ANativeWindow_acquire(pending);
    ANativeWindow *window = pending;
    pthread_mutex_unlock(&lock);
    return window;
}

void second_display_game_window_finish(bool using) {
    pthread_mutex_lock(&lock);
    ANativeWindow *window = pending;
    pending = NULL;
    if (using) rendering = window;
    pthread_mutex_unlock(&lock);
    if (!using && window) ANativeWindow_release(window);
}

void second_display_game_window_release(ANativeWindow *window) {
    pthread_mutex_lock(&lock);
    rendering = NULL;
    pthread_mutex_unlock(&lock);
    ANativeWindow_release(window);
}

JNIEXPORT void JNICALL Java_com_mhgu_relink_DualScreen_nativeGameSurface(JNIEnv *env, jclass cls, jobject surface, jint w, jint h) {
    (void)cls;
    ANativeWindow *next = surface && w > 0 && h > 0 ? ANativeWindow_fromSurface(env, surface) : NULL;
    pthread_mutex_lock(&lock);
    ANativeWindow *old = available;
    available = next;
    pthread_mutex_unlock(&lock);
    if (!old) return;
    // shortcut: just a bounded wait for a still-live renderer, revisit if a device stalls during a display change.
    if (old != next) for (int i = 0; i < 25; ++i) {
        pthread_mutex_lock(&lock);
        bool used = rendering == old || pending == old;
        pthread_mutex_unlock(&lock);
        if (!used) break;
        struct timespec delay = {0, 10000000};
        nanosleep(&delay, NULL);
    }
    ANativeWindow_release(old);
}
#endif
