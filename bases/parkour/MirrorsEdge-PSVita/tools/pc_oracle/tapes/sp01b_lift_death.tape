# Flight, Chase_SolarPanels: press the lift button, die in the lift, respawn, do it again.
watch Escape_R1
respawn x
ready r 600 20
put - 8442 43690 3350 16384
ticks corridor 40 1 0
ticks wait 90 0 0
put - 8450 48200 3350 16384
ticks near 5 0 0
put - 8505 48512 3350 0
ticks inlift 20 0 0
press use
ticks use 5 0 0
release use
ticks after 100 0 0
call Suicide
ticks dead 60 0 0
ready r2 600 20
put - 8442 43690 3350 16384
ticks corridor2 40 1 0
ticks wait2 90 0 0
put - 8450 48200 3350 16384
ticks near2 5 0 0
put - 8505 48512 3350 0
ticks inlift2 20 0 0
press use
ticks use2 5 0 0
release use
ticks after2 100 0 0
