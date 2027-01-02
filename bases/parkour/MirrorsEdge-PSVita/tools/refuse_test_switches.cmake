# cmake -DNM=<nm> -DPROGRAM=<elf> -P refuse_test_switches.cmake
# A release has none of the faults that tests put back (src/core/test_switch.h).
execute_process(COMMAND ${NM} -C ${PROGRAM} OUTPUT_VARIABLE names RESULT_VARIABLE failed)
if(failed OR NOT names MATCHES "[ ]main\n")
  message(FATAL_ERROR "cannot read the names of ${PROGRAM}")
endif()
string(REGEX MATCH "[^\n]*test_switch::[^\n]*" found "${names}")
if(found)
  message(FATAL_ERROR "a release holds a test switch: ${found}")
endif()
