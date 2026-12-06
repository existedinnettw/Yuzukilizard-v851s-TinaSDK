{
  lib,
  stdenv,
  fetchFromGitHub,
}:
stdenv.mkDerivation {
  pname = "lvgl-demo";
  version = "9.2.2";

  src = ./.;

  lvgl = fetchFromGitHub {
    owner = "lvgl";
    repo = "lvgl";
    rev = "v9.2.2";
    hash = "sha256-a/UWO12xuNNJSVYHUxkav/raVNotCBX3cTjvBTEH87U=";
  };

  postUnpack = ''
    cp -r $lvgl $sourceRoot/lvgl
    chmod -R u+w $sourceRoot/lvgl
  '';

  # Generate lv_conf.h from the upstream template.
  preBuild = ''
    sed -e 's/^#if 0 .*Set it to "1" to enable content.*/#if 1/' \
        -e 's/^#define LV_COLOR_DEPTH .*/#define LV_COLOR_DEPTH 32/' \
        -e 's/^\(\s*#define LV_MEM_SIZE\) .*/\1 (256 * 1024U)/' \
        -e 's/^#define LV_USE_LINUX_FBDEV .*/#define LV_USE_LINUX_FBDEV 1/' \
        -e 's/^#define LV_USE_EVDEV .*/#define LV_USE_EVDEV 1/' \
        -e 's/^#define LV_USE_DEMO_WIDGETS .*/#define LV_USE_DEMO_WIDGETS 1/' \
        -e 's/^#define LV_USE_DEMO_BENCHMARK .*/#define LV_USE_DEMO_BENCHMARK 1/' \
        -e 's/^#define LV_USE_DEMO_MUSIC .*/#define LV_USE_DEMO_MUSIC 1/' \
        -e 's/^#define LV_USE_DEMO_STRESS .*/#define LV_USE_DEMO_STRESS 1/' \
        -e 's/^#define LV_FONT_MONTSERRAT_\(12\|14\|16\|18\|20\|22\|24\|26\|28\|32\) .*/#define LV_FONT_MONTSERRAT_\1 1/' \
        lvgl/lv_conf_template.h > lv_conf.h
    grep -q '^#if 1' lv_conf.h

    find lvgl/src lvgl/demos -name '*.c' > srcs.txt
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
