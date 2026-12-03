# Lint: the primitives that change a file system appear only where they
# may. Run as a test: cmake -DSRC=src -P cmake/lint.cmake
#
# - Library changes (one level, never replacing) and the open modes that
#   write go through safefs.cpp; logs and lock files live in the data
#   folder, so config.cpp may use those too.
# - os_fopen elsewhere only with a literal FOPEN_READ, FOPEN_UNBUFFERED or
#   FOPEN_HOLD (reads, denying others changes) on the same line.
# - os_write and the recursive os_mkdirs are for the data folder only:
#   config.cpp's savefile and makedatadir.
# - fixture.cpp (Debug builds) makes its test library in the temporary
#   folder with os_mkdirs and FOPEN_CREATE.
# - The registry is read by installs.cpp alone, which also plays games.
# - Installers are started and watched only by JOB_INSTALL (jobs.cpp), and
#   only install.cpp asks what runs from a folder.
# - Junctions are made and removed only by the selftest.
# - No token pasting onto os_, which would hide a name from all this.
# The platform layers implement them, the tests' fake does too, and the
# selftest exercises them all, so those are exempt. magog.cpp declares
# them between "// lint: off" and "// lint: on", and only those lines
# are skipped there. Every .cpp and .h below SRC is checked.

if(NOT SRC)
  message(FATAL_ERROR "lint: pass -DSRC=<source folder>")
endif()

set(exempt main_win32.cpp main_posix.cpp main_test.cpp selftest.cpp)

set(rules
  "os_mkdir|safefs.cpp"
  "os_move|safefs.cpp"
  "os_hardlink|safefs.cpp"
  "os_remove|safefs.cpp"
  "os_rmdir|safefs.cpp"
  "os_trash|safefs.cpp"
  "FOPEN_CREATE|safefs.cpp,fixture.cpp"
  "FOPEN_UPDATE|safefs.cpp"
  "os_logopen|safefs.cpp,config.cpp"
  "os_lockfile|safefs.cpp,config.cpp"
  "os_write|config.cpp"
  "os_mkdirs|config.cpp,fixture.cpp"
  "os_mkjunction|"
  "os_rmjunction|"
  "os_regread|installs.cpp"
  "os_launch|installs.cpp"
  "os_spawn|jobs.cpp"
  "os_procpoll|jobs.cpp"
  "os_procfree|jobs.cpp"
  "os_procsunder|install.cpp"
)

file(GLOB_RECURSE files RELATIVE "${SRC}" "${SRC}/*.cpp" "${SRC}/*.h")
set(bad 0)
foreach(rel IN LISTS files)
  get_filename_component(name "${rel}" NAME)
  if(rel IN_LIST exempt OR rel MATCHES "^test/")
    continue()
  endif()
  file(STRINGS "${SRC}/${rel}" lines)
  set(n 0)
  set(skip 0)
  foreach(line IN LISTS lines)
    math(EXPR n "${n} + 1")
    if(name STREQUAL "magog.cpp" AND line MATCHES "^// lint: off")
      set(skip 1)
    elseif(name STREQUAL "magog.cpp" AND line MATCHES "^// lint: on")
      set(skip 0)
    endif()
    if(skip)
      continue()
    endif()
    if(line MATCHES "os_[ \t]*##|##[ \t]*os_")
      message(SEND_ERROR "${rel}:${n}: token pasting onto os_: ${line}")
      set(bad 1)
    endif()
    # Any mode but a literal read-only one is a change
    if(line MATCHES "(^|[^A-Za-z0-9_])os_fopen([^A-Za-z0-9_]|$)" AND
       NOT name STREQUAL "safefs.cpp" AND NOT name STREQUAL "fixture.cpp" AND
       NOT line MATCHES "os_fopen[ \t]*\([^;]*,[ \t]*FOPEN_(READ|UNBUFFERED|HOLD)[ \t]*\)")
      message(SEND_ERROR "${rel}:${n}: os_fopen without a literal read-only mode: ${line}")
      set(bad 1)
    endif()
    foreach(rule IN LISTS rules)
      string(REPLACE "|" ";" parts "${rule}")
      string(REPLACE "," ";" parts "${parts}")
      list(GET parts 0 token)
      list(LENGTH parts len)
      set(allowed "")
      if(len GREATER 1)
        list(SUBLIST parts 1 -1 allowed)
      endif()
      # A whole word: os_mkdir must not match os_mkdirs
      if(line MATCHES "(^|[^A-Za-z0-9_])${token}([^A-Za-z0-9_]|$)")
        if(NOT name IN_LIST allowed OR NOT rel STREQUAL name)
          message(SEND_ERROR "${rel}:${n}: ${token} outside its place: ${line}")
          set(bad 1)
        endif()
      endif()
    endforeach()
  endforeach()
  if(skip)
    message(SEND_ERROR "${rel}: \"// lint: off\" without \"// lint: on\"")
    set(bad 1)
  endif()
endforeach()

if(bad)
  message(FATAL_ERROR "lint: failed")
endif()
message(STATUS "lint: ok")
