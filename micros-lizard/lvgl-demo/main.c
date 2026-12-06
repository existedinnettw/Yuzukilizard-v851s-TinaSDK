/* Minimal LVGL v9 launcher for the Yuzukilizard: /dev/fb0 + evdev touch. */
#include "lvgl/lvgl.h"
#include "lvgl/demos/lv_demos.h"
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

    lv_indev_t *touch = lv_evdev_create(LV_INDEV_TYPE_POINTER, env_or("LV_TOUCH", "/dev/input/event0"));
    if (touch && getenv("LV_TOUCH_INVERT_X")) {
        int32_t w = lv_display_get_horizontal_resolution(disp);
        int32_t h = lv_display_get_vertical_resolution(disp);
        lv_evdev_set_calibration(touch, w, 0, 0, h);
    }

    if (!strcmp(demo, "widgets"))        lv_demo_widgets();
    else if (!strcmp(demo, "benchmark")) lv_demo_benchmark();
    else if (!strcmp(demo, "music"))     lv_demo_music();
    else if (!strcmp(demo, "stress"))    lv_demo_stress();
    else {
        fprintf(stderr, "usage: %s [widgets|benchmark|music|stress]\n", argv[0]);
        return 1;
    }

    for (;;) {
        uint32_t idle = lv_timer_handler();
        if (idle > 20) idle = 20;
        usleep(idle * 1000);
    }
}
