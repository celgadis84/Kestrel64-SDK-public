k64_add_rom(NAME 54_rdptiming SOURCES main.c TITLE "K64 54 RDPTIMING")
# ROM build id shown on the result pages (git short hash, "-dirty" if the tree has changes).
execute_process(COMMAND git describe --always --dirty WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE K64_RDPTIMING_ID OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(K64_RDPTIMING_ID)
  target_compile_definitions(54_rdptiming.elf PRIVATE BUILD_ID="${K64_RDPTIMING_ID}")
endif()
