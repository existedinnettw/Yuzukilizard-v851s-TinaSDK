/* Minimal LVGL v9 launcher for the Yuzukilizard: /dev/fb0 + evdev touch. */
#include "lvgl/lvgl.h"
#include "lvgl/demos/lv_demos.h"
#include "lvgl/examples/others/gestures/lv_example_gestures.h"
#include "lvgl/lvgl_private.h" /* gesture recognizer state for LV_GESTURE_DEBUG */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint32_t tick_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static const char *env_or(const char *k, const char *d)
{
    const char *v = getenv(k);
    return (v && *v) ? v : d;
}

int main(int argc, char **argv)
{
    const char *demo = argc > 1 ? argv[1] : "widgets";

    lv_init();
    lv_tick_set_cb(tick_ms);

    lv_display_t *disp = lv_linux_fbdev_create();
    lv_linux_fbdev_set_file(disp, env_or("LV_FBDEV", "/dev/fb0"));

    /* LV_ROTATION=0|90|180|270 (default 90: landscape 800x480). The fbdev
     * driver rotates in software and LVGL rotates touch input to match. */
    switch (atoi(env_or("LV_ROTATION", "90"))) {
    case 90:  lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_90);  break;
    case 180: lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_180); break;
    case 270: lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_270); break;
    default:  break;
    }

    lv_indev_t *touch = lv_evdev_create(LV_INDEV_TYPE_POINTER, env_or("LV_TOUCH", "/dev/input/event0"));
    /* axis inversion comes from the DT (touchscreen-inverted-x) */

    /* LVGL 9.6 bug: the rotate recognizer allocates its config zeroed and
     * never applies LV_INDEV_DEF_GESTURE_ROTATION_THRESHOLD, so its threshold
     * is 0 rad: any two-finger touch is "recognized" as a rotation at once
     * and pinch / two-finger swipe never get a chance. Set the thresholds
     * explicitly (values tuned for the 3.1" panel). */
    if (touch) {
        lv_indev_set_rotation_rad_threshold(touch, 0.5f);
        lv_indev_set_pinch_up_threshold(touch, 1.25f);
        lv_indev_set_pinch_down_threshold(touch, 0.8f);
    }

    if (!strcmp(demo, "widgets"))        lv_demo_widgets();
    else if (!strcmp(demo, "benchmark")) lv_demo_benchmark();
    else if (!strcmp(demo, "music"))     lv_demo_music();
    else if (!strcmp(demo, "stress"))    lv_demo_stress();
    /* two-finger pinch / rotate / swipe test (LV_USE_GESTURE_RECOGNITION) */
    else if (!strcmp(demo, "gestures"))  lv_example_gestures();
    else {
        fprintf(stderr, "usage: %s [widgets|benchmark|music|stress|gestures]\n", argv[0]);
        return 1;
    }

    /* LV_GESTURE_DEBUG=1: print the pinch/rotate/swipe recognizer states,
     * finger count and pinch scale whenever they change. */
    int gdebug = getenv("LV_GESTURE_DEBUG") != NULL;
    char last[160] = "";

    for (;;) {
        uint32_t idle = lv_timer_handler();
        if (gdebug && touch) {
            static const int ids[] = {LV_INDEV_GESTURE_PINCH, LV_INDEV_GESTURE_ROTATE,
                                      LV_INDEV_GESTURE_TWO_FINGERS_SWIPE};
            char line[160];
            int n = 0;
            for (int i = 0; i < 3; i++) {
                lv_indev_gesture_recognizer_t *r = &touch->recognizers[ids[i]];
                n += snprintf(line + n, sizeof(line) - n, "%c:%d ", "PRS"[i], (int)r->state);
            }
            lv_indev_gesture_t *g = touch->recognizers[LV_INDEV_GESTURE_PINCH].info;
            if (g)
                snprintf(line + n, sizeof(line) - n, "f=%d scale=%.2f rot=%.2f d=%.0f,%.0f",
                         g->finger_cnt, (double)g->scale, (double)g->rotation,
                         (double)g->delta_x, (double)g->delta_y);
            if (strcmp(line, last)) {
                printf("%s\n", line);
                fflush(stdout);
                strcpy(last, line);
            }
        }
        if (idle > 20) idle = 20;
        usleep(idle * 1000);
    }
}
