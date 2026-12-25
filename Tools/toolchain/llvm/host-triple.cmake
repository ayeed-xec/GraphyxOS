# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors

# Loaded by build.sh as CMAKE_PROJECT_LLVM_INCLUDE, right after project(LLVM).
#
# llvm/cmake/config.guess is GPL and pruned from the fetched tree (VENDORS).
# config-ix.cmake runs include(GetHostTriple) and then get_host_triple(), which
# executes that script, on every configure: LLVM_HOST_TRIPLE only overrides the
# result afterwards, and LLVM puts its own module directory first, so neither
# a cache entry nor a module of the same name keeps the script from running.
# A get_host_triple defined here would be replaced by the include, so that one
# include is answered here instead, with a get_host_triple that returns the
# triple build.sh passes; every other include goes to CMake's own command.
if(NOT LLVM_HOST_TRIPLE)
  message(FATAL_ERROR "LLVM_HOST_TRIPLE is not set; config.guess is pruned, so the triple must be given")
endif()

macro(include)
  if("${ARGV0}" STREQUAL "GetHostTriple")
    function(get_host_triple var)
      set(${var} "${LLVM_HOST_TRIPLE}" PARENT_SCOPE)
    endfunction()
  else()
    _include(${ARGV})
  endif()
endmacro()
