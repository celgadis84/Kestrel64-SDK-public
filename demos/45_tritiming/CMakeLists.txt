k64_add_rom(NAME 45_tritiming SOURCES main.c TITLE "K64 45 TRITIMING")
# ROM build id shown on the result pages (git short hash, "-dirty" if the tree has changes).
execute_process(COMMAND git describe --always --dirty WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                OUTPUT_VARIABLE K64_TRITIMING_ID OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(K64_TRITIMING_ID)
  target_compile_definitions(45_tritiming.elf PRIVATE BUILD_ID="${K64_TRITIMING_ID}")
endif()
