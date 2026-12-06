{
  lib,
  stdenv,
  fetchFromGitHub,
}:
stdenv.mkDerivation {
  pname = "lvgl-demo";
  version = "9.6.0";

  src = ./.;

  lvgl = fetchFromGitHub {
    owner = "lvgl";
    repo = "lvgl";
    rev = "v9.6.0";
    hash = "sha256-CF+Vd0f+oONispeiPZpnnLwlBm/EQsJWa177SgNB9Oo=";
  };

  postUnpack = ''
    cp -r $lvgl $sourceRoot/lvgl
    chmod -R u+w $sourceRoot/lvgl
  '';

  # Generate lv_conf.h from the upstream template.
  # - LV_USE_GESTURE_RECOGNITION (needs LV_USE_FLOAT) makes the evdev driver
  #   track multi-touch slots: the pointer follows the first finger instead
  #   of jumping between fingers, and pinch / rotate / two-finger swipe
  #   gestures (LV_EVENT_GESTURE) work.
  # - libc malloc instead of LVGL's fixed 256 KB pool: software rotation in
  #   the fbdev driver allocates a second draw-buffer-sized buffer, which
  #   does not fit the pool (segfault with LV_ROTATION != 0).
  # - Gesture thresholds for a 3.1" screen: the first recognizer to fire
  #   wins, and the default rotate threshold (0.2 rad) fired long before a
  #   pinch reached 1.5x, so pinch never triggered. Rotate 0.5 rad, pinch
  #   1.25x / 0.8x.
  # - 16 ms refresh/indev period (60 Hz) instead of 33 ms for smoother drags.
  preBuild = ''
    sed -e 's/^#if 0 .*Set this to "1" to enable content.*/#if 1/' \
        -e 's/^#define LV_USE_STDLIB_MALLOC .*/#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB/' \
        -e 's/^#define LV_DEF_REFR_PERIOD .*/#define LV_DEF_REFR_PERIOD 16/' \
        -e 's/^#define LV_USE_FLOAT .*/#define LV_USE_FLOAT 1/' \
        -e 's/^#define LV_USE_GESTURE_RECOGNITION .*/#define LV_USE_GESTURE_RECOGNITION 1/' \
        -e 's/^\(\s*#define LV_INDEV_DEF_GESTURE_PINCH_DOWN_THRESHOLD\) .*/\1 80/' \
        -e 's/^\(\s*#define LV_INDEV_DEF_GESTURE_PINCH_UP_THRESHOLD\) .*/\1 125/' \
        -e 's/^\(\s*#define LV_INDEV_DEF_GESTURE_ROTATION_THRESHOLD\) .*/\1 500/' \
        -e 's/^#define LV_USE_LINUX_FBDEV .*/#define LV_USE_LINUX_FBDEV 1/' \
        -e 's/^#define LV_USE_EVDEV .*/#define LV_USE_EVDEV 1/' \
        -e 's/^#define LV_USE_DEMO_WIDGETS .*/#define LV_USE_DEMO_WIDGETS 1/' \
        -e 's/^#define LV_USE_DEMO_BENCHMARK .*/#define LV_USE_DEMO_BENCHMARK 1/' \
        -e 's/^#define LV_USE_DEMO_MUSIC .*/#define LV_USE_DEMO_MUSIC 1/' \
        -e 's/^#define LV_USE_DEMO_STRESS .*/#define LV_USE_DEMO_STRESS 1/' \
        -e 's/^#define LV_FONT_MONTSERRAT_\(12\|14\|16\|18\|20\|22\|24\|26\|28\|32\) .*/#define LV_FONT_MONTSERRAT_\1 1/' \
        lvgl/lv_conf_template.h > lv_conf.h
    for want in '^#if 1$' 'LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB' 'LV_DEF_REFR_PERIOD 16' 'LV_USE_FLOAT 1' \
        'LV_USE_GESTURE_RECOGNITION 1' 'PINCH_UP_THRESHOLD 125' 'ROTATION_THRESHOLD 500' 'LV_USE_LINUX_FBDEV 1' 'LV_USE_EVDEV 1' \
        'LV_USE_DEMO_WIDGETS 1' 'LV_FONT_MONTSERRAT_32 1'; do
      grep -q "$want" lv_conf.h || { echo "lv_conf.h: missing $want" >&2; exit 1; }
    done

    find lvgl/src lvgl/demos lvgl/examples/others/gestures -name '*.c' > srcs.txt
    echo main.c >> srcs.txt
    {
      echo 'OBJS := $(patsubst %.c,build/%.o,$(shell cat srcs.txt))'
      echo 'lvgl-demo: $(OBJS)'
      printf '\t$(CC) -o $@ $^ -lm\n'
      echo 'build/%.o: %.c'
      printf '\t@mkdir -p $(dir $@)\n'
      printf '\t$(CC) -O2 -I. -DLV_CONF_INCLUDE_SIMPLE -c $< -o $@\n'
    } > Makefile
  '';

  enableParallelBuilding = true;

  installPhase = ''
    install -Dm755 lvgl-demo $out/bin/lvgl-demo
  '';

  meta.mainProgram = "lvgl-demo";
}
