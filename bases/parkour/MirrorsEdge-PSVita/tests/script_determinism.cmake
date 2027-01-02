# The runner links and executes the same packages twice in one process.
# It returns nonzero if the linked bytes or execution results differ.
set(packages "$ENV{AMR_PACKAGE_DIR}")
if(packages STREQUAL "")
  set(packages "${CMAKE_CURRENT_LIST_DIR}/../../amr-data/packages")
endif()
execute_process(
  COMMAND "${AMR_RUN}" "${packages}" Core Engine GameFramework IpDrv GFxUI Kynapse
          AliceGame Chapter1_L1_P Chapter1_L1_Doctor_Ins
  RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
  message(FATAL_ERROR "amr_run exited with ${result}")
endif()
