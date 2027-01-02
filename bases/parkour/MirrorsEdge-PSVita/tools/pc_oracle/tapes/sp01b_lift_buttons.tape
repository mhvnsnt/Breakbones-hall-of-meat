# The buttons of the first lift of Flight: the call button outside, then the one inside. `snap` lets the
# player finish the press; `shot` holds the pawn, and the button then never changes.
watch Escape_Intro-Off
ready r 600 20
put - 5822 5610 10702 0
ticks near 60 0 0
snap call_before
ticks t 2 0 0
press use
ticks u 2 0 0
release use
ticks c0 8 0 0
snap call_00
ticks d0 1 0 0
ticks c1 8 0 0
snap call_01
ticks d1 1 0 0
ticks c2 8 0 0
snap call_02
ticks d2 1 0 0
ticks c3 8 0 0
snap call_03
ticks d3 1 0 0
ticks c4 8 0 0
snap call_04
ticks d4 1 0 0
ticks c5 8 0 0
snap call_05
ticks d5 1 0 0
ticks c6 8 0 0
snap call_06
ticks d6 1 0 0
ticks c7 8 0 0
snap call_07
ticks d7 1 0 0
ticks c8 8 0 0
snap call_08
ticks d8 1 0 0
ticks c9 8 0 0
snap call_09
ticks d9 1 0 0
ticks c10 8 0 0
snap call_10
ticks d10 1 0 0
ticks c11 8 0 0
snap call_11
ticks d11 1 0 0
ticks doors 190 0 0
put - 6052 5632 10702 -16384
ticks near2 20 0 0
snap inside_before
ticks t2 2 0 0
press use
ticks u2 2 0 0
release use
ticks i0 8 0 0
snap inside_00
ticks e0 1 0 0
ticks i1 8 0 0
snap inside_01
ticks e1 1 0 0
ticks i2 8 0 0
snap inside_02
ticks e2 1 0 0
ticks i3 8 0 0
snap inside_03
ticks e3 1 0 0
ticks i4 8 0 0
snap inside_04
ticks e4 1 0 0
ticks i5 8 0 0
snap inside_05
ticks e5 1 0 0
ticks i6 8 0 0
snap inside_06
ticks e6 1 0 0
ticks i7 8 0 0
snap inside_07
ticks e7 1 0 0
