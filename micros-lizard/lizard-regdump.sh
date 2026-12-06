# Dump V853 display + touch-I2C related registers (busybox devmem).
# Same script runs under Tina (vendor 4.9) and MicrOS (mainline) for diffing.
dump() { # name base count(words)
  i=0
  while [ $i -lt $3 ]; do
    a=$(printf 0x%08x $(( $2 + i * 4 )))
    echo "$1 $a $(busybox devmem $a 32 2>/dev/null || devmem $a 32)"
    i=$((i + 1))
  done
}
dump CCU_PLLV  0x02001040 2     # PLL_VIDEO ctrl + pattern
dump CCU_DE    0x02001600 1
dump CCU_DEBUS 0x0200160c 1
dump CCU_DSI   0x02001b24 1     # MIPI DSI mod clk
dump CCU_DSIBUS 0x02001b4c 1
dump CCU_TCON  0x02001b60 1     # TCON LCD mod clk
dump CCU_TCONBUS 0x02001b7c 1
dump CCU_TWI   0x0200191c 1
dump TCONTOP   0x05460000 16
dump TCON      0x05461000 64
dump DSI       0x05450000 64
dump DSIB      0x05450100 16
dump DPHY      0x05451000 48
dump DE_TOP    0x05000000 16
dump PIO_PD    0x02000090 12    # PD cfg/data/drv/pull
dump PIO_PH    0x02000150 12    # PH cfg/data/drv/pull
dump TWI2      0x02502800 8
